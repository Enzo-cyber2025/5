/* MAP_ANONYMOUS lives behind __USE_MISC in glibc, which -std=c11 turns off by
 * defining __STRICT_ANSI__. Whether the mmap flag is visible therefore depends on
 * which glibc a build happens to use: it is exposed on the aarch64 runner's 2.39
 * and hidden on 2.36, so the same source compiled here and failed there. Asking
 * for the default feature set explicitly removes that dependency instead of
 * leaving it to be rediscovered on the next toolchain. */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

/* End-to-end test: a real PE executable that calls a real PE DLL through its
 * import table, both translated to ARM64 from scratch and executed.
 *
 * The guest program is written here byte by byte rather than compiled, for two
 * reasons. There is no Windows cross-compiler in this environment, and more
 * importantly a hand-built image lets the test state exactly which bytes it is
 * translating, so a mismatch points at a specific instruction instead of at a
 * toolchain. Both images are structurally real PE files: DOS and NT headers,
 * section table, data directories, an export table in the DLL, and in the
 * executable an import descriptor with an ILT, an IAT slot and a RIP-relative
 * indirect call through it - which is how every real Windows binary calls an
 * imported function.
 *
 * The guest program:
 *
 *   mini.dll  SumTo(rcx) -> rax             app.exe  entry() -> rax
 *     xor rax, rax                            mov rcx, 5
 *   loop:                                     call [rip -> IAT for SumTo]
 *     add rax, rcx                            add rax, 1
 *     sub rcx, 1                              ret
 *     cmp rcx, 0
 *     jnz loop
 *     ret
 *
 * SumTo(5) = 5+4+3+2+1 = 15, plus 1 in the executable, so entry() returns 16 -
 * asserted on real ARM64 hardware and under QEMU, and again from the code reloaded
 * out of the persistent cache. The loop runs five iterations, so a wrong comparison
 * or a wrong branch direction changes the answer visibly instead of being off by
 * one and passing by luck.
 *
 * mini.dll also exports AddThree (add rcx,3; mov rax,rcx; ret), a straight-line
 * function with no flags and no branches, which is what the earlier milestone
 * translated and what the sweep-style straight-line path is still checked against.
 *
 * What this proves and what it does not. It proves the whole pipeline works:
 * PE in, decode, translate, resolve the import to a host address, emit, execute,
 * persist the result and execute it again from the cache without retranslating.
 * It does NOT prove a real application can be translated. This guest uses six
 * instruction forms and two registers; measured on a shipped bundle, that subset
 * covers 0.05% of basic blocks. Flags, branches, memory operands, the stack and
 * the Win32 bridge are all still missing, and every one of them is refused here
 * rather than approximated - see the unsupported cases at the end.
 */
#define _POSIX_C_SOURCE 200809L

#include "translate.h"

#include "gstack.h"

#include "a64_emit.h"
#include "pe_load.h"
#include "ptc.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__aarch64__)
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int checks, failures;

/* Facts about the ARM64 run, collected so main can print them as one compact
 * VERDICT line. A CI annotation is truncated, and a tail of the log is truncated
 * twice over; a single line at the end survives both. Without it the only
 * evidence available was the last four lines, which named the failure but not the
 * word that caused it. */
static struct {
    size_t   exe_words;
    int      rebuilt_matches;
    int      first_ok, first_timed_out, first_sig;
    uint64_t first_result;
    int      cached_ok, cached_timed_out, cached_sig;
    uint64_t cached_result;
    int      executed_at_all;
} verdict;

#define CHECK(cond, ...) do { \
    checks++; \
    if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); } \
} while (0)

#define IMAGE_BASE 0x140000000ULL
#define TEXT_VA    0x1000u
#define RDATA_VA   0x2000u
#define DATA_VA    0x3000u
#define HDR_SIZE   0x200u
#define CACHE_PATH "/tmp/emu_translate.ptc"

/* guest code: mini.dll!AddThree - straight line, no flags, no branches */
static const uint8_t DLL_CODE[] = {
    0x48, 0x83, 0xC1, 0x03,          /* add rcx, 3            */
    0x48, 0x89, 0xC8,                /* mov rax, rcx          */
    0xC3                             /* ret                   */
};

#define DLL_CODE2_RVA 0x1008u

/* guest code: mini.dll!SumTo - rax = rcx + (rcx-1) + ... + 1
 *
 *   1008  48 31 C0        xor rax, rax
 *   100B  48 01 C8        add rax, rcx      <- loop top, the backward target
 *   100E  48 83 E9 01     sub rcx, 1
 *   1012  48 83 F9 00     cmp rcx, 0
 *   1016  75 F3           jnz 100B
 *   1018  C3              ret
 *
 * This is the shape that flags and conditional branches exist for. Note that the
 * ADD and the SUB both set flags on x86 and neither does in the translation; that
 * is safe only because the JNZ reads the flags from the CMP immediately before it,
 * which the translator checks rather than assumes.
 */
static const uint8_t DLL_CODE2[] = {
    0x48, 0x31, 0xC0,
    0x48, 0x01, 0xC8,
    0x48, 0x83, 0xE9, 0x01,
    0x48, 0x83, 0xF9, 0x00,
    0x75, 0xF3,
    0xC3
};

/* The IAT slot lives at the start of the executable's .rdata. */
#define EXE_IAT_RVA   (RDATA_VA + 0u)
#define EXE_CALL_VA   (IMAGE_BASE + TEXT_VA + 7u)

/* ------------------------------------------------------------ image writer */

typedef struct { uint8_t *b; size_t len, cap; } buf;

static void bgrow(buf *f, size_t need)
{
    if (f->len + need <= f->cap) return;
    while (f->len + need > f->cap) f->cap = f->cap ? f->cap * 2 : 4096;
    f->b = realloc(f->b, f->cap);
    if (!f->b) { fprintf(stderr, "out of memory\n"); exit(1); }
}
static void bput(buf *f, const void *p, size_t n)
{ bgrow(f, n); memcpy(f->b + f->len, p, n); f->len += n; }
static void buf_zero(buf *f, size_t n)
{ bgrow(f, n); memset(f->b + f->len, 0, n); f->len += n; }
static void bu16(buf *f, uint16_t v)
{ uint8_t t[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; bput(f, t, 2); }
static void bu32(buf *f, uint32_t v)
{ uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                   (uint8_t)(v >> 24) }; bput(f, t, 4); }
static void bu64(buf *f, uint64_t v)
{ bu32(f, (uint32_t)v); bu32(f, (uint32_t)(v >> 32)); }
static void bstr(buf *f, const char *s) { bput(f, s, strlen(s) + 1); }
static size_t btell(const buf *f) { return f->len; }
static void bp32(buf *f, size_t off, uint32_t v)
{ f->b[off]=(uint8_t)v; f->b[off+1]=(uint8_t)(v>>8);
  f->b[off+2]=(uint8_t)(v>>16); f->b[off+3]=(uint8_t)(v>>24); }

/* Writes DOS + NT + COFF + optional header + three section headers. */
static void write_headers(buf *o, int is_dll, uint32_t export_dir_rva,
                          uint32_t export_dir_size, uint32_t import_dir_rva,
                          uint32_t import_dir_size, uint32_t rdata_vsize)
{
    int i;
    bu16(o, 0x5A4Du);
    buf_zero(o, 0x3Cu - 2u);            /* e_lfanew lives at 0x3C */
    bu32(o, 0x80u);
    buf_zero(o, 0x80u - btell(o));      /* DOS stub */

    bu32(o, 0x00004550u);            /* "PE\0\0" */
    bu16(o, PE_MACHINE_AMD64);
    bu16(o, 3);                      /* sections */
    bu32(o, 0x60000000u); bu32(o, 0); bu32(o, 0);
    bu16(o, 240);                    /* SizeOfOptionalHeader (PE32+) */
    bu16(o, (uint16_t)(0x0022u | (is_dll ? 0x2000u : 0u)));

    bu16(o, PE_MAGIC_PE32PLUS);
    bu16(o, 0x000Eu);                /* linker version */
    bu32(o, 0x200u); bu32(o, rdata_vsize); bu32(o, 0);
    bu32(o, TEXT_VA);                /* AddressOfEntryPoint */
    bu32(o, TEXT_VA);                /* BaseOfCode */
    bu64(o, IMAGE_BASE);
    bu32(o, 0x1000u); bu32(o, 0x200u);
    bu16(o, 6); bu16(o, 0); bu16(o, 0); bu16(o, 0); bu16(o, 6); bu16(o, 0);
    bu32(o, 0);
    bu32(o, 0x4000u);                /* SizeOfImage */
    bu32(o, HDR_SIZE);               /* SizeOfHeaders */
    bu32(o, 0);                      /* CheckSum */
    bu16(o, PE_SUBSYS_GUI); bu16(o, 0x0160u);
    bu64(o, 0x100000); bu64(o, 0x1000); bu64(o, 0x100000); bu64(o, 0x1000);
    bu32(o, 0);
    bu32(o, PE_DIR_COUNT);
    for (i = 0; i < PE_DIR_COUNT; i++) {
        if (i == PE_DIR_EXPORT) { bu32(o, export_dir_rva); bu32(o, export_dir_size); }
        else if (i == PE_DIR_IMPORT) { bu32(o, import_dir_rva); bu32(o, import_dir_size); }
        else if (i == PE_DIR_IAT && import_dir_rva) { bu32(o, EXE_IAT_RVA); bu32(o, 8); }
        else { bu32(o, 0); bu32(o, 0); }
    }

    /* .text */
    bput(o, ".text\0\0\0", 8);
    bu32(o, 0x40u); bu32(o, TEXT_VA);
    bu32(o, 0x200u); bu32(o, HDR_SIZE);
    bu32(o, 0); bu32(o, 0); bu16(o, 0); bu16(o, 0);
    bu32(o, PE_SCN_CNT_CODE | PE_SCN_MEM_EXECUTE | PE_SCN_MEM_READ);
    /* .rdata */
    bput(o, ".rdata\0\0", 8);
    bu32(o, rdata_vsize); bu32(o, RDATA_VA);
    bu32(o, 0x200u); bu32(o, HDR_SIZE + 0x200u);
    bu32(o, 0); bu32(o, 0); bu16(o, 0); bu16(o, 0);
    bu32(o, PE_SCN_CNT_INITIALIZED_DATA | PE_SCN_MEM_READ);
    /* .data */
    bput(o, ".data\0\0\0", 8);
    bu32(o, 0x10u); bu32(o, DATA_VA);
    bu32(o, 0x200u); bu32(o, HDR_SIZE + 0x400u);
    bu32(o, 0); bu32(o, 0); bu16(o, 0); bu16(o, 0);
    bu32(o, PE_SCN_CNT_INITIALIZED_DATA | PE_SCN_MEM_READ | PE_SCN_MEM_WRITE);

    buf_zero(o, HDR_SIZE - btell(o));
}

/* mini.dll: one export, AddThree, pointing at the code. */
static buf build_dll(void)
{
    buf o, rd;
    size_t exp_dir, aof, aon, aoo, nameA, nameB, nameDll;
    memset(&o, 0, sizeof(o)); memset(&rd, 0, sizeof(rd));

    exp_dir = btell(&rd); buf_zero(&rd, 40);
    aof     = btell(&rd); bu32(&rd, TEXT_VA);          /* AddThree */
                          bu32(&rd, DLL_CODE2_RVA);    /* SumTo    */
    aon     = btell(&rd); buf_zero(&rd, 8);               /* patched below */
    aoo     = btell(&rd); bu16(&rd, 0); bu16(&rd, 1);
    nameA   = btell(&rd); bstr(&rd, "AddThree");
    nameB   = btell(&rd); bstr(&rd, "SumTo");
    nameDll = btell(&rd); bstr(&rd, "mini.dll");
    /* Names are listed in ascending RVA of their functions, as the PE spec
     * requires; both arrays are patched once every offset is known. */
    bp32(&rd, aon + 0u, (uint32_t)(RDATA_VA + nameA));
    bp32(&rd, aon + 4u, (uint32_t)(RDATA_VA + nameB));
    bp32(&rd, exp_dir + 12u, (uint32_t)(RDATA_VA + nameDll));  /* Name */
    bp32(&rd, exp_dir + 16u, 1u);                              /* Base */
    bp32(&rd, exp_dir + 20u, 2u);                              /* NumberOfFunctions */
    bp32(&rd, exp_dir + 24u, 2u);                              /* NumberOfNames */
    bp32(&rd, exp_dir + 28u, (uint32_t)(RDATA_VA + aof));
    bp32(&rd, exp_dir + 32u, (uint32_t)(RDATA_VA + aon));
    bp32(&rd, exp_dir + 36u, (uint32_t)(RDATA_VA + aoo));

    write_headers(&o, 1, RDATA_VA, 40u, 0u, 0u, (uint32_t)rd.len);
    bput(&o, DLL_CODE, sizeof(DLL_CODE));
    CHECK(sizeof(DLL_CODE) == DLL_CODE2_RVA - TEXT_VA,
          "SumTo does not start where its export RVA says");
    bput(&o, DLL_CODE2, sizeof(DLL_CODE2));
    buf_zero(&o, 0x200u - sizeof(DLL_CODE) - sizeof(DLL_CODE2));
    bput(&o, rd.b, rd.len);
    buf_zero(&o, 0x200u - rd.len);
    buf_zero(&o, 0x200u);
    free(rd.b);
    return o;
}

/* app.exe: imports AddThree from mini.dll and calls it through the IAT. */
static buf build_exe(void)
{
    buf  o, rd;
    uint8_t code[18];
    size_t iat, ilt, ibn, nmDll, desc;
    uint32_t disp;
    memset(&o, 0, sizeof(o)); memset(&rd, 0, sizeof(rd));

    iat   = btell(&rd); bu64(&rd, 0);          /* filled by the loader at run time */
    ilt   = btell(&rd); bu64(&rd, 0);          /* patched: -> IMAGE_IMPORT_BY_NAME */
                         bu64(&rd, 0);         /* terminator */
    ibn   = btell(&rd); bu16(&rd, 0x0042); bstr(&rd, "SumTo");
    nmDll = btell(&rd); bstr(&rd, "mini.dll");
    buf_zero(&rd, 8u - (btell(&rd) % 8u));        /* align the descriptor array */
    desc  = btell(&rd);
    bu32(&rd, (uint32_t)(RDATA_VA + ilt));     /* OriginalFirstThunk (names) */
    bu32(&rd, 0);                              /* TimeDateStamp */
    bu32(&rd, 0xFFFFFFFFu);                    /* ForwarderChain */
    bu32(&rd, (uint32_t)(RDATA_VA + nmDll));   /* Name */
    bu32(&rd, (uint32_t)(RDATA_VA + iat));     /* FirstThunk (the IAT) */
    buf_zero(&rd, 20);                            /* terminating descriptor */
    bp32(&rd, ilt, (uint32_t)(RDATA_VA + ibn));

    /* mov rcx, 5 ; call [rip -> IAT] ; add rax, 1 ; ret
     * SumTo(5) = 5+4+3+2+1 = 15, and the executable adds 1, so entry() is 16.
     * The loop runs five times, which is enough that a wrong comparison or a
     * wrong branch direction gives a visibly different number rather than
     * something off by one that could pass by luck. */
    code[0]=0x48; code[1]=0xC7; code[2]=0xC1;
    code[3]=0x05; code[4]=0x00; code[5]=0x00; code[6]=0x00;
    /* The displacement is relative to the end of the call instruction, so it is
     * computed from the addresses rather than written by hand. */
    disp = (uint32_t)((IMAGE_BASE + EXE_IAT_RVA) - (EXE_CALL_VA + 6u));
    code[7]=0xFF; code[8]=0x15;
    code[9]=(uint8_t)disp; code[10]=(uint8_t)(disp>>8);
    code[11]=(uint8_t)(disp>>16); code[12]=(uint8_t)(disp>>24);
    code[13]=0x48; code[14]=0x83; code[15]=0xC0; code[16]=0x01;
    code[17]=0xC3;

    write_headers(&o, 0, 0u, 0u, (uint32_t)(RDATA_VA + desc), 40u,
                  (uint32_t)rd.len);
    bput(&o, code, sizeof(code));
    buf_zero(&o, 0x200u - sizeof(code));
    bput(&o, rd.b, rd.len);
    buf_zero(&o, 0x200u - rd.len);
    buf_zero(&o, 0x200u);
    free(rd.b);
    return o;
}

/* ------------------------------------------------------- import resolution */

typedef struct {
    uint64_t iat_guest_va;
    uint64_t host_addr;
    int      queries;
} resolver;

static uint64_t resolve_cb(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    resolver *r = user;
    r->queries++;
    return (iat_va == r->iat_guest_va) ? r->host_addr : 0;
}

/* Validates the emitted shape of the executable and rebuilds the call target from
 * the MOVZ/MOVK run.
 *
 * Indices are taken relative to both ends because the number of constant words
 * depends on how many 16-bit chunks of the host address happen to be non-zero, so
 * a fixed count would fail for a reason that is not a bug. The frame push and pop
 * are checked by position as well: they are what makes the final RET return to the
 * caller instead of into the middle of the function, which is the defect that only
 * appeared when the generated code was executed on real hardware.
 */
static void check_exe_shape(const uint32_t *words, size_t n, uint64_t host_addr,
                            unsigned imm, const char *where)
{
    CHECK(n >= 8u && n <= 12u, "%s: emitted %zu words, expected 8..12", where, n);
    if (n < 8u) return;
    CHECK(words[0] == a64_stp_frame_push(), "%s: word 0 is 0x%08X, not the frame push",
          where, words[0]);
    CHECK(words[0] == 0xA9BF7BFDu, "%s: STP encoding drifted", where);
    CHECK(words[1] == a64_movz_x(1, imm), "%s: mov rcx,imm -> 0x%08X", where, words[1]);
    CHECK(words[n - 4u] == a64_blr(16), "%s: blr -> 0x%08X", where, words[n - 4u]);
    /* ADDS rather than ADD: x86's `add rax,1` writes flags and the emitted form now
     * does too. Both halves of the pin move together, the encoder and the literal. */
    CHECK(words[n - 3u] == a64_adds_imm(0, 0, 1), "%s: add rax,1 -> 0x%08X", where,
          words[n - 3u]);
    CHECK(words[n - 3u] == 0xB1000400u, "%s: adds x0,x0,#1 drifted", where);
    CHECK(words[n - 2u] == a64_ldp_frame_pop(), "%s: word n-2 is 0x%08X, not the pop",
          where, words[n - 2u]);
    CHECK(words[n - 2u] == 0xA8C17BFDu, "%s: LDP encoding drifted", where);
    CHECK(words[n - 1u] == a64_ret(), "%s: ret -> 0x%08X", where, words[n - 1u]);
    CHECK(words[n - 1u] == 0xD65F03C0u, "%s: ret drifted", where);
    {
        size_t   k, first = 2u, last = n - 5u;
        uint64_t rebuilt = 0;
        CHECK(last >= first, "%s: no constant words emitted for the call target", where);
        for (k = first; k <= last && k < n; k++) {
            uint32_t w = words[k];
            unsigned rd = w & 31u;
            uint16_t chunk = (uint16_t)((w >> 5) & 0xFFFFu);
            unsigned hw = (w >> 21) & 3u;
            CHECK(rd == 16u, "%s: constant word %zu targets X%u, expected X16", where, k, rd);
            if ((w & 0xFF800000u) == 0xD2800000u) {
                rebuilt = chunk;
                CHECK(hw == 0u, "%s: MOVZ used hw=%u", where, hw);
            } else if ((w & 0xFF800000u) == 0xF2800000u) {
                rebuilt |= (uint64_t)chunk << (hw * 16u);
            } else {
                CHECK(0, "%s: word %zu is neither MOVZ nor MOVK: 0x%08X", where, k, w);
            }
        }
        CHECK(rebuilt == host_addr,
              "%s: the emitted constant materialises 0x%llx, not the call target "
              "0x%llx - the call would go somewhere else",
              where, (unsigned long long)rebuilt, (unsigned long long)host_addr);
    }
}

/* --------------------------------------------------------------- ARM64 run */

/* Progress marker. stdout is fully buffered when it is not a terminal, and a
 * process that is killed for hanging flushes nothing, so a marker that is not
 * flushed is indistinguishable from a stage that was never reached. */
static void mark(const char *what)
{
    printf("  .. %s\n", what);
    fflush(stdout);
}

#if defined(__aarch64__)
/* Runs generated code in a forked child with an alarm and reads the result back
 * through a pipe.
 *
 * Generated code is not trustworthy by definition - that is the entire reason
 * this project pins encodings and executes them. A wrong word can hang or crash,
 * and doing that inside the test process takes the whole suite down without
 * saying which instruction was wrong, which is exactly what happened when this
 * test first ran on real hardware. Isolating it turns a nine-minute mystery into
 * a five-second diagnostic. */
static int exec_generated(uint64_t (*fn)(void), uint64_t *out, int *timed_out,
                          int *signo)
{
    int     fds[2];
    pid_t   pid;
    ssize_t got;
    int     status = 0;

    if (timed_out) *timed_out = 0;
    if (signo) *signo = 0;
    if (pipe(fds) != 0) return 0;
    pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return 0; }
    if (pid == 0) {
        uint64_t r;
        close(fds[0]);
        alarm(5);                       /* default SIGALRM action kills us */
        r = fn();
        if (write(fds[1], &r, sizeof(r)) != (ssize_t)sizeof(r)) _exit(2);
        close(fds[1]);
        _exit(0);
    }
    close(fds[1]);
    got = read(fds[0], out, sizeof(*out));
    close(fds[0]);
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status)) {
        if (signo) *signo = WTERMSIG(status);
        if (timed_out) *timed_out = (WTERMSIG(status) == SIGALRM);
        return 0;
    }
    return got == (ssize_t)sizeof(*out) && WIFEXITED(status) &&
           WEXITSTATUS(status) == 0;
}

/* Maps an executable page, copies the words in, and maintains the caches. The
 * cache step is not optional on ARM64: the store went through the D-cache and
 * the fetch comes from the I-cache, so without it execution can see stale bytes
 * and fail in a way that looks exactly like a bad encoding. */
static void *code_page(const uint32_t *words, size_t n, size_t *out_len)
{
    long ps = sysconf(_SC_PAGESIZE);
    size_t bytes = ((n * 4u) + (size_t)ps - 1u) & ~((size_t)ps - 1u);
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    memcpy(p, words, n * 4u);
    __builtin___clear_cache((char *)p, (char *)p + n * 4u);
    if (out_len) *out_len = bytes;
    return p;
}
#endif

/* ------------------------------------------------------------------ tests */

/* Locate a contiguous triple of emitted words. Emitted bodies do not start at a fixed
 * index: the prologue in front of them depends on which frame records the whole
 * function needs, so an assertion on words[0] tests the prologue, not the instruction. */
static int has_seq3(const tr_func *f, uint32_t a, uint32_t b, uint32_t c)
{
    size_t k;
    for (k = 0; k + 2u < f->n; k++)
        if (f->words[k] == a && f->words[k + 1u] == b && f->words[k + 2u] == c)
            return 1;
    return 0;
}

static int has_word(const tr_func *f, uint32_t w)
{
    size_t k;
    for (k = 0; k < f->n; k++)
        if (f->words[k] == w) return 1;
    return 0;
}

static void test_images_are_real(void)
{
    buf dll = build_dll(), exe = build_exe();
    pe_image pd, px;

    printf("two real PE images, built byte by byte\n");
    CHECK(pe_load(dll.b, dll.len, &pd) == PE_OK, "mini.dll did not parse: %s",
          pd.detail ? pd.detail : "?");
    CHECK(pe_load(exe.b, exe.len, &px) == PE_OK, "app.exe did not parse: %s",
          px.detail ? px.detail : "?");

    CHECK(pd.is_dll == 1, "mini.dll not marked as a DLL");
    CHECK(px.is_dll == 0 && px.is_exe == 1, "app.exe not marked as an executable");
    CHECK(pd.num_exports == 2, "dll exports %u, expected 2", pd.num_exports);
    CHECK(pd.exports[0].name && strcmp(pd.exports[0].name, "AddThree") == 0,
          "export name '%s'", pd.exports[0].name ? pd.exports[0].name : "(null)");
    CHECK(pd.exports[0].rva == TEXT_VA, "export rva %08x", pd.exports[0].rva);
    CHECK(pd.exports[0].forwarded == 0, "export reported as a forwarder");

    CHECK(px.num_dlls == 1, "exe imports from %u dll(s), expected 1", px.num_dlls);
    CHECK(px.dlls[0].dll_name && strcmp(px.dlls[0].dll_name, "mini.dll") == 0,
          "imported dll '%s'", px.dlls[0].dll_name ? px.dlls[0].dll_name : "(null)");
    CHECK(px.funcs[0].name && strcmp(px.funcs[0].name, "SumTo") == 0,
          "imported function '%s'", px.funcs[0].name ? px.funcs[0].name : "(null)");
    CHECK(px.dlls[0].iat_rva == EXE_IAT_RVA, "IAT rva %08x, expected %08x",
          px.dlls[0].iat_rva, EXE_IAT_RVA);
    CHECK(px.dlls[0].ilt_rva != px.dlls[0].iat_rva, "ILT and IAT are the same");

    /* The call really is RIP-relative to the IAT slot, computed not assumed. */
    {
        uint32_t disp = (uint32_t)((IMAGE_BASE + EXE_IAT_RVA) - (EXE_CALL_VA + 6u));
        const uint8_t *c = exe.b + HDR_SIZE + 7u;
        CHECK(c[0] == 0xFF && c[1] == 0x15, "call opcode is %02X %02X", c[0], c[1]);
        CHECK((uint32_t)(c[2] | (c[3] << 8) | (c[4] << 16) | (c[5] << 24)) == disp,
              "displacement in the image does not match the computed one");
    }

    free(dll.b); free(exe.b);
}

static void test_translation(void)
{
    buf dll = build_dll(), exe = build_exe();
    tr_output o;
    tr_status st;
    resolver  rs;

    printf("translating both modules\n");

    /* mini.dll!AddThree needs no imports, so no resolver is required. */
    st = tr_translate_run(DLL_CODE, sizeof(DLL_CODE),
                          IMAGE_BASE + TEXT_VA, NULL, NULL, &o);
    CHECK(st == TR_OK, "dll translation returned %s: %s", tr_status_name(st),
          o.detail ? o.detail : "?");
    CHECK(o.n == 3, "dll emitted %zu words, expected 3", o.n);
    CHECK(o.guest_insns == 3, "dll translated %u instructions", o.guest_insns);
    CHECK(o.guest_bytes == sizeof(DLL_CODE), "dll consumed %u of %zu bytes",
          o.guest_bytes, sizeof(DLL_CODE));
    if (o.n == 3) {
        CHECK(o.words[0] == a64_adds_imm(1, 1, 3),
              "add rcx,3 -> 0x%08X, expected 0x%08X", o.words[0],
              a64_adds_imm(1, 1, 3));
        CHECK(o.words[0] == 0xB1000C21u, "adds x1,x1,#3 encoding drifted");
        CHECK(o.words[1] == 0xAA0103E0u, "mov x0,x1 -> 0x%08X", o.words[1]);
        CHECK(o.words[2] == 0xD65F03C0u, "ret -> 0x%08X", o.words[2]);
    }

    /* Without a resolved import the executable must be refused, not guessed. */
    st = tr_translate_run(exe.b + HDR_SIZE, 18u, IMAGE_BASE + TEXT_VA,
                          NULL, NULL, &o);
    CHECK(st == TR_NEEDS_TARGET, "unresolved import returned %s, expected NEEDS_TARGET",
          tr_status_name(st));
    CHECK(o.iat_va == IMAGE_BASE + EXE_IAT_RVA,
          "reported slot 0x%llx, expected 0x%llx",
          (unsigned long long)o.iat_va,
          (unsigned long long)(IMAGE_BASE + EXE_IAT_RVA));

    /* With the import resolved the call target becomes a constant and the whole
     * entry point translates. Because it contains a call it also gets a frame
     * record: without one, the final RET uses whatever X30 the BLR left there and
     * jumps back into the middle of the function. */
    memset(&rs, 0, sizeof(rs));
    rs.iat_guest_va = IMAGE_BASE + EXE_IAT_RVA;
    rs.host_addr = 0x00000000DEADB000ULL;   /* two non-zero 16-bit chunks */
    st = tr_translate_run(exe.b + HDR_SIZE, 18u, IMAGE_BASE + TEXT_VA,
                          resolve_cb, &rs, &o);
    CHECK(st == TR_OK, "exe translation returned %s: %s", tr_status_name(st),
          o.detail ? o.detail : "?");
    CHECK(rs.queries == 1, "resolver queried %d times, expected 1", rs.queries);
    CHECK(o.guest_insns == 4, "exe translated %u instructions, expected 4",
          o.guest_insns);
    /* frame push + movz x1 + movz x16 + movk x16 + blr + add + frame pop + ret */
    CHECK(o.n == 8, "exe emitted %zu words, expected 8", o.n);
    check_exe_shape(o.words, o.n, rs.host_addr, 5u, "synthetic target");

    /* A run containing no call gets no frame record: the DLL neither calls nor
     * needs X30 preserved, so pushing one would be code that does nothing. */
    st = tr_translate_run(DLL_CODE, sizeof(DLL_CODE), IMAGE_BASE + TEXT_VA,
                          NULL, NULL, &o);
    CHECK(st == TR_OK && o.n == 3, "call-free dll emitted %zu words, expected 3",
          o.n);

    free(dll.b); free(exe.b);
}

static void test_function_translation(void)
{
    tr_func f;
    tr_status st;

    printf("a real loop: flags, a conditional branch, and a backward target\n");
    st = tr_translate_function(DLL_CODE2, sizeof(DLL_CODE2),
                               IMAGE_BASE + DLL_CODE2_RVA, NULL, NULL, &f);
    CHECK(st == TR_OK, "SumTo returned %s: %s", tr_status_name(st),
          f.detail ? f.detail : "?");
    CHECK(f.insns == 6, "translated %u instructions, expected 6", f.insns);
    CHECK(f.guest_bytes == sizeof(DLL_CODE2), "consumed %u of %zu bytes",
          f.guest_bytes, sizeof(DLL_CODE2));
    CHECK(f.branches == 1, "branches %u, expected 1", f.branches);
    CHECK(f.backwards == 1, "backward branches %u, expected 1 - that is the loop",
          f.backwards);
    CHECK(f.needs_frame == 0, "a call-free function was given a frame record");
    CHECK(f.n == 6, "emitted %zu words, expected 6", f.n);
    if (f.n == 6) {
        /* Every word checked against a value derived independently of the
         * translator, including the branch displacement: the jnz sits at word 4
         * and the loop top at word 1, so the offset is -3 instructions. */
        CHECK(f.words[0] == 0xD2800000u, "xor rax,rax -> 0x%08X, expected MOVZ X0,#0",
              f.words[0]);
        CHECK(f.words[1] == 0x8B010000u, "add rax,rcx -> 0x%08X, expected ADD X0,X0,X1",
              f.words[1]);
        CHECK(f.words[2] == 0xF1000421u,
              "sub rcx,1 -> 0x%08X, expected SUBS X1,X1,#1 - x86 writes flags here",
              f.words[2]);
        CHECK(f.words[3] == 0xF100003Fu, "cmp rcx,0 -> 0x%08X, expected SUBS XZR,X1,#0",
              f.words[3]);
        CHECK(f.words[4] == 0x54FFFFA1u, "jnz loop -> 0x%08X, expected B.NE -3",
              f.words[4]);
        CHECK(f.words[5] == 0xD65F03C0u, "ret -> 0x%08X", f.words[5]);
        /* Decode the branch back out rather than trusting the constant above. */
        {
            uint32_t w = f.words[4];
            int32_t  imm = (int32_t)((w >> 5) & 0x7FFFFu);
            if (imm >= 0x40000) imm -= 0x80000;
            CHECK((w & 0xFu) == A64_NE, "branch condition %u, expected NE", w & 0xFu);
            CHECK(imm == -3, "branch offset %d words, expected -3", imm);
            CHECK(4 + imm == 1, "branch does not land on the loop top");
        }
    }

    printf("flags are only read where this translator produced them\n");
    {
        /* mov rax,1 ; jz +0 ; ret  -- the jz would read flags that nothing produced.
         *
         * This case used to be `add rax,1`, which was a fair example only while the
         * emitted ADD did not set flags. x86's ADD does set them, so the translator now
         * emits ADDS and that sequence translates correctly - leaving the guard with no
         * coverage if this test had simply been deleted. A MOV sets no flags on either
         * architecture, so refusing it is right and stays right. */
        /* disp 0, so the jz targets the RET and stays inside the buffer: a
         * displacement of 2 would leave the function and be refused for that
         * reason first, never reaching the flag check under test. */
        static const uint8_t bad[] = { 0x48,0xC7,0xC0,0x01,0x00,0x00,0x00,
                                       0x74,0x00, 0xC3 };
        st = tr_translate_function(bad, sizeof(bad), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "jz after a mov returned %s",
              tr_status_name(st));
        CHECK(f.detail && strstr(f.detail, "flags") != NULL,
              "detail '%s' does not say the problem is flags", f.detail ? f.detail : "?");
    }
    {
        /* jmp 6 ; cmp rax,0 ; jz 2 -- the jmp targets the jz itself, so on that
         * path the flags would come from wherever the jmp came from. */
        static const uint8_t bad[] = { 0xEB,0x04, 0x48,0x83,0xF8,0x00, 0x74,0xFA,
                                       0xC3 };
        st = tr_translate_function(bad, sizeof(bad), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "a branch onto a jz returned %s",
              tr_status_name(st));
        CHECK(f.detail && strstr(f.detail, "targets a conditional") != NULL,
              "detail '%s' does not explain the guarded case", f.detail ? f.detail : "?");
    }
    {
        /* cmp rax,0 ; jp 0 ; ret -- AArch64 has no parity flag at all. */
        static const uint8_t bad[] = { 0x48,0x83,0xF8,0x00, 0x7A,0x00, 0xC3 };
        st = tr_translate_function(bad, sizeof(bad), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "jp returned %s", tr_status_name(st));
        CHECK(f.detail && strstr(f.detail, "parity") != NULL,
              "detail '%s' does not say parity is the reason", f.detail ? f.detail : "?");
    }

    printf("the failure record names the instruction that actually failed\n");
    {
        /* push rsp: refused on the very first instruction, so the depth is 0 and
         * the opcode is real and worth counting.
         *
         * This case used to be `push rbp`, which was refused then because RBP had
         * no host mapping. It translates now, so keeping it here would have made
         * the test pass for a reason it was not written for. push rsp is refused
         * on its own merits and stays refused: x86 itself is ambiguous about
         * whether the pushed value is the pre- or post-decrement stack pointer,
         * and ARM64's pre-indexed store answers the other way. */
        static const uint8_t g[] = { 0x54, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "push rsp returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_STACK, "reason %s, expected guest-stack-form",
              tr_reason_name(f.reason));
        CHECK(f.fail_insns == 0, "depth %u, expected 0 - the first instruction failed",
              f.fail_insns);
        CHECK(f.fail_from_plan == 0, "a planning refusal claimed to come from a plan");
        CHECK(f.fail_op_len > 0 && f.fail_op[0] == 0x54u,
              "recorded opcode %02X, expected 54 (push rsp)", f.fail_op[0]);
    }
    {
        /* And the instruction that replaced it must now translate, or the change
         * above is only hiding a regression rather than recording one. */
        static const uint8_t g[] = { 0x55, 0x5D, 0xC3 };   /* push rbp; pop rbp; ret */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "push rbp; pop rbp returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.needs_gstack == 1, "a function that pushes was not marked as using "
                                   "the guest stack");
        CHECK(f.needs_frame == 0, "a function with no call was given a frame record");
    }
    {
        /* mov rax,1 ; jz 0 ; ret - refused by the flag-liveness rule, which fires
         * after planning. The record must point at the branch and must NOT offer
         * an opcode, because the branch is not what the subset lacks. The instruction
         * before the branch is a MOV rather than an ADD for the reason recorded above:
         * an ADD now sets flags and would no longer reach this rule. */
        static const uint8_t g[] = { 0x48,0xC7,0xC0,0x01,0x00,0x00,0x00,
                                     0x74,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "flags case returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_FLAGS, "reason %s, expected flags",
              tr_reason_name(f.reason));
        CHECK(f.fail_from_plan == 1,
              "a post-planning refusal did not mark itself, so its stale opcode "
              "would be counted as the cause");
        CHECK(f.fail_insns == 1, "depth %u, expected 1 (the jz is the second plan)",
              f.fail_insns);
    }
    {
        /* A function that never reaches a RET is also refused after planning. */
        static const uint8_t g[] = { 0x48,0x31,0xC0, 0x48,0x83,0xC0,0x01 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "no-RET case returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_NO_RET, "reason %s, expected no-ret",
              tr_reason_name(f.reason));
        CHECK(f.fail_from_plan == 1, "the no-RET refusal did not mark itself");
        CHECK(f.fail_insns == 2, "depth %u, expected 2 planned instructions",
              f.fail_insns);
    }

    printf("structural refusals\n");
    {
        static const uint8_t out[] = { 0x48,0x83,0xF8,0x00, 0x74,0x02, 0xEB,0x7F,
                                       0xC3 };
        st = tr_translate_function(out, sizeof(out), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "a branch leaving the function returned %s",
              tr_status_name(st));
        CHECK(f.detail && strstr(f.detail, "leaves the function") != NULL,
              "detail '%s'", f.detail ? f.detail : "?");
    }
    {
        static const uint8_t noret[] = { 0x48,0x83,0xC0,0x01 };
        st = tr_translate_function(noret, sizeof(noret), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "a function with no RET returned %s",
              tr_status_name(st));
        CHECK(f.detail && strstr(f.detail, "without a RET") != NULL,
              "detail '%s'", f.detail ? f.detail : "?");
    }
    {
        /* xor rax, rcx: a real two-operand xor, not the zeroing idiom. */
        static const uint8_t x[] = { 0x48,0x31,0xC8, 0xC3 };
        st = tr_translate_function(x, sizeof(x), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "xor with two operands returned %s",
              tr_status_name(st));
    }
    {
        /* add rsp, rax. This used to be refused because RSP had no host mapping;
         * it is now a register add against the guest stack pointer, and the frame
         * record that saves and restores X14/X15 has to appear around it. */
        static const uint8_t r[] = { 0x48,0x01,0xC4, 0xC3 };
        st = tr_translate_function(r, sizeof(r), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "add rsp,rax returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.needs_gstack == 1, "using RSP did not mark the translation as needing "
                                   "a guest stack");
        CHECK(f.n == 4, "emitted %zu words, expected 4 (STP, ADD, LDP, RET)", f.n);
        if (f.n == 4) {
            CHECK(f.words[0] == a64_stp_gstack_push(),
                  "prologue 0x%08X, expected STP X14,X15 0x%08X", f.words[0],
                  a64_stp_gstack_push());
            CHECK(f.words[1] == a64_add_reg(14, 14, 0),
                  "add rsp,rax -> 0x%08X, expected ADD X14,X14,X0 0x%08X",
                  f.words[1], a64_add_reg(14, 14, 0));
            CHECK(f.words[2] == a64_ldp_gstack_pop(),
                  "epilogue 0x%08X, expected LDP X14,X15", f.words[2]);
            CHECK(f.words[3] == a64_ret(), "last word 0x%08X, expected RET", f.words[3]);
        }
    }

    printf("cmp against a negative constant becomes CMN, not a negative SUBS\n");
    {
        static const uint8_t g[] = { 0x48,0x83,0xF8,0xFB, 0x74,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "cmp rax,-5 returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.n == 3, "emitted %zu words, expected 3", f.n);
        if (f.n == 3) {
            CHECK(f.words[0] == a64_adds_imm(A64_XZR, 0, 5),
                  "cmp rax,-5 -> 0x%08X, expected CMN 0x%08X", f.words[0],
                  a64_adds_imm(A64_XZR, 0, 5));
            CHECK(f.words[0] == 0xB100141Fu, "CMN encoding drifted");
            CHECK(f.words[1] == a64_b_cond(A64_EQ, 1), "jz -> 0x%08X", f.words[1]);
            CHECK(f.words[2] == 0xD65F03C0u, "ret -> 0x%08X", f.words[2]);
        }
    }
    {
        /* test rax,rax ; jz +0 ; ret -> TST then B.EQ */
        static const uint8_t g[] = { 0x48,0x85,0xC0, 0x74,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "test/jz returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.n == 3 && f.words[0] == 0xEA00001Fu,
              "test rax,rax -> 0x%08X, expected TST 0xEA00001F",
              f.n ? f.words[0] : 0u);
        CHECK(f.n == 3 && (f.words[1] & 0xFu) == A64_EQ,
              "jz condition is %u, expected EQ", f.n ? (f.words[1] & 0xFu) : 99u);
    }
    {
        /* An unconditional forward jmp must emit B, not B.cond. */
        static const uint8_t g[] = { 0x48,0x31,0xC0, 0xEB,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "xor/jmp/ret returned %s", tr_status_name(st));
        CHECK(f.n == 3 && f.words[1] == a64_b(1), "jmp -> 0x%08X, expected B +1",
              f.n ? f.words[1] : 0u);
        CHECK(f.branches == 1 && f.backwards == 0,
              "forward jmp counted as backward");
    }
}

static void test_unsupported_is_refused(void)
{
    tr_output o;
    tr_status st;
    /* Each of these is legal x86-64 that a real application uses constantly.
     * Every one must be refused with a reason; approximating any of them would
     * put a wrong translation into the cache. */
    static const struct { const char *what; uint8_t b[8]; size_t n; } cases[] = {
        { "cmp rax, rcx",        { 0x48, 0x39, 0xC8 }, 3 },
        { "jz  +5",              { 0x74, 0x05 }, 2 },
        { "mov rax, [rcx]",      { 0x48, 0x8B, 0x01 }, 3 },
        { "add rdx, rax",        { 0x48, 0x01, 0xC2 }, 3 },   /* rdx: not mapped */
        { "push rbp",            { 0x55 }, 1 },
        { "mov r8, 1 (REX.B)",   { 0x49, 0xC7, 0xC0, 0x01, 0x00, 0x00, 0x00 }, 7 },
        { "xorps xmm0, xmm0",    { 0x0F, 0x57, 0xC0 }, 3 },
    };
    size_t i;

    printf("everything outside the subset is refused, not approximated\n");
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        st = tr_translate_run(cases[i].b, cases[i].n, IMAGE_BASE + TEXT_VA,
                              NULL, NULL, &o);
        CHECK(st == TR_UNSUPPORTED || st == TR_INVALID,
              "%s returned %s, expected a refusal", cases[i].what,
              tr_status_name(st));
        CHECK(o.detail != NULL && strcmp(o.detail, "ok") != 0,
              "%s was refused without a reason", cases[i].what);
        CHECK(o.n == 0 || st != TR_OK, "%s produced executable words", cases[i].what);
    }

    /* A run that never reaches a RET is refused even if every instruction
     * translated: a prefix of a function is not a function. */
    {
        static const uint8_t no_ret[] = { 0x48, 0x83, 0xC1, 0x03 };
        st = tr_translate_run(no_ret, sizeof(no_ret), IMAGE_BASE + TEXT_VA,
                              NULL, NULL, &o);
        CHECK(st == TR_UNSUPPORTED, "code with no RET returned %s", tr_status_name(st));
        CHECK(o.detail && strstr(o.detail, "RET") != NULL,
              "detail '%s' does not say the run had no RET", o.detail ? o.detail : "?");
    }

    /* A negative immediate becomes SUB, and one outside 12 bits is refused. */
    {
        static const uint8_t neg[] = { 0x48, 0x83, 0xE8, 0x05, 0xC3 }; /* sub rax,5 */
        st = tr_translate_run(neg, sizeof(neg), IMAGE_BASE + TEXT_VA, NULL, NULL, &o);
        CHECK(st == TR_OK, "sub rax,5 returned %s", tr_status_name(st));
        CHECK(o.n == 2 && o.words[0] == a64_subs_imm(0, 0, 5),
              "sub rax,5 -> 0x%08X", o.n ? o.words[0] : 0u);
    }
    {
        /* GRP1 with imm32 (0x81) is in the subset, so this reaches the 12-bit
         * limit instead of being refused earlier as an unknown opcode. */
        static const uint8_t fits[] = { 0x48, 0x81, 0xC0, 0xE8, 0x03, 0x00, 0x00,
                                        0xC3 };   /* add rax, 1000 */
        static const uint8_t big[]  = { 0x48, 0x81, 0xC1, 0x00, 0x00, 0x01, 0x00,
                                        0xC3 };   /* add rcx, 0x10000 */
        st = tr_translate_run(fits, sizeof(fits), IMAGE_BASE + TEXT_VA, NULL, NULL, &o);
        CHECK(st == TR_OK, "add rax,1000 returned %s", tr_status_name(st));
        CHECK(o.n == 2 && o.words[0] == a64_adds_imm(0, 0, 1000),
              "add rax,1000 -> 0x%08X", o.n ? o.words[0] : 0u);
        st = tr_translate_run(big, sizeof(big), IMAGE_BASE + TEXT_VA, NULL, NULL, &o);
        CHECK(st == TR_UNSUPPORTED, "add rcx,0x10000 returned %s", tr_status_name(st));
        CHECK(o.detail && strstr(o.detail, "12 bits") != NULL,
              "detail '%s' does not explain the 12-bit limit", o.detail ? o.detail : "?");
    }
    {
        /* A negative imm32 must become SUB, and a negative add must too. */
        static const uint8_t subbig[] = { 0x48, 0x81, 0xE8, 0x00, 0x01, 0x00, 0x00,
                                          0xC3 };  /* sub rax, 256 */
        static const uint8_t addneg[] = { 0x48, 0x83, 0xC0, 0xFB,
                                          0xC3 };  /* add rax, -5 */
        st = tr_translate_run(subbig, sizeof(subbig), IMAGE_BASE + TEXT_VA,
                              NULL, NULL, &o);
        CHECK(st == TR_OK && o.n == 2 && o.words[0] == a64_subs_imm(0, 0, 256),
              "sub rax,256 -> 0x%08X (%s)", o.n ? o.words[0] : 0u, tr_status_name(st));
        st = tr_translate_run(addneg, sizeof(addneg), IMAGE_BASE + TEXT_VA,
                              NULL, NULL, &o);
        CHECK(st == TR_OK && o.n == 2 && o.words[0] == a64_subs_imm(0, 0, 5),
              "add rax,-5 must emit SUB -> 0x%08X (%s)",
              o.n ? o.words[0] : 0u, tr_status_name(st));
    }

    /* The two emitters must agree, word for word.
     *
     * tr_translate_run has no production caller: the sweep, the prewarmer and every
     * test that executes code all go through tr_translate_function. So it is a second
     * emitter for the same subset, kept alive by tests that pin its own output - which
     * is the weakest kind of pin, because it passes whatever this path happens to do.
     * It drifted once already, when the live path started setting flags on GRP1 and
     * this one did not, and the only reason that showed up is that a literal here
     * disagreed. Comparing the two directly turns every future change to either one
     * into a failure until they are brought back together. */
    {
        static const uint8_t both[] = {
            0x48,0xC7,0xC1,0x05,0x00,0x00,0x00,   /* mov rcx,5   */
            0x48,0x83,0xC1,0x03,                  /* add rcx,3   */
            0x48,0x83,0xE9,0x01,                  /* sub rcx,1   */
            0x48,0x89,0xC8,                       /* mov rax,rcx */
            0xC3                                  /* ret         */
        };
        tr_output o2;
        tr_func   f2;
        tr_status s1, s2;
        size_t    wi;      /* not `i`: the enclosing function already has one, and
                            * -Wshadow is on */
        s1 = tr_translate_run(both, sizeof(both), IMAGE_BASE + TEXT_VA, NULL, NULL, &o2);
        s2 = tr_translate_function(both, sizeof(both), IMAGE_BASE + TEXT_VA,
                                   NULL, NULL, &f2);
        CHECK(s1 == TR_OK && s2 == TR_OK,
              "the equivalence case returned %s from the straight-line path and %s "
              "from the live one", tr_status_name(s1), tr_status_name(s2));
        if (s1 == TR_OK && s2 == TR_OK) {
            CHECK(o2.n == f2.n,
                  "the two emitters produced %zu and %zu words for the same bytes",
                  o2.n, f2.n);
            for (wi = 0; wi < o2.n && wi < f2.n; wi++)
                CHECK(o2.words[wi] == f2.words[wi],
                      "word %zu differs: the straight-line path emitted 0x%08X, the "
                      "live one 0x%08X - the two emitters have drifted",
                      wi, o2.words[wi], f2.words[wi]);
        }
    }
}

/* Runs the whole pipeline: load, resolve by name, translate, execute, persist,
 * reload and execute again.
 *
 * Resolution by name is not a detail. An earlier version of this test took
 * exports[0] and the program still ran cleanly and still returned a plausible
 * number - 9, which is AddThree(5)+1, the wrong function called correctly. Only
 * the expected value caught it. A loader that resolves by position does not fail
 * loudly, it silently runs something else. */
static void test_pipeline(void)
{
    buf dll = build_dll(), exe = build_exe();
    pe_image pd, px;
    ptc_cache *cache;
    uint64_t dll_mid = 0, exe_mid = 0, dll_va = 0, exe_va = 0, iat_va = 0;
    uint32_t dll_off = 0, dll_rva = 0, exe_len = 18u;
    const uint8_t *dll_code = NULL;
    tr_func  fd, fx;
    resolver rs;
    uint32_t i, found = 0;
    int      saved = 0;

    printf("the whole pipeline, ending in the persistent cache\n");
    mark("parsing both images");

    CHECK(pe_load(dll.b, dll.len, &pd) == PE_OK, "dll parse: %s",
          pd.detail ? pd.detail : "?");
    CHECK(pe_load(exe.b, exe.len, &px) == PE_OK, "exe parse: %s",
          px.detail ? px.detail : "?");
    if (px.num_dlls != 1 || !px.funcs[0].name) {
        CHECK(0, "the executable has no named import to resolve");
        free(dll.b); free(exe.b);
        return;
    }
    exe_va = px.image_base + px.entry_rva;
    iat_va = px.image_base + px.dlls[0].iat_rva;

    mark("resolving the import by name, the way a loader does");
    for (i = 0; i < pd.num_exports; i++) {
        if (pd.exports[i].forwarded || !pd.exports[i].name) continue;
        if (strcmp(pd.exports[i].name, px.funcs[0].name) == 0) {
            dll_rva = pd.exports[i].rva;
            dll_va  = pd.image_base + dll_rva;
            dll_off = HDR_SIZE + (dll_rva - TEXT_VA);
            found = 1;
            break;
        }
    }
    CHECK(found, "could not resolve import '%s' in mini.dll", px.funcs[0].name);
    CHECK(dll_rva == DLL_CODE2_RVA,
          "'%s' resolved to RVA %08x, expected SumTo at %08x - resolving by "
          "position would call AddThree instead",
          px.funcs[0].name, dll_rva, DLL_CODE2_RVA);
    if (!found) { free(dll.b); free(exe.b); return; }
    dll_code = dll.b + dll_off;

    mark("translating mini.dll!SumTo, including its loop");
    CHECK(tr_translate_function(dll_code, sizeof(DLL_CODE2), dll_va, NULL, NULL,
                                &fd) == TR_OK,
          "SumTo did not translate: %s", fd.detail ? fd.detail : "?");
    CHECK(fd.n == 6, "SumTo emitted %zu words, expected 6", fd.n);
    CHECK(fd.branches == 1 && fd.backwards == 1,
          "SumTo reported %u branches, %u backwards - the loop is missing",
          fd.branches, fd.backwards);
    CHECK(fd.needs_frame == 0, "SumTo was given a frame record without a call");

    cache = ptc_create(PTC_ISA_AARCH64, PTC_ISA_X86_64, 4096u);
    CHECK(cache != NULL, "ptc_create failed");
    if (!cache) { free(dll.b); free(exe.b); return; }
    CHECK(ptc_add_module(cache, "mini.dll", dll.len, 1u,
                         ptc_hash_bytes(dll.b, dll.len), &dll_mid) == 0,
          "could not register mini.dll");

    memset(&rs, 0, sizeof(rs));
    rs.iat_guest_va = iat_va;

#if defined(__aarch64__)
    {
        void *dll_host;
        mark("mapping the translated dll");
        dll_host = code_page(fd.words, fd.n, NULL);
        CHECK(dll_host != NULL, "could not map an executable page for the dll");
        if (!dll_host) { ptc_free(cache); free(dll.b); free(exe.b); return; }

        mark("translating app.exe against the resolved import");
        rs.host_addr = (uint64_t)(uintptr_t)dll_host;
        CHECK(tr_translate_function(exe.b + HDR_SIZE, exe_len, exe_va, resolve_cb,
                                    &rs, &fx) == TR_OK,
              "exe did not translate once the import was resolved: %s",
              fx.detail ? fx.detail : "?");
        check_exe_shape(fx.words, fx.n, rs.host_addr, 5u, "real host address");
        verdict.exe_words = fx.n;
        verdict.rebuilt_matches = 1;

        mark("persisting both translations");
        CHECK(ptc_insert(cache, dll_mid, dll_va, dll_code, (uint32_t)sizeof(DLL_CODE2),
                         fd.words, (uint32_t)(fd.n * 4u), 0u) == 0,
              "could not cache the dll function");
        CHECK(ptc_add_module(cache, "app.exe", exe.len, 1u,
                             ptc_hash_bytes(exe.b, exe.len), &exe_mid) == 0,
              "could not register app.exe");
        CHECK(ptc_insert(cache, exe_mid, exe_va, exe.b + HDR_SIZE, exe_len,
                         fx.words, (uint32_t)(fx.n * 4u), 0u) == 0,
              "could not cache the exe entry");
        saved = (ptc_save(cache, CACHE_PATH) == 0);
        CHECK(saved, "ptc_save failed");
        ptc_free(cache);
        cache = NULL;

        mark("mapping and executing the translated exe");
        {
            uint64_t (*entry)(void) = (uint64_t (*)(void))
                code_page(fx.words, fx.n, NULL);
            CHECK(entry != NULL, "could not map the executable entry page");
            if (entry) {
                uint64_t r = 0;
                int to = 0, sig = 0, ok;
                mark("calling the generated entry point (child, 5s alarm)");
                ok = exec_generated(entry, &r, &to, &sig);
                mark("the generated entry point returned control");
                verdict.executed_at_all = 1;
                verdict.first_ok = ok;
                verdict.first_timed_out = to;
                verdict.first_sig = sig;
                verdict.first_result = r;
                CHECK(ok, "executing the translated exe failed%s%s",
                      to ? ": it did not terminate within 5s" : "",
                      (!ok && !to && sig) ? ": killed by a signal" : "");
                if (!ok && sig)
                    printf("  terminated by signal %d%s\n", sig,
                           to ? " (SIGALRM: the generated code never returned)" : "");
                CHECK(ok && r == 16u,
                      "entry() returned %llu, expected 16 (SumTo(5)=15, then +1)",
                      (unsigned long long)r);
                if (ok)
                    printf("  EXECUTED ON aarch64: app.exe entry -> %llu, having called "
                           "mini.dll!SumTo through its import table, five iterations "
                           "of a loop driven by cmp/jnz\n",
                           (unsigned long long)r);
            }
        }

        mark("reloading the cache and running the stored host code");
        if (saved) {
            ptc_open_result why = PTC_OPEN_OK;
            ptc_cache *re = ptc_open(CACHE_PATH, PTC_ISA_AARCH64, PTC_ISA_X86_64, &why);
            CHECK(re != NULL, "could not reopen the cache (reason %d)", (int)why);
            if (re) {
                uint64_t rd_id = 0, rx_id = 0;
                uint32_t clen = 0;
                const void *host;
                CHECK(ptc_add_module(re, "mini.dll", dll.len, 1u,
                                     ptc_hash_bytes(dll.b, dll.len), &rd_id) == 0,
                      "reopened cache lost mini.dll");
                CHECK(ptc_add_module(re, "app.exe", exe.len, 1u,
                                     ptc_hash_bytes(exe.b, exe.len), &rx_id) == 0,
                      "reopened cache lost app.exe");
                CHECK(rd_id == dll_mid && rx_id == exe_mid,
                      "module identities changed across the reopen");
                host = ptc_lookup(re, rx_id, exe_va, exe.b + HDR_SIZE, exe_len, &clen);
                CHECK(host != NULL, "the exe block missed the reopened cache");
                CHECK(clen == (uint32_t)(fx.n * 4u),
                      "reloaded %u bytes of host code, expected %zu", clen, fx.n * 4u);
                if (host && clen == fx.n * 4u && memcmp(host, fx.words, clen) == 0) {
                    uint64_t (*e2)(void) = (uint64_t (*)(void))
                        code_page((const uint32_t *)host, fx.n, NULL);
                    CHECK(e2 != NULL, "could not map the reloaded code");
                    if (e2) {
                        uint64_t r2 = 0;
                        int to2 = 0, sig2 = 0;
                        mark("executing the host code reloaded from the cache");
                        if (exec_generated(e2, &r2, &to2, &sig2)) {
                            verdict.cached_ok = 1;
                            verdict.cached_result = r2;
                            CHECK(r2 == 16u,
                                  "code loaded from the cache returned %llu, expected 16",
                                  (unsigned long long)r2);
                            printf("  EXECUTED FROM CACHE: %llu with zero retranslation\n",
                                   (unsigned long long)r2);
                        } else {
                            verdict.cached_timed_out = to2;
                            verdict.cached_sig = sig2;
                            CHECK(0, "cached host code did not run%s%s",
                                  to2 ? ": it did not terminate within 5s" : "",
                                  sig2 ? ": killed by a signal" : "");
                        }
                    }
                } else {
                    CHECK(0, "reloaded host code differs from what was translated");
                }
                host = ptc_lookup(re, rd_id, dll_va, dll_code,
                                  (uint32_t)sizeof(DLL_CODE2), &clen);
                CHECK(host != NULL, "the dll function missed the reopened cache");
                CHECK(clen == (uint32_t)(fd.n * 4u),
                      "reloaded %u bytes for the dll, expected %zu", clen, fd.n * 4u);
                CHECK(ptc_record_count(re) == 2, "reopened cache holds %zu records",
                      ptc_record_count(re));
                ptc_free(re);
            }
            remove(CACHE_PATH);
        }
    }
#else
    mark("translating app.exe against a synthetic host address");
    rs.host_addr = 0x00000000DEADB000ULL;
    CHECK(tr_translate_function(exe.b + HDR_SIZE, exe_len, exe_va, resolve_cb, &rs,
                                &fx) == TR_OK,
          "exe did not translate: %s", fx.detail ? fx.detail : "?");
    check_exe_shape(fx.words, fx.n, rs.host_addr, 5u, "bytes-only host");
    verdict.exe_words = fx.n;
    verdict.rebuilt_matches = 1;

    mark("saving the cache");
    CHECK(ptc_insert(cache, dll_mid, dll_va, dll_code, (uint32_t)sizeof(DLL_CODE2),
                     fd.words, (uint32_t)(fd.n * 4u), 0u) == 0,
          "could not cache the dll function");
    CHECK(ptc_add_module(cache, "app.exe", exe.len, 1u,
                         ptc_hash_bytes(exe.b, exe.len), &exe_mid) == 0,
          "could not register app.exe");
    CHECK(ptc_insert(cache, exe_mid, exe_va, exe.b + HDR_SIZE, exe_len,
                     fx.words, (uint32_t)(fx.n * 4u), 0u) == 0,
          "could not cache the exe entry");
    saved = (ptc_save(cache, CACHE_PATH) == 0);
    CHECK(saved, "ptc_save failed");
    if (saved) {
        ptc_open_result why = PTC_OPEN_OK;
        ptc_cache *re = ptc_open(CACHE_PATH, PTC_ISA_AARCH64, PTC_ISA_X86_64, &why);
        CHECK(re != NULL, "could not reopen the cache");
        if (re) {
            uint32_t clen = 0;
            const void *host = ptc_lookup(re, exe_mid, exe_va, exe.b + HDR_SIZE,
                                          exe_len, &clen);
            CHECK(host != NULL && clen == (uint32_t)(fx.n * 4u) &&
                  memcmp(host, fx.words, clen) == 0,
                  "the exe block did not survive the cache round trip as bytes");
            host = ptc_lookup(re, dll_mid, dll_va, dll_code,
                              (uint32_t)sizeof(DLL_CODE2), &clen);
            CHECK(host != NULL && clen == (uint32_t)(fd.n * 4u) &&
                  memcmp(host, fd.words, clen) == 0,
                  "the dll function did not survive the cache round trip as bytes");
            CHECK(ptc_record_count(re) == 2, "reopened cache holds %zu records",
                  ptc_record_count(re));
            ptc_free(re);
        }
        remove(CACHE_PATH);
    }
    ptc_free(cache);
    cache = NULL;
    printf("  SKIP: host is not aarch64 - both modules translated and cached as\n"
           "        bytes and verified through the cache, but nothing was run\n");
    printf("SKIPPED NOT aarch64\n");
#endif

    if (cache) ptc_free(cache);
    free(dll.b); free(exe.b);
}

/* ---------------------------------------------------------------- guest stack
 *
 * The guest stack model, and the traps in it.
 *
 * This section exists because of a measurement, not because it seemed like a good
 * next step. Sweeping a real shipped application bundle found 64 genuine code
 * entry points and translated none of them, and every one of the 64 died at its
 * first instruction. Two of them - the .exe entries - died on opcode 0x83 with
 * reason register-unmapped, which is `sub rsp, N`: the frame adjustment a real
 * prologue opens with, refused only because RSP had no host register. That is the
 * gap closed here.
 */

/* Attempts one write in a forked child and reports whether it COMPLETED: 1 if the
 * child stored the byte and exited cleanly, 0 if it did not.
 *
 * "Did the write complete" rather than "which signal arrived", because the two do
 * not mean the same thing under every build. A sanitizer intercepts SIGSEGV,
 * prints a report and exits non-zero, so WIFSIGNALED is false and the signal
 * number never reaches the parent - the first version of this helper returned -2
 * under AddressSanitizer and failed a test that was actually demonstrating
 * exactly what it claimed. What stays true in every build is that a write to a
 * PROT_NONE page does not complete.
 *
 * The protection itself is then checked directly and separately, below, by
 * reading the mapping's permissions rather than by provoking a fault.
 *
 * Forking at all is not optional: a containment property asserted only by the
 * absence of a crash is not asserted. If the guard pages were missing the write
 * would land in whatever the allocator put there, and the test would pass. */
static int write_completed(char *addr)
{
    pid_t pid;
    int   status = 0;

    fflush(stdout);
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        *addr = 0x5A;
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 1 : 0;
}

#if defined(__linux__)
/* Reads the permissions of the mapping that contains addr from /proc/self/maps.
 *
 * This is the direct statement of the containment property: the pages either side
 * of the arena are mapped with no permissions at all. It does not depend on a
 * fault being delivered to anyone, so sanitizers cannot change the answer.
 *
 * Returns 1 on success and writes a four-character permission string such as
 * "---p" or "rw-p". Returns 0 if the address is in no mapping listed. */
static int mapping_perms(uintptr_t addr, char out[5])
{
    FILE *f = fopen("/proc/self/maps", "r");
    char  line[512];
    int   found = 0;

    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long lo = 0, hi = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx", &lo, &hi) == 2) {
            /* the permission field follows the range after a space */
            char *sp = strchr(line, ' ');
            if (sp && sp[1] && sscanf(sp + 1, "%7s", perms) == 1) {
                if ((uintptr_t)lo <= addr && addr < (uintptr_t)hi) {
                    memcpy(out, perms, 4);
                    out[4] = '\0';
                    found = 1;
                    break;
                }
            }
        }
    }
    fclose(f);
    return found;
}
#endif

static void test_guest_stack_arena(void)
{
    gs_arena a;
    long ps = sysconf(_SC_PAGESIZE);

    printf("the guest stack arena is bounded, and the bounds are real\n");
    memset(&a, 0, sizeof a);
    CHECK(gs_alloc(4096, &a) == 1, "gs_alloc failed: %s", gs_last_error());
    if (!a.usable) return;

    CHECK(a.guards == 1, "no guard pages were placed around the arena");
    CHECK(a.usable_size >= 4096u, "usable size %zu is smaller than the %u requested",
          a.usable_size, 4096u);
    CHECK(ps > 0 && (a.usable_size % (size_t)ps) == 0,
          "usable size %zu is not a whole number of pages", a.usable_size);
    CHECK(a.map_size == a.usable_size + 2u * (size_t)ps,
          "mapping is %zu bytes, expected usable %zu plus two guard pages",
          a.map_size, a.usable_size);
    CHECK((a.top & 15u) == 0,
          "initial guest RSP 0x%llX is not 16-byte aligned",
          (unsigned long long)a.top);
    CHECK(a.top == (uint64_t)(uintptr_t)(a.usable + a.usable_size) - GS_TOP_HEADROOM,
          "guest RSP does not start GS_TOP_HEADROOM below the high end of the arena");

    CHECK(gs_contains(&a, a.top - 8u) == 1, "the first slot below the top is outside");
    /* The assertion this replaces read == 0 and described the bug as though it were
     * the contract: the initial guest RSP sat in the high guard page, so the first
     * `pop`, `leave` or [rsp+d] load in any translated function faulted. 86 records on
     * a real game module died that way. A `push` pre-decrements and so never noticed,
     * which is why most functions still worked and this read as an occasional crash. */
    CHECK(gs_contains(&a, a.top) == 1,
          "the initial guest RSP is not inside the arena: a callee reads [rsp] for the "
          "return address its caller pushed, so this address must be readable");
    CHECK(gs_contains(&a, a.top + 8u) == 1,
          "[rsp+8] must be readable too: that is the caller's argument home space");
    /* The displacement that actually faulted on a real module: eleven functions read
     * their fifth argument at a positive displacement from the initial RSP and died on
     * the first byte past a 64-byte window. Arguments past the fourth are pushed by the
     * caller, so a callee reads them above its own RSP on entry. */
    CHECK(gs_contains(&a, a.top + 0x40u) == 1,
          "[rsp+0x40] must be readable: that is where a callee finds a fifth argument, "
          "and 11 functions on a real module faulted there");
    CHECK(gs_contains(&a, a.top + GS_TOP_HEADROOM - 8u) == 1,
          "the whole headroom must be readable, not just its first slots");
    CHECK(gs_contains(&a, a.top + GS_TOP_HEADROOM) == 0,
          "the headroom above the initial RSP must end before the guard page does, or "
          "it is not headroom");
    CHECK(gs_contains(&a, (uint64_t)(uintptr_t)a.usable) == 1,
          "the first usable byte is outside the arena");
    CHECK(gs_used(&a, a.top) == 0, "an untouched stack reports %zu bytes used",
          gs_used(&a, a.top));
    CHECK(gs_used(&a, a.top - 64u) == 64u, "64 bytes taken reports %zu",
          gs_used(&a, a.top - 64u));
    CHECK(gs_used(&a, a.top + 8u) == 0, "a pointer above the top reports %zu used",
          gs_used(&a, a.top + 8u));

    /* The writable region really is writable, and the guards really are not.
     * Each call is made once and stored: the CHECK macro evaluates its condition
     * and, on failure, its message arguments too, so a helper with a side effect
     * written into both forks twice and reports a different signal than the one
     * it tested. */
    {
        int w0 = write_completed(a.usable);
        int w1 = write_completed((char *)(uintptr_t)a.top - 8);
        /* The decisive one, and it is host-independent: before the fix this address was
         * in the PROT_NONE high guard and the write did not complete. */
        int wt = write_completed((char *)(uintptr_t)a.top);
        int g_lo = write_completed(a.usable - 1);
        int g_hi = write_completed(a.usable + a.usable_size);
        CHECK(w0 == 1, "the first usable byte could not be written");
        CHECK(w1 == 1, "the first stack slot below the top could not be written");
        CHECK(wt == 1,
              "the initial guest RSP itself could not be written: a pop or a leave "
              "would fault on it, and so would any load at [rsp+d]");
        CHECK(g_lo == 0,
              "a write BELOW the arena completed: a runaway guest stack would walk "
              "into whatever the allocator put there");
        CHECK(g_hi == 0, "a write ABOVE the arena completed");
    }
#if defined(__linux__)
    /* And the reason those writes did not complete, stated directly rather than
     * inferred: the guard pages carry no permissions at all. */
    {
        char pu[5] = {0}, pl[5] = {0}, ph[5] = {0};
        int  oku = mapping_perms((uintptr_t)a.usable, pu);
        int  okl = mapping_perms((uintptr_t)a.usable - 1u, pl);
        int  okh = mapping_perms((uintptr_t)a.usable + a.usable_size, ph);
        CHECK(oku == 1 && strcmp(pu, "rw-p") == 0,
              "the usable region has permissions '%s', expected rw-p", oku ? pu : "?");
        CHECK(okl == 1 && strcmp(pl, "---p") == 0,
              "the low guard has permissions '%s', expected ---p (no access at all)",
              okl ? pl : "?");
        CHECK(okh == 1 && strcmp(ph, "---p") == 0,
              "the high guard has permissions '%s', expected ---p", okh ? ph : "?");
    }
#else
    printf("  (mapping permissions not checked: no /proc/self/maps on this host)\n");
#endif

    gs_free(&a);
    CHECK(a.map_base == NULL, "gs_free left the arena looking allocated");
    CHECK(gs_alloc(0, &a) == 0, "a zero-byte arena was accepted");
    CHECK(gs_last_error() != NULL && gs_last_error()[0] != '\0',
          "a refused arena gave no reason");
}

static void test_guest_stack_translation(void)
{
    tr_func   f;
    tr_status st;

    printf("the prologue a real function opens with now translates\n");
    {
        /* sub rsp,0x28 ; add rsp,0x28 ; ret - the exact shape that was refused as
         * register-unmapped on every real code entry point measured. */
        static const uint8_t g[] = { 0x48,0x83,0xEC,0x28, 0x48,0x83,0xC4,0x28, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "sub rsp,0x28 returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.reason == TRR_OK, "a successful translation reported reason %s",
              tr_reason_name(f.reason));
        CHECK(f.needs_gstack == 1, "adjusting RSP did not mark the translation as "
                                   "needing a guest stack");
        CHECK(f.needs_frame == 0, "a function with no call was given a frame record");
        CHECK(f.n == 5, "emitted %zu words, expected 5 (STP,SUB,ADD,LDP,RET)", f.n);
        if (f.n == 5) {
            CHECK(f.words[0] == a64_stp_gstack_push(),
                  "prologue 0x%08X, expected STP X14,X15,[SP,#-16]! 0x%08X",
                  f.words[0], a64_stp_gstack_push());
            CHECK(f.words[1] == a64_subs_imm(14, 14, 0x28),
                  "sub rsp,0x28 -> 0x%08X, expected SUBS X14,X14,#0x28 "
                  "0x%08X - a GRP1 with a register destination writes flags in x86, "
                  "so it does here too",
                  f.words[1], a64_subs_imm(14, 14, 0x28));
            CHECK(f.words[2] == a64_adds_imm(14, 14, 0x28),
                  "add rsp,0x28 -> 0x%08X, expected ADDS X14,X14,#0x28", f.words[2]);
            CHECK(f.words[3] == a64_ldp_gstack_pop(),
                  "epilogue 0x%08X, expected LDP X14,X15,[SP],#16", f.words[3]);
            CHECK(f.words[4] == a64_ret(), "last word 0x%08X, expected RET", f.words[4]);
        }
        /* Cacheability. No absolute arena address may appear in the words, or the
         * translation would only be valid in the process that produced it and
         * could not be persisted - which is one of the three requirements this
         * project was asked to meet. The translator takes no arena argument at
         * all, which is the structural reason; this checks the consequence. */
        {
            size_t i;
            int materialises = 0;
            for (i = 0; i < f.n; i++) {
                uint32_t w = f.words[i];
                if ((w & 0xFF800000u) == 0xD2800000u ||   /* MOVZ Xd */
                    (w & 0xFF800000u) == 0xF2800000u)     /* MOVK Xd */
                    materialises = 1;
            }
            CHECK(!materialises,
                  "a stack-only translation materialises an absolute constant, so it "
                  "would not be reusable from a cache in another process");
        }
    }
    {
        /* The full prologue and epilogue a compiler emits, with a local:
         *   push rbp; mov rbp,rsp; sub rsp,0x20;
         *   mov [rbp-8],rax; mov rax,[rbp-8];
         *   leave; ret */
        static const uint8_t g[] = {
            0x55, 0x48,0x89,0xE5, 0x48,0x83,0xEC,0x20,
            0x48,0x89,0x45,0xF8, 0x48,0x8B,0x45,0xF8,
            0xC9, 0xC3
        };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "a real prologue/epilogue returned %s: %s",
              tr_status_name(st), f.detail ? f.detail : "?");
        CHECK(f.insns == 7, "planned %u guest instructions, expected 7", f.insns);
        CHECK(f.needs_gstack == 1, "not marked as using the guest stack");
        CHECK(f.n == 10, "emitted %zu words, expected 10", f.n);
        if (f.n == 10) {
            CHECK(f.words[1] == a64_str_pre(15, 14, -8),
                  "push rbp -> 0x%08X, expected STR X15,[X14,#-8]! 0x%08X",
                  f.words[1], a64_str_pre(15, 14, -8));
            CHECK(f.words[2] == a64_mov_reg(15, 14),
                  "mov rbp,rsp -> 0x%08X, expected MOV X15,X14", f.words[2]);
            CHECK(f.words[3] == a64_subs_imm(14, 14, 0x20),
                  "sub rsp,0x20 -> 0x%08X", f.words[3]);
            CHECK(f.words[4] == a64_stur(0, 15, -8),
                  "mov [rbp-8],rax -> 0x%08X, expected STUR X0,[X15,#-8] 0x%08X",
                  f.words[4], a64_stur(0, 15, -8));
            CHECK(f.words[5] == a64_ldur(0, 15, -8),
                  "mov rax,[rbp-8] -> 0x%08X, expected LDUR X0,[X15,#-8] 0x%08X",
                  f.words[5], a64_ldur(0, 15, -8));
            CHECK(f.words[6] == a64_mov_reg(14, 15),
                  "leave's mov rsp,rbp -> 0x%08X, expected MOV X14,X15", f.words[6]);
            CHECK(f.words[7] == a64_ldr_post(15, 14, 8),
                  "leave's pop rbp -> 0x%08X, expected LDR X15,[X14],#8 0x%08X",
                  f.words[7], a64_ldr_post(15, 14, 8));
            CHECK(f.words[8] == a64_ldp_gstack_pop(),
                  "epilogue 0x%08X, expected LDP X14,X15", f.words[8]);
        }
    }
    {
        /* A call and a stack adjustment in the same function need BOTH records,
         * and the pops have to come off in the reverse of the pushes. */
        static const uint8_t g[] = { 0x48,0x83,0xEC,0x20, 0x50, 0x58,
                                     0x48,0x83,0xC4,0x20, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "push/pop pair returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        /* Seven words, and counting them is the point: STP prologue, sub rsp,
         * push, pop, add rsp, LDP epilogue, RET. Both frame records have to be
         * there and the two pushes have to be inside them. */
        CHECK(f.n == 7, "emitted %zu words, expected 7", f.n);
        if (f.n == 7) {
            CHECK(f.words[0] == a64_stp_gstack_push(), "prologue 0x%08X", f.words[0]);
            CHECK(f.words[1] == a64_subs_imm(14, 14, 0x20),
                  "sub rsp,0x20 -> 0x%08X", f.words[1]);
            CHECK(f.words[2] == a64_str_pre(0, 14, -8),
                  "push rax -> 0x%08X, expected STR X0,[X14,#-8]!", f.words[2]);
            CHECK(f.words[3] == a64_ldr_post(0, 14, 8),
                  "pop rax -> 0x%08X, expected LDR X0,[X14],#8", f.words[3]);
            CHECK(f.words[4] == a64_adds_imm(14, 14, 0x20),
                  "add rsp,0x20 -> 0x%08X", f.words[4]);
            CHECK(f.words[5] == a64_ldp_gstack_pop(), "epilogue 0x%08X", f.words[5]);
            CHECK(f.words[6] == a64_ret(), "last word 0x%08X, expected RET", f.words[6]);
        }
    }

    printf("the stack model refuses what it does not lay out, rather than aiming at it\n");
    {
        /* mod=00 rm=101 is RIP-relative in 64-bit mode, NOT [rbp]. It arrives
         * with has_sib == 0 and a 4-byte displacement, so a base-resolution step
         * that only looked at rm would read module data as a stack local. */
        static const uint8_t g[] = { 0x48,0x8B,0x05,0x10,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rip+0x10] returned %s", tr_status_name(st));
        /* This used to assert memory-not-on-guest-stack, the one bucket every
         * unmodelled addressing form shared. It now has its own reason, because a
         * RIP-relative operand is translatable and the other two are not: a caller
         * can fix this one by supplying an image base, and no amount of image base
         * fixes an absolute disp32 or a general-register dereference. A histogram
         * that cannot tell those apart cannot say which is worth doing next. */
        CHECK(f.reason == TRR_IMG_BASE,
              "a RIP-relative load with no image base was reported as %s, "
              "expected image-base-unknown", tr_reason_name(f.reason));
    }
    {
        /* mod=00 with SIB base=101 is an absolute disp32 with NO base register.
         * It arrives with sib_base == 5, the same value RBP has. */
        static const uint8_t g[] = { 0x48,0x8B,0x04,0x25,0x10,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[abs] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_ABS_ADDR,
              "an absolute-address load was reported as %s, expected "
              "absolute-addressing", tr_reason_name(f.reason));
    }
    {
        /* A dereference through a general register IS translatable now, but this
         * entry point supplies an image base and no image *size*, and a bound with
         * no extent to check against is not a bound. So the refusal here is about the
         * missing size, not about a missing memory model - a different reason with a
         * different fix, which is the whole point of giving it one. */
        static const uint8_t g[] = { 0x48,0x8B,0x01, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rcx] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_IMG_BASE,
              "reported as %s, expected image-base-unknown: a register-base access "
              "needs the image extent, which this entry point does not take",
              tr_reason_name(f.reason));
    }
    {
        /* An index register makes it scaled addressing: mov rax,[rsp+rax]. */
        static const uint8_t g[] = { 0x48,0x8B,0x04,0x04, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rsp+rax] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_GUEST_MEM,
              "a scaled index was reported as %s, expected memory-not-on-guest-stack",
              tr_reason_name(f.reason));
    }
    {
        /* [rbp+0x10] reaches into the CALLER's frame - the saved frame pointer,
         * the return address, incoming stack arguments. This model puts the
         * return address in X30 and arguments in registers, so reading that
         * memory would return arena garbage shaped like a value. */
        static const uint8_t g[] = { 0x48,0x8B,0x45,0x10, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rbp+0x10] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_STACK,
              "a caller-frame access was reported as %s, expected guest-stack-form",
              tr_reason_name(f.reason));
        CHECK(f.detail && strstr(f.detail, "caller's frame") != NULL,
              "detail '%s' does not say whose frame the problem is",
              f.detail ? f.detail : "?");
    }
    {
        /* [rsp-8] is the SysV red zone, unmapped below the arena. */
        static const uint8_t g[] = { 0x48,0x8B,0x44,0x24,0xF8, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rsp-8] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_STACK, "reported as %s", tr_reason_name(f.reason));
    }
    {
        /* A local further than a signed 9-bit offset reaches. */
        static const uint8_t g[] = { 0x48,0x8B,0x85,0x00,0xFE,0xFF,0xFF, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "mov rax,[rbp-0x200] returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_IMM_RANGE,
              "an out-of-range displacement was reported as %s, expected "
              "immediate-too-large", tr_reason_name(f.reason));
    }
    {
        /* ret imm16 pops arguments and so changes the caller's stack pointer. */
        static const uint8_t g[] = { 0x55, 0xC2,0x08,0x00 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED, "ret 8 returned %s", tr_status_name(st));
        CHECK(f.reason == TRR_STACK, "reported as %s", tr_reason_name(f.reason));
    }
    {
        /* push rsp / pop rsp: refused on the architecture's own ambiguity, not on
         * convenience. */
        static const uint8_t a[] = { 0x54, 0xC3 };
        static const uint8_t b[] = { 0x5C, 0xC3 };
        st = tr_translate_function(a, sizeof(a), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
              "push rsp returned %s / %s", tr_status_name(st), tr_reason_name(f.reason));
        st = tr_translate_function(b, sizeof(b), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
              "pop rsp returned %s / %s", tr_status_name(st), tr_reason_name(f.reason));
    }
    {
        /* push imm8 sign-extends: -1 must not become 255. */
        static const uint8_t g[] = { 0x6A,0xFF, 0x58, 0xC3 };   /* push -1; pop rax; ret */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "push imm8 returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        /* -1 sign-extends to all 64 bits set, so materialising it takes MOVZ plus
         * three MOVK, then the store, inside the usual STP/LDP pair and with a
         * pop and RET after: nine words. The index of the MOVZ is 1, not 0 -
         * word 0 is the prologue. */
        CHECK(f.n == 9, "emitted %zu words, expected 9", f.n);
        if (f.n == 9) {
            CHECK(f.words[0] == a64_stp_gstack_push(), "prologue 0x%08X", f.words[0]);
            CHECK(f.words[1] == a64_movz_x(16, 0xFFFFu),
                  "push -1 materialises 0x%08X, expected MOVZ X16,#0xFFFF 0x%08X",
                  f.words[1], a64_movz_x(16, 0xFFFFu));
            CHECK(f.words[2] == a64_movk_x(16, 0xFFFFu, 16),
                  "second chunk 0x%08X, expected MOVK X16,#0xFFFF,LSL#16", f.words[2]);
            CHECK(f.words[5] == a64_str_pre(16, 14, -8),
                  "the store 0x%08X, expected STR X16,[X14,#-8]!", f.words[5]);
            CHECK(f.words[6] == a64_ldr_post(0, 14, 8),
                  "pop rax 0x%08X, expected LDR X0,[X14],#8", f.words[6]);
            CHECK(f.words[8] == a64_ret(), "last word 0x%08X, expected RET", f.words[8]);
        }
    }
}

#if defined(__aarch64__)
/* Appends MOVZ/MOVK for a 64-bit constant and returns the new length. */
static size_t append_const(uint32_t *prog, size_t n, unsigned rd, uint64_t v)
{
    unsigned sh;
    prog[n++] = a64_movz_x(rd, (uint16_t)(v & 0xFFFFu));
    for (sh = 16u; sh < 64u; sh += 16u) {
        uint16_t c = (uint16_t)((v >> sh) & 0xFFFFu);
        if (c) prog[n++] = a64_movk_x(rd, c, sh);
    }
    return n;
}

/* Builds a runnable program around a translated body: the calling contract the
 * guest stack model assumes, written out as instructions.
 *
 *   STP X29,X30,[SP,#-16]!     preserve what the C caller owns
 *   STP X14,X15,[SP,#-16]!     preserve the callee-saved regs about to be clobbered
 *   X0  = argument               guest RAX arrives holding the first argument
 *   X14 = arena top              guest RSP arrives pointing into a gs_arena
 *   BL  body
 *   LDP X14,X15,[SP],#16
 *   LDP X29,X30,[SP],#16
 *   RET                        back to C, X0 still holding the body's result
 *   body...
 *
 * Saving X29/X30 matters and is easy to miss: the BL overwrites X30, and a
 * wrapper that then executed RET without restoring it would jump to its own
 * epilogue forever. That is the same class of bug the frame record was added for
 * in an earlier milestone, one level up. */
/* imgbase is the host address the guest image is mapped at, loaded into X19 for
 * the body's RIP-relative accesses; 0 when the body has none. X19/X20 are saved
 * and restored unconditionally, which costs two words and means a translated
 * function cannot leak a register its caller expects preserved. */
/* The call table X21 points at. Declared here rather than next to the test that uses
 * it because build_trampoline has to load it into X21, and it sits inside the same
 * aarch64 guard for the same reason: on a non-aarch64 host nothing reads either
 * variable and -Werror=unused-variable is right to say so. */
static uint64_t test_calltab;
static uint64_t calltab_slots[4];

static size_t build_trampoline(uint32_t *prog, uint64_t arg, uint64_t gtop,
                               uint64_t imgbase,
                               const uint32_t *body, size_t body_n)
{
    size_t n = 0, bl;

    prog[n++] = a64_stp_frame_push();
    prog[n++] = a64_stp_gstack_push();
    prog[n++] = a64_stp_imgbase_push();
    /* X21 is callee-saved, and this trampoline is entered from C, so clobbering it
     * without saving is an AAPCS violation whether or not the caller happens to be
     * holding anything there. It was clobbered from the moment the call table landed:
     * the three STP helpers cover X29/X30, X14/X15 and X19/X20, and X21 is in none of
     * them. Nothing caught it because the generated code is called through a function
     * pointer in a child process that keeps nothing live across the call - which is
     * luck, not a guarantee, and the same luck has already been mistaken for
     * correctness once in this file. One register, so STR/LDR rather than a pair;
     * LDP with Rt == Rt2 is CONSTRAINED UNPREDICTABLE and this suite has already paid
     * for that once. */
    prog[n++] = a64_str_pre(21u, 31u, -16);
    n = append_const(prog, n, 0u, arg);
    n = append_const(prog, n, 14u, gtop);
    /* Guest RBP gets the same value as guest RSP: the state a real callee sees on
     * entry, before its own `push rbp; mov rbp,rsp`. Without it X15 holds whatever
     * the calling process left there, and a function that reads [rbp-8] without
     * establishing a frame dereferences that. Not detectable by inspection -
     * LDUR X0,[X15,#-8] is a correct rendering whatever X15 contains. */
    n = append_const(prog, n, 15u, gtop);
    n = append_const(prog, n, 19u, imgbase);
    /* X21: the call table a guest-to-guest call loads its target from. Set from a file
     * scope variable rather than a new parameter so the dozen existing callers of this
     * helper are untouched; they never emit P_CALL_TABLE, so zero is inert for them. */
    n = append_const(prog, n, 21u, test_calltab);
    bl = n;
    prog[n++] = 0u;                          /* BL, patched once the body is placed */
    prog[n++] = a64_ldr_post(21u, 31u, 16);  /* exact reverse of the push order */
    prog[n++] = a64_ldp_imgbase_pop();
    prog[n++] = a64_ldp_gstack_pop();
    prog[n++] = a64_ldp_frame_pop();
    prog[n++] = a64_ret();
    prog[bl]  = a64_bl((int32_t)(n - bl));   /* the body starts right after the wrapper */
    memcpy(prog + n, body, body_n * sizeof body[0]);
    return n + body_n;
}

#define TRAMP_MAX 256u   /* three bridged import calls plus the wrapper do not fit in 96 */

static int run_guest(const char *what, const uint8_t *g, size_t glen,
                     const gs_arena *a, uint64_t arg, uint64_t *result,
                     int *sig)
{
    tr_func   f;
    tr_status st = tr_translate_function(g, glen, IMAGE_BASE, NULL, NULL, &f);
    uint32_t  prog[TRAMP_MAX];
    size_t    n, plen = 0;
    void     *page;
    int       to = 0, s = 0, ok;

    if (sig) *sig = 0;
    if (st != TR_OK) {
        CHECK(0, "%s: translation returned %s: %s", what, tr_status_name(st),
              f.detail ? f.detail : "?");
        return 0;
    }
    if (f.n + 24u > TRAMP_MAX) {
        CHECK(0, "%s: body of %zu words does not fit the trampoline", what, f.n);
        return 0;
    }
    n = build_trampoline(prog, arg, a->top, 0, f.words, f.n);
    page = code_page(prog, n, &plen);
    if (!page) { CHECK(0, "%s: could not map an executable page", what); return 0; }
    ok = exec_generated((uint64_t (*)(void))page, result, &to, &s);
    if (sig) *sig = s;
    if (to) { CHECK(0, "%s: timed out - the generated code did not terminate", what); }
    munmap(page, plen);
    return ok;
}

static void test_guest_stack_executes(void)
{
    gs_arena a;
    uint64_t r = 0;
    int      sig = 0;

    printf("executing the guest stack model on real ARM64\n");
    if (!gs_alloc(4096, &a)) {
        CHECK(0, "could not allocate a guest stack arena: %s", gs_last_error());
        return;
    }

    /* A local stored and loaded back. This is the case that cannot be checked by
     * inspection: STUR and LDUR both look plausible whichever way the base and
     * displacement are wired, and only executing them against real memory shows
     * whether [rbp-8] addressed the slot that was written. */
    {
        static const uint8_t g[] = {
            0x55, 0x48,0x89,0xE5, 0x48,0x83,0xEC,0x20,
            0x48,0x89,0x45,0xF8, 0x48,0x8B,0x45,0xF8,
            0x48,0x83,0xC0,0x07, 0xC9, 0xC3
        };
        if (run_guest("locals round trip", g, sizeof(g), &a, 5u, &r, &sig))
            CHECK(r == 12u, "mov [rbp-8],rax; mov rax,[rbp-8]; add rax,7 with rax=5 "
                            "returned %llu, expected 12", (unsigned long long)r);
        else
            CHECK(0, "locals round trip did not run%s%s", sig ? " (signal " : "",
                  sig ? ")" : "");
    }

    /* Exact stack arithmetic. The function returns its own guest RSP after a
     * balanced prologue and epilogue, so the answer is an address: if any
     * adjustment went the wrong way or by the wrong amount, the returned value
     * differs. push rbp takes 8 bytes and nothing else moves RSP, so the result
     * has to be exactly the arena top minus 8. */
    {
        static const uint8_t g[] = {
            0x55, 0x48,0x89,0xE5, 0x48,0x83,0xEC,0x20, 0x48,0x83,0xC4,0x20,
            0x48,0x89,0xE0, 0x5D, 0xC3
        };
        if (run_guest("stack arithmetic", g, sizeof(g), &a, 0u, &r, &sig)) {
            CHECK(r == a.top - 8u,
                  "guest RSP after a balanced prologue is 0x%llX, expected 0x%llX "
                  "(arena top minus the 8 bytes push rbp took)",
                  (unsigned long long)r, (unsigned long long)(a.top - 8u));
            CHECK(gs_contains(&a, r) == 1, "the returned guest RSP is outside the arena");
            CHECK(gs_used(&a, r) == 8u, "the function left %zu bytes taken, expected 8",
                  gs_used(&a, r));
        } else {
            CHECK(0, "stack arithmetic did not run");
        }
    }

    /* push and pop have to agree with each other about where the value went. The
     * writeback is part of the encoding, so a store that advanced the pointer by
     * a different amount than the load would read the neighbouring slot. */
    {
        static const uint8_t g[] = { 0x50, 0x59, 0x48,0x89,0xC8, 0x48,0x83,0xC0,0x01,
                                     0xC3 };
        if (run_guest("push/pop agreement", g, sizeof(g), &a, 41u, &r, &sig))
            CHECK(r == 42u, "push rax; pop rcx; mov rax,rcx; add rax,1 with rax=41 "
                            "returned %llu, expected 42", (unsigned long long)r);
        else
            CHECK(0, "push/pop agreement did not run");
    }

    /* RSP-relative locals, which go through the SIB path rather than the plain
     * RBP one: a different base register and the opposite displacement sign. */
    {
        static const uint8_t g[] = {
            0x48,0x83,0xEC,0x20, 0x48,0x89,0x44,0x24,0x10,
            0x48,0x8B,0x44,0x24,0x10, 0x48,0x83,0xC4,0x20,
            0x48,0x83,0xC0,0x02, 0xC3
        };
        if (run_guest("rsp-relative local", g, sizeof(g), &a, 100u, &r, &sig))
            CHECK(r == 102u, "mov [rsp+0x10],rax; mov rax,[rsp+0x10]; add rax,2 with "
                             "rax=100 returned %llu, expected 102",
                  (unsigned long long)r);
        else
            CHECK(0, "rsp-relative local did not run");
    }

    /* Containment. A guest loop that pushes forever must die at the guard page
     * rather than walking down into whatever the host has below the arena. This
     * is the property that makes translating `sub rsp, N` safe at all: the
     * translator does not bound the guest's stack depth, so the arena has to. */
    {
        static const uint8_t g[] = {
            0x48,0xC7,0xC0,0x01,0x00,0x00,0x00,   /* mov rax,1     */
            0x50,                                 /* push rax      */
            0xEB,0xFD,                            /* jmp back to push */
            0xC3
        };
        tr_func f;
        CHECK(tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f) == TR_OK,
              "the runaway-push loop did not translate: %s", f.detail ? f.detail : "?");
        fflush(stdout);
        run_guest("runaway push", g, sizeof(g), &a, 0u, &r, &sig);
        CHECK(sig == SIGSEGV,
              "a guest loop pushing without limit ended with signal %d, expected "
              "SIGSEGV at the arena's guard page", sig);
    }

    /* A frame-pointer-relative read in a function that never establishes a frame.
     *
     * This is the case the 19 SIGSEGVs were. Every other test here either builds a
     * frame first (`push rbp; mov rbp,rsp`) or uses `lea`, which computes an address
     * without dereferencing it and so returns a garbage *value* from a garbage X15
     * instead of faulting. Only a bare load through RBP distinguishes an
     * uninitialised frame pointer from an initialised one.
     *
     * The slot is pre-filled so the assertion is about more than survival: a
     * trampoline that set X15 to any other in-arena address would still return
     * cleanly and load the wrong slot. */
    {
        static const uint8_t g[] = { 0x48,0x8B,0x45,0xF8, 0xC3 };  /* mov rax,[rbp-8] */
        const uint64_t want = 0x0BADF00DDEADBEEFULL;
        tr_func f;
        *(uint64_t *)(uintptr_t)(a.top - 8u) = want;
        CHECK(tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f) == TR_OK,
              "mov rax,[rbp-8] did not translate");
        fflush(stdout);
        if (run_guest("bare [rbp-8] load", g, sizeof(g), &a, 0u, &r, &sig)) {
            CHECK(sig == 0,
                  "reading [rbp-8] with no frame established ended with signal %d: "
                  "guest RBP was not initialised, so the load went to whatever the "
                  "process left in X15", sig);
            CHECK(r == want,
                  "loaded %#llx, expected the qword placed at the arena top - a "
                  "frame pointer set to any other in-arena address passes the "
                  "signal check and still reads the wrong slot",
                  (unsigned long long)r);
        }
    }

    gs_free(&a);
    printf("  EXECUTED ON aarch64: guest stack model - locals, exact stack "
           "arithmetic, push/pop agreement, a runaway contained by a guard "
           "page, and a frame-pointer read with no frame established\n");
}
#else
static void test_guest_stack_executes(void)
{
    printf("executing the guest stack model on real ARM64\n");
    printf("  SKIP: host is not aarch64 - encodings and refusals were checked, "
           "the arena was checked, nothing generated was run\n");
}
#endif
/* ------------------------------------------------------- the buffer cap
 *
 * Recorded as its own section because of what it cost. Measured on a shipped
 * application bundle, the second largest refusal bucket was 62 code entry points
 * every one reported as `unsupported-opcode` with no opcode attributable. The
 * cause was not an instruction at all: the sweep hands the translator a whole code
 * section, the module's section was larger than the 1 MiB cap, and the refusal
 * carried the reason the record is initialised to before pass 1. Those 62
 * functions were never examined, and the histogram said they had been found
 * unsupported - which sent the work at the wrong thing.
 */
static void test_buffer_cap_is_named(void)
{
    tr_func   f;
    tr_status st;

    printf("a buffer the translator refuses to examine says so, and does not "
           "claim an opcode\n");

    /* One byte past the old 1 MiB cap, holding nothing but a RET: the function is
     * trivially translatable, so any refusal can only come from the cap. It must
     * now translate, because a real module's code section is far larger than
     * 1 MiB and rejecting it rejected every export in the module. */
    {
        size_t n = (1u << 20) + 4096u;
        uint8_t *code = calloc(n, 1u);
        CHECK(code != NULL, "could not allocate a %zu-byte buffer", n);
        if (code) {
            code[0] = 0xC3;
            st = tr_translate_function(code, n, IMAGE_BASE, NULL, NULL, &f);
            CHECK(st == TR_OK, "a bare RET in a %zu-byte section returned %s: %s",
                  n, tr_status_name(st), f.detail ? f.detail : "?");
            CHECK(f.insns == 1, "planned %u instructions, expected 1", f.insns);
            free(code);
        }
    }

    /* Past the current cap, the refusal must name the buffer - and must not reuse
     * the reason that means "I decoded this and it is outside the subset". */
    {
        size_t n = (size_t)TRF_MAX_CODE_BYTES + 4096u;
        uint8_t *code = calloc(n, 1u);
        CHECK(code != NULL, "could not allocate a %zu-byte buffer", n);
        if (code) {
            code[0] = 0xC3;
            st = tr_translate_function(code, n, IMAGE_BASE, NULL, NULL, &f);
            CHECK(st == TR_INVALID, "an oversized buffer returned %s", tr_status_name(st));
            CHECK(f.reason == TRR_BUFFER,
                  "an oversized buffer was reported as %s: the same label a real "
                  "unsupported instruction gets, which is what made 62 unexamined "
                  "functions look like 62 unsupported opcodes",
                  tr_reason_name(f.reason));
            CHECK(f.fail_op_len == 0 && f.fail_insns == 0,
                  "an unexamined buffer reported fail_op_len=%u fail_insns=%u",
                  f.fail_op_len, f.fail_insns);
            CHECK(f.detail && strstr(f.detail, "TRF_MAX_CODE_BYTES") != NULL,
                  "detail '%s' does not name the limit", f.detail ? f.detail : "?");
            free(code);
        }
    }

    /* The other guard that runs before pass 1 had the same defect. */
    {
        static const uint8_t g[] = { 0xC3 };
        st = tr_translate_function_at(g, sizeof(g), IMAGE_BASE, 99u, NULL, NULL, &f);
        CHECK(st == TR_INVALID, "a start offset past the end returned %s",
              tr_status_name(st));
        CHECK(f.reason == TRR_BUFFER,
              "reported as %s, expected code-buffer-rejected", tr_reason_name(f.reason));
    }

    /* Discovery marks are one BIT per guest byte. If the granularity were a byte,
     * ten one-byte instructions sharing a bitmap byte would look already-seen
     * after the first, discovery would stop, and the translation would be short -
     * silently, because a prefix of a function still emits valid words. */
    {
        static const uint8_t g[] = {
            0x50,0x50,0x50,0x50,0x50,0x50,0x50,0x50,0x50,0x50, 0xC3
        };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "ten one-byte pushes then ret returned %s: %s",
              tr_status_name(st), f.detail ? f.detail : "?");
        CHECK(f.insns == 11, "planned %u of 11 instructions: discovery lost the ones "
                             "that share a bitmap byte with an earlier one", f.insns);
        CHECK(f.n == 13, "emitted %zu words, expected 13 (STP + 10 STR + LDP + RET)",
              f.n);
    }
}


/* ------------------------------------------------------- 32-bit operand forms
 *
 * x86-64 code is full of 32-bit register operations, and measured on a shipped
 * bundle they were the cheapest large blocker: `B8` and `B9` - mov r32, imm32 -
 * accounted for 9 of the 64 real code entry points, more than any stack form now
 * does.
 *
 * The mapping is exact rather than approximated, and the reason is worth stating
 * because it is what makes this cheap: a 32-bit operation in x86-64 zero-extends
 * its result into the full 64-bit register, and a W-form operation in AArch64
 * zero-extends into the X register. Same rule, both architectures, so there is no
 * mask to emit and no upper half to clean up. What has to be right is emitting the
 * W form at all - an X form would leave the upper half stale and produce a value
 * that looks correct in a 32-bit view and is wrong as a 64-bit one.
 */
static void test_width32_translation(void)
{
    tr_func   f;
    tr_status st;

    printf("32-bit operations emit W forms, which zero-extend exactly as x86-64 does\n");
    {
        /* mov eax,5 ; ret -> MOVZ W0,#5 */
        static const uint8_t g[] = { 0xB8,0x05,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov eax,5 returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.n == 2, "emitted %zu words, expected 2", f.n);
        if (f.n == 2) {
            CHECK(f.words[0] == a64_movz_w(0, 5),
                  "mov eax,5 -> 0x%08X, expected MOVZ W0,#5 0x%08X",
                  f.words[0], a64_movz_w(0, 5));
            CHECK(f.words[0] == 0x528000A0u, "MOVZ W0,#5 encoding drifted: 0x%08X",
                  f.words[0]);
            CHECK((f.words[0] & 0x80000000u) == 0,
                  "a 32-bit move emitted an X form: 0x%08X has sf set", f.words[0]);
        }
    }
    {
        /* mov eax,-1 zero-extends: two W words, and no third or fourth, because a
         * 32-bit value has no bits above 31 to materialise. */
        static const uint8_t g[] = { 0xB8,0xFF,0xFF,0xFF,0xFF, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov eax,-1 returned %s", tr_status_name(st));
        CHECK(f.n == 3, "emitted %zu words, expected 3 (MOVZ W, MOVK W, RET)", f.n);
        if (f.n == 3) {
            CHECK(f.words[0] == a64_movz_w(0, 0xFFFFu), "first word 0x%08X", f.words[0]);
            CHECK(f.words[1] == a64_movk_w(0, 0xFFFFu, 16), "second word 0x%08X",
                  f.words[1]);
        }
    }
    {
        /* The same immediate through the 64-bit opcode sign-extends instead, and
         * needs four words to do it. Same source immediate, opposite extension:
         * this is the pair that a width mistake gets wrong silently. */
        static const uint8_t g[] = { 0x48,0xC7,0xC0,0xFF,0xFF,0xFF,0xFF, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov rax,-1 returned %s", tr_status_name(st));
        CHECK(f.n == 5, "emitted %zu words, expected 5 (MOVZ X + 3 MOVK X + RET)", f.n);
        if (f.n == 5) {
            CHECK(f.words[0] == a64_movz_x(0, 0xFFFFu), "first word 0x%08X", f.words[0]);
            CHECK(f.words[3] == a64_movk_x(0, 0xFFFFu, 48),
                  "the top chunk is missing: word 3 is 0x%08X", f.words[3]);
        }
    }
    {
        /* REX.B reaches the extended registers: mov r8d,5 -> MOVZ W6,#5, because
         * guest R8 maps to host X6. */
        static const uint8_t g[] = { 0x41,0xB8,0x05,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov r8d,5 returned %s: %s", tr_status_name(st),
              f.detail ? f.detail : "?");
        CHECK(f.n == 2 && f.words[0] == a64_movz_w(6, 5),
              "mov r8d,5 -> 0x%08X, expected MOVZ W6,#5 0x%08X",
              f.n ? f.words[0] : 0u, a64_movz_w(6, 5));
    }
    /* mov r64, imm64 moved from refused to translated, and is tested in
     * test_lea_and_imm64_translation below. */
    {
        /* The arithmetic and flag-setting forms, 32-bit. */
        static const uint8_t a[] = { 0x89,0xC8, 0xC3 };            /* mov eax,ecx */
        static const uint8_t b[] = { 0x01,0xC8, 0xC3 };            /* add eax,ecx */
        static const uint8_t c[] = { 0x29,0xC8, 0xC3 };            /* sub eax,ecx */
        static const uint8_t d[] = { 0x31,0xC0, 0xC3 };            /* xor eax,eax */
        static const uint8_t e[] = { 0x39,0xC8, 0x74,0x00, 0xC3 }; /* cmp eax,ecx; jz */
        static const uint8_t h[] = { 0x85,0xC0, 0x74,0x00, 0xC3 }; /* test eax,eax; jz */
        static const uint8_t i[] = { 0x83,0xF8,0xFB, 0x74,0x00, 0xC3 }; /* cmp eax,-5 */
        struct { const char *what; const uint8_t *g; size_t n; uint32_t want; } cases[] = {
            { "mov eax,ecx",   a, sizeof a, a64_mov_reg_w(0, 1) },
            { "add eax,ecx",   b, sizeof b, a64_add_reg_w(0, 0, 1) },
            { "sub eax,ecx",   c, sizeof c, a64_sub_reg_w(0, 0, 1) },
            { "xor eax,eax",   d, sizeof d, a64_movz_w(0, 0) },
            { "cmp eax,ecx",   e, sizeof e, a64_subs_reg_w(A64_XZR, 0, 1) },
            { "test eax,eax",  h, sizeof h, a64_ands_reg_w(A64_XZR, 0, 0) },
            /* cmp against a negative constant still has to become CMN, in W form:
             * a subtract-immediate field is unsigned at either width. */
            { "cmp eax,-5",    i, sizeof i, a64_adds_w_imm(A64_XZR, 0, 5) },
        };
        size_t k;
        for (k = 0; k < sizeof cases / sizeof cases[0]; k++) {
            memset(&f, 0, sizeof f);
            st = tr_translate_function(cases[k].g, cases[k].n, IMAGE_BASE, NULL, NULL, &f);
            CHECK(st == TR_OK, "%s returned %s: %s", cases[k].what, tr_status_name(st),
                  f.detail ? f.detail : "?");
            CHECK(f.n >= 1 && f.words[0] == cases[k].want,
                  "%s -> 0x%08X, expected 0x%08X", cases[k].what,
                  f.n ? f.words[0] : 0u, cases[k].want);
            CHECK(f.n >= 1 && (f.words[0] & 0x80000000u) == 0,
                  "%s emitted an X form for a 32-bit operation: 0x%08X",
                  cases[k].what, f.n ? f.words[0] : 0u);
        }
    }
    {
        /* Regression guard: the 64-bit forms must not have moved when the W forms
         * were added, since both now come out of one shared derivation. */
        static const uint8_t a[] = { 0x48,0x89,0xC8, 0xC3 };   /* mov rax,rcx */
        static const uint8_t b[] = { 0x48,0x31,0xC0, 0xC3 };   /* xor rax,rax */
        memset(&f, 0, sizeof f);
        st = tr_translate_function(a, sizeof(a), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK && f.n == 2 && f.words[0] == 0xAA0103E0u,
              "mov rax,rcx -> 0x%08X, expected 0xAA0103E0", f.n ? f.words[0] : 0u);
        memset(&f, 0, sizeof f);
        st = tr_translate_function(b, sizeof(b), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK && f.n == 2 && f.words[0] == 0xD2800000u,
              "xor rax,rax -> 0x%08X, expected 0xD2800000", f.n ? f.words[0] : 0u);
    }
}

/* GRP1 writes flags, so a conditional branch straight after one is now translatable -
 * and in exactly one combination it still is not. These four cases are the whole rule,
 * checked at translation level so they run on every host rather than only under QEMU.
 *
 * AArch64 has no negative immediate, so the emitter picks ADDS or SUBS from the sign of
 * the effect. Where the emitted direction matches the guest's the flags are identical;
 * where it does not, carry and overflow are not, because x86 sets CF from a borrow out
 * of a subtraction and ARM sets C from a carry out of an addition. `sub rax,-5` is the
 * mismatch and stays refused. Producing flags nobody declared is harmless; declaring
 * flags that are wrong would let a branch take the wrong edge. */
static void test_grp1_flags_translation(void)
{
    /* add rax,1 ; jz -> ret ; ret */
    static const uint8_t addpos[] = { 0x48,0x83,0xC0,0x01, 0x74,0x00, 0xC3 };
    /* sub rcx,1 ; jz -> ret ; ret */
    static const uint8_t subpo[]  = { 0x48,0x83,0xE9,0x01, 0x74,0x00, 0xC3 };
    /* sub rax,-5 ; jz -> ret ; ret - the inexact direction */
    static const uint8_t subneg[] = { 0x48,0x83,0xE8,0xFB, 0x74,0x00, 0xC3 };
    /* add rax,-5 ; jz -> ret ; ret - a negative add, which emits an exact SUBS */
    static const uint8_t addneg[] = { 0x48,0x83,0xC0,0xFB, 0x74,0x00, 0xC3 };
    tr_func   f;
    tr_status st;

    printf("GRP1 flags reach the branch that follows, except where they would be wrong\n");

    st = tr_translate_function(addpos, sizeof(addpos), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "add rax,1 followed by jz returned %s (%s) - x86 sets flags "
                       "here, so refusing this was giving up an exact translation",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_word(&f, a64_adds_imm(0u, 0u, 1u)),
              "add rax,1 did not emit ADDS X0,X0,#1");
        CHECK(!has_word(&f, a64_add_x_imm(0u, 0u, 1u)),
              "add rax,1 still emits the flag-clearing ADD, which the jz after it "
              "would read as stale flags");
    }

    st = tr_translate_function(subpo, sizeof(subpo), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "sub rcx,1 followed by jz returned %s", tr_status_name(st));
    if (st == TR_OK)
        CHECK(has_word(&f, a64_subs_imm(1u, 1u, 1u)),
              "sub rcx,1 did not emit SUBS X1,X1,#1");

    st = tr_translate_function(addneg, sizeof(addneg), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "add rax,-5 followed by jz returned %s", tr_status_name(st));
    if (st == TR_OK)
        CHECK(has_word(&f, a64_subs_imm(0u, 0u, 5u)),
              "add rax,-5 did not emit SUBS X0,X0,#5: adding -5 and subtracting 5 are "
              "the same arithmetic, flags included");

    st = tr_translate_function(subneg, sizeof(subneg), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_FLAGS,
          "sub rax,-5 followed by jz returned %s/%s, expected a flags refusal - the "
          "emitted form would be an addition of 5, whose carry and overflow are not "
          "the ones x86 sets", tr_status_name(st), tr_reason_name(f.reason));
    CHECK(f.detail && strstr(f.detail, "flags") != NULL,
          "the refusal says '%s', which does not name flags as the problem",
          f.detail ? f.detail : "?");
}

/* The bounds check around a guest-pointer access ends by branching over a trap, and the
 * check itself branches to that same trap. Both displacements are computed rather than
 * written as literals, but the property worth pinning is not the number - it is where the
 * branch lands. A displacement that is one word short still lands on a valid
 * instruction, inside the access it was meant to skip, and every word of the result
 * decodes cleanly. So: find the trap, and require that the word before it steps over it
 * and that some conditional branch lands exactly on it. */
static int bounds_trap_is_wired(const tr_func *f)
{
    size_t   i, brk = (size_t)-1;
    int      reached = 0;

    for (i = 0; i < f->n; i++)
        if (f->words[i] == a64_brk(A64_BRK_GUEST_OOB)) { brk = i; break; }
    if (brk == (size_t)-1 || brk == 0) return 0;
    if (f->words[brk - 1u] != a64_b(2)) return 0;
    for (i = 0; i < brk; i++) {
        uint32_t w = f->words[i];
        int32_t  imm;
        if ((w >> 24) != 0x54u) continue;            /* not a conditional branch */
        imm = (int32_t)((w >> 5) & 0x7FFFFu);
        if (imm >= 0x40000) imm -= 0x80000;
        if (imm > 0 && i + (size_t)imm == brk) { reached = 1; break; }
    }
    return reached;
}

/* GRP1 and mov-imm through a POINTER held in a guest register: 305 and 197 functions on
 * a real module stopped here, and the reason named exactly what was missing - a run-time
 * bounds check around the access, which the loads and stores through a guest pointer
 * already had. What is new is that the check now wraps a read-modify-write, so the host
 * address has to stay live across three words instead of one. */
static void test_grp1_guest_pointer(void)
{
    static const uint64_t img_va = 0x140000000ULL;
    static const uint64_t img_sz = 0x2000ULL;
    /* add qword [rbx+8],1 ; ret */
    static const uint8_t addq[] = { 0x48,0x83,0x43,0x08,0x01, 0xC3 };
    /* sub qword [rbx+8],2 ; ret */
    static const uint8_t subq[] = { 0x48,0x83,0x6B,0x08,0x02, 0xC3 };
    /* cmp qword [rbx],3 ; ret */
    static const uint8_t cmpq[] = { 0x48,0x83,0x3B,0x03, 0xC3 };
    /* add dword [rbx+8],1 ; ret */
    static const uint8_t addd[] = { 0x83,0x43,0x08,0x01, 0xC3 };
    /* mov qword [rbx],0x2A ; ret */
    static const uint8_t stq[]  = { 0x48,0xC7,0x03,0x2A,0x00,0x00,0x00, 0xC3 };
    /* mov dword [rbx],0x10002 ; ret - a value needing two words to build */
    static const uint8_t std_[] = { 0xC7,0x03,0x02,0x00,0x01,0x00, 0xC3 };
    /* add qword [rbx],0x10000 ; ret - past the 12-bit field */
    static const uint8_t big[]  = { 0x48,0x81,0x03,0x00,0x00,0x01,0x00, 0xC3 };
    tr_func   f;
    tr_status st;
    size_t    i, stores;

    printf("translating GRP1 and mov-imm through a guest pointer register\n");

    st = tr_translate_function_img(addq, sizeof(addq), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "add qword [rbx+8],1 returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_ldur(16u, 17u, 0), a64_adds_imm(16u, 16u, 1u),
                          a64_stur(16u, 17u, 0)),
              "add qword [rbx+8],1 did not emit LDUR X16,[X17] / ADDS X16,X16,#1 / "
              "STUR X16,[X17] - the host address has to stay in X17 across all three");
        CHECK(f.needs_imgbase == 1,
              "a bounds-checked access did not request the image-base frame record");
        CHECK(f.needs_gstack == 0,
              "a register-base access asked for the guest stack arena it does not use");
        CHECK(bounds_trap_is_wired(&f),
              "the bounds check does not branch onto its own trap, or the trap is not "
              "stepped over - a displacement short by one word lands inside the access");
    }

    st = tr_translate_function_img(subq, sizeof(subq), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "sub qword [rbx+8],2 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_ldur(16u, 17u, 0), a64_subs_imm(16u, 16u, 2u),
                          a64_stur(16u, 17u, 0)),
              "sub qword [rbx+8],2 did not emit LDUR / SUBS X16,X16,#2 / STUR");
        CHECK(bounds_trap_is_wired(&f), "the trap around the subtract is not wired");
    }

    st = tr_translate_function_img(cmpq, sizeof(cmpq), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp qword [rbx],3 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_ldur(16u, 17u, 0), a64_subs_imm(31u, 16u, 3u),
                          a64_b(2)),
              "cmp qword [rbx],3 did not emit LDUR / SUBS XZR,X16,#3 and then step "
              "over the trap - the word after the compare is what proves it stored "
              "nothing");
        stores = 0;
        for (i = 0; i < f.n; i++)
            if (f.words[i] == a64_stur(16u, 17u, 0) || f.words[i] == a64_stur_w(16u, 17u, 0))
                stores++;
        CHECK(stores == 0, "cmp qword [rbx],3 emitted %zu store(s) through the pointer",
              stores);
        CHECK(bounds_trap_is_wired(&f),
              "the trap around the compare is not wired: with one word less to skip, "
              "the bounds branch has to land closer, and it is the same calculation");
    }

    st = tr_translate_function_img(addd, sizeof(addd), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "add dword [rbx+8],1 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_ldur_w(16u, 17u, 0), a64_adds_w_imm(16u, 16u, 1u),
                          a64_stur_w(16u, 17u, 0)),
              "add dword [rbx+8],1 did not use the 32-bit load/arith/store encoders, "
              "so the zero-extension a 32-bit x86 write performs would not happen");
        CHECK(bounds_trap_is_wired(&f), "the trap around the 32-bit form is not wired");
    }

    st = tr_translate_function_img(stq, sizeof(stq), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "mov qword [rbx],0x2A returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_movz_x(16u, 0x2Au), a64_stur(16u, 17u, 0), a64_b(2)),
              "mov qword [rbx],0x2A did not build the value in X16 and store it "
              "through X17");
        CHECK(bounds_trap_is_wired(&f), "the trap around the store is not wired");
    }

    /* A value too large for one MOVZ is built in two words, and both are inside the
     * region the bounds branch has to skip - which is the case that a fixed
     * displacement would get wrong. */
    st = tr_translate_function_img(std_, sizeof(std_), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "mov dword [rbx],0x10002 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_movz_w(16u, 0x0002u), a64_movk_w(16u, 0x0001u, 16u),
                          a64_stur_w(16u, 17u, 0)),
              "mov dword [rbx],0x10002 did not build the value in two words and store it");
        CHECK(bounds_trap_is_wired(&f),
              "the trap around a two-word constant is not wired: the branch has to skip "
              "the constant as well as the store");
    }

    /* The immediate still has to fit the arithmetic's field. */
    st = tr_translate_function_img(big, sizeof(big), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMM_RANGE,
          "0x81 with a 0x10000 immediate through a pointer returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));

    /* Without an image base there is nothing to bound against, and the refusal says so
     * rather than folding into the general memory bucket. */
    st = tr_translate_function_img(addq, sizeof(addq), img_va + 0x100, 0, 0, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a register-base read-modify-write with no image base returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));

    /* No image base at all means the plain entry point refuses it too. */
    st = tr_translate_function(addq, sizeof(addq), img_va + 0x100, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "without an image base the pointer form returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));
}

/* movzx, movsx and movsxd - 0F B6, 0F B7, 0F BE, 0F BF and 63.
 *
 * These were the largest two-byte blocker on a real module, 183 functions stopping at
 * 0F B6 alone, and they are also where the width rules are easiest to get subtly wrong:
 * x86 zeroes or sign-extends the source into the destination AND, for a 32-bit
 * destination, zeroes the upper half of the register. The AArch64 equivalents differ by
 * one bit in the encoding - UBFM against SBFM, and the Wt form of a sign-extending load
 * against the Xt form - so every case below pins the word rather than the status. */
static void test_width_conversions(void)
{
    static const uint64_t img_va = 0x140000000ULL;
    static const uint64_t img_sz = 0x2000ULL;
    static const uint64_t g_rva  = 0x1000ULL;      /* a global, at a 16-bit RVA */
    /* movzx eax,cl */
    static const uint8_t zx32r[] = { 0x0F,0xB6,0xC1, 0xC3 };
    /* movzx rax,cl */
    static const uint8_t zx64r[] = { 0x48,0x0F,0xB6,0xC1, 0xC3 };
    /* movzx eax,cx */
    static const uint8_t zxh[]   = { 0x0F,0xB7,0xC1, 0xC3 };
    /* movsx eax,cl */
    static const uint8_t sx32r[] = { 0x0F,0xBE,0xC1, 0xC3 };
    /* movsx rax,cx */
    static const uint8_t sx64h[] = { 0x48,0x0F,0xBF,0xC1, 0xC3 };
    /* movsxd rax,ecx */
    static const uint8_t sxd[]   = { 0x48,0x63,0xC1, 0xC3 };
    /* movsxd eax,ecx - the pair with no single AArch64 equivalent */
    static const uint8_t sxd32[] = { 0x63,0xC1, 0xC3 };
    /* movzx r9d, r11b: REX.R and REX.B both set, no REX.W */
    static const uint8_t zxrex[] = { 0x45,0x0F,0xB6,0xCB, 0xC3 };
    /* movzx eax,[rbp-8] */
    static const uint8_t zx32m[] = { 0x0F,0xB6,0x45,0xF8, 0xC3 };
    /* movsx eax,[rbp-8] */
    static const uint8_t sx32m[] = { 0x0F,0xBE,0x45,0xF8, 0xC3 };
    /* movsx rax,[rbp-8] */
    static const uint8_t sx64m[] = { 0x48,0x0F,0xBE,0x45,0xF8, 0xC3 };
    /* movsxd rax,[rbp-8] */
    static const uint8_t sxdm[]  = { 0x48,0x63,0x45,0xF8, 0xC3 };
    /* movzx eax,[rsp] - a SIB-encoded stack base */
    static const uint8_t zxrsp[] = { 0x0F,0xB6,0x04,0x24, 0xC3 };
    /* movzx eax,[rbx] */
    static const uint8_t zxptr[] = { 0x0F,0xB6,0x03, 0xC3 };
    /* movsx rax,[rbx] */
    static const uint8_t sxptr[] = { 0x48,0x0F,0xBE,0x03, 0xC3 };
    /* movsxd rax,[rbx] */
    static const uint8_t sxdptr[]= { 0x48,0x63,0x03, 0xC3 };
    /* movzx eax,[rbx+rcx*4] - a scaled index, which needs a shift and a second live
     * register and is refused on its own terms rather than as an unknown opcode */
    static const uint8_t zxidx[] = { 0x0F,0xB6,0x04,0x8B, 0xC3 };
    uint8_t   rip[12];
    size_t    k;
    tr_func   f;
    tr_status st;

    printf("translating movzx, movsx and movsxd\n");

    /* ---- register sources: one bit-field operation each ---- */
    st = tr_translate_function(zx32r, sizeof(zx32r), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_ubfm_w(0u, 1u, 0u, 7u),
          "movzx eax,cl emitted 0x%08X, expected UXTB W0,W1 0x%08X - a 32-bit "
          "destination has to zero the upper half, which the W form does and the X "
          "form does not",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_ubfm_w(0u,1u,0u,7u));

    st = tr_translate_function(zx64r, sizeof(zx64r), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_ubfm_x(0u, 1u, 0u, 7u),
          "movzx rax,cl emitted 0x%08X, expected UBFX X0,X1,#0,#8 0x%08X",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_ubfm_x(0u,1u,0u,7u));

    st = tr_translate_function(zxh, sizeof(zxh), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_ubfm_w(0u, 1u, 0u, 15u),
          "movzx eax,cx emitted 0x%08X, expected the 16-bit field 0x%08X",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_ubfm_w(0u,1u,0u,15u));

    st = tr_translate_function(sx32r, sizeof(sx32r), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_sbfm_w(0u, 1u, 0u, 7u),
          "movsx eax,cl emitted 0x%08X, expected SXTB W0,W1 0x%08X - SBFM, not UBFM: "
          "the bits above the field are a sign extension and not zeroes",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_sbfm_w(0u,1u,0u,7u));

    st = tr_translate_function(sx64h, sizeof(sx64h), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_sbfm_x(0u, 1u, 0u, 15u),
          "movsx rax,cx emitted 0x%08X, expected SXTH X0,X1 0x%08X",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_sbfm_x(0u,1u,0u,15u));

    st = tr_translate_function(sxd, sizeof(sxd), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_sbfm_x(0u, 1u, 32u, 63u),
          "movsxd rax,ecx emitted 0x%08X, expected SXTW 0x%08X",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_sbfm_x(0u,1u,32u,63u));
    CHECK(f.needs_gstack == 0 && f.needs_imgbase == 0,
          "a register-to-register conversion asked for a frame record it does not use");

    st = tr_translate_function(sxd32, sizeof(sxd32), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_UNSUPPORTED_OP,
          "movsxd eax,ecx returned %s/%s, expected a refusal naming the opcode",
          tr_status_name(st), tr_reason_name(f.reason));
    CHECK(f.detail && strstr(f.detail, "movsxd") != NULL,
          "the refusal says '%s', which does not name the instruction it declined",
          f.detail ? f.detail : "?");

    /* Both extension bits set at once. Getting either wrong selects a different
     * register and every emitted word stays a legal encoding. */
    st = tr_translate_function(zxrex, sizeof(zxrex), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n >= 1 && f.words[0] == a64_ubfm_w(7u, 9u, 0u, 7u),
          "movzx r9d,r11b emitted 0x%08X, expected UXTB W7,W9 0x%08X - R9 maps to X7 "
          "and R11 to X9, and a dropped REX.R or REX.B would name X0 and X3 instead",
          st == TR_OK && f.n ? f.words[0] : 0u, a64_ubfm_w(7u,9u,0u,7u));

    /* ---- guest-stack sources: the narrow load IS the conversion ---- */
    st = tr_translate_function(zx32m, sizeof(zx32m), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "movzx eax,[rbp-8] returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_word(&f, a64_ldurb(0u, 15u, -8)),
              "movzx eax,[rbp-8] did not emit LDURB W0,[X15,#-8]");
        CHECK(f.needs_gstack == 1,
              "reading a byte off the guest stack did not ask for the arena");
    }

    st = tr_translate_function(sx32m, sizeof(sx32m), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldursb_w(0u, 15u, -8)),
          "movsx eax,[rbp-8] emitted the wrong load: a 32-bit destination needs the "
          "Wt form of the sign-extending byte load, or the sign extension survives "
          "into the upper half that x86 zeroes");

    st = tr_translate_function(sx64m, sizeof(sx64m), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldursb(0u, 15u, -8)),
          "movsx rax,[rbp-8] did not emit LDURSB X0,[X15,#-8]");
    CHECK(st == TR_OK && !has_word(&f, a64_ldursb_w(0u, 15u, -8)),
          "movsx rax,[rbp-8] used the 32-bit form, which would zero the upper half of "
          "a 64-bit destination");

    st = tr_translate_function(sxdm, sizeof(sxdm), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldursw(0u, 15u, -8)),
          "movsxd rax,[rbp-8] did not emit LDURSW X0,[X15,#-8]");

    st = tr_translate_function(zxrsp, sizeof(zxrsp), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldurb(0u, 14u, 0)),
          "movzx eax,[rsp] did not read a byte from X14, the host register RSP maps to");

    /* ---- RIP-relative sources: the RVA in X16, then the narrow load through X19 ---- */
    memset(rip, 0, sizeof rip);
    k = 0;
    rip[k++] = 0x0F; rip[k++] = 0xB6; rip[k++] = 0x05;
    {   int64_t d = (int64_t)(g_rva - 0x100ULL) - 7;
        rip[k++] = (uint8_t)(d & 0xFF); rip[k++] = (uint8_t)((d >> 8) & 0xFF);
        rip[k++] = (uint8_t)((d >> 16) & 0xFF); rip[k++] = (uint8_t)((d >> 24) & 0xFF);
    }
    rip[k++] = 0xC3;
    st = tr_translate_function_img(rip, k, img_va + 0x100, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "movzx eax,[rip+g] returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        /* The load follows the RVA immediately. RET does not: asking for the image
         * base adds an epilogue record between them, which is why this is a pair and
         * not a triple. */
        CHECK(has_seq3(&f, a64_movz_x(16u, (uint16_t)g_rva),
                          a64_ldrb_reg(0u, 19u, 16u), a64_ldp_imgbase_pop()),
              "movzx eax,[rip+g] did not emit MOVZ X16,#RVA / LDRB W0,[X19,X16] / "
              "the image-base epilogue");
        CHECK(f.needs_imgbase == 1, "a RIP-relative load did not ask for the image base");
    }

    /* out of the image */
    memset(rip, 0, sizeof rip);
    k = 0;
    rip[k++] = 0x0F; rip[k++] = 0xB6; rip[k++] = 0x05;
    {   int64_t d = (int64_t)(img_sz + 0x100ULL) - 7;
        rip[k++] = (uint8_t)(d & 0xFF); rip[k++] = (uint8_t)((d >> 8) & 0xFF);
        rip[k++] = (uint8_t)((d >> 16) & 0xFF); rip[k++] = (uint8_t)((d >> 24) & 0xFF);
    }
    rip[k++] = 0xC3;
    st = tr_translate_function_img(rip, k, img_va + 0x100, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a movzx reaching past the image returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));

    /* ---- pointer sources: bounds-checked, and the bound covers the width ---- */
    st = tr_translate_function_img(zxptr, sizeof(zxptr), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK, "movzx eax,[rbx] returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_word(&f, a64_ldurb(0u, 17u, 0)),
              "movzx eax,[rbx] did not load the byte through the bounds-checked "
              "address in X17");
        CHECK(bounds_trap_is_wired(&f),
              "the trap around a byte load through a pointer is not wired");
        /* The compare is against image_size minus the width of the access, so that
         * the last byte touched is inside the mapping and not only the first. */
        CHECK(has_word(&f, a64_movz_x(16u, (uint16_t)(img_sz - 1u))),
              "a byte access through a pointer did not bound against image_size-1, so "
              "it would allow a read whose last byte is outside the mapping");
    }

    st = tr_translate_function_img(sxptr, sizeof(sxptr), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldursb(0u, 17u, 0)),
          "movsx rax,[rbx] did not emit the sign-extending byte load");
    if (st == TR_OK)
        CHECK(has_word(&f, a64_movz_x(16u, (uint16_t)(img_sz - 1u))),
              "a byte load bounded against the wrong limit");

    st = tr_translate_function_img(sxdptr, sizeof(sxdptr), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_OK && has_word(&f, a64_ldursw(0u, 17u, 0)),
          "movsxd rax,[rbx] did not emit the sign-extending word load");
    if (st == TR_OK)
        CHECK(has_word(&f, a64_movz_x(16u, (uint16_t)(img_sz - 4u))),
              "a word load bounded against image_size-1 instead of image_size-4, which "
              "would let the top three bytes of the access fall outside the mapping");

    /* ---- and the forms that stay refused say which ---- */
    st = tr_translate_function_img(zxidx, sizeof(zxidx), img_va + 0x100, 0, img_va,
                                   img_sz, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_GUEST_MEM,
          "movzx eax,[rbx+rcx*4] returned %s/%s, expected a memory-model refusal that "
          "names the scaled index rather than an unknown opcode",
          tr_status_name(st), tr_reason_name(f.reason));
}

#if defined(__aarch64__)
/* GRP1's own flags, executed on real ARM64.
 *
 * x86's `add`/`sub`/`cmp` with an immediate all write flags, and until now only the
 * compare did in the emitted code - so `sub rcx,1 ; jnz loop` was refused for want of
 * flags the guest instruction really does produce. Emitting SUBS/ADDS instead of
 * SUB/ADD supplies them, and these two programs are the evidence that what arrives is
 * what x86 would have set: one drives a countdown loop with no compare anywhere in it,
 * the other separates the 32-bit from the 64-bit flag result. */
static void test_grp1_flags_execute(void)
{
    gs_arena a;
    uint64_t r = 0;
    int      sig = 0;

    printf("executing a branch driven by GRP1's own flags\n");
    if (!gs_alloc(4096, &a)) {
        CHECK(0, "could not allocate a guest stack arena: %s", gs_last_error());
        return;
    }

    /* mov rcx,5 ; xor rax,rax ; L: add rax,rcx ; sub rcx,1 ; jnz L ; ret
     *
     * There is no cmp in this program. The branch reads the flags `sub rcx,1` wrote.
     * The sum 5+4+3+2+1 is 15, and the three ways this can go wrong all give a
     * different number: no flags at all and the branch is refused before it runs,
     * flags that never clear and it loops until the alarm, flags that clear a
     * iteration early and the sum is short. */
    {   static const uint8_t g[] = { 0x48,0xC7,0xC1,0x05,0x00,0x00,0x00,
                                     0x48,0x31,0xC0,
                                     0x48,0x01,0xC8,
                                     0x48,0x83,0xE9,0x01,
                                     0x75,0xF7,
                                     0xC3 };
        if (run_guest("64-bit countdown on SUB's own flags", g, sizeof(g), &a, 0u,
                      &r, &sig))
            CHECK(r == 15u,
                  "5+4+3+2+1 returned %llu, expected 15 - the branch reads the flags "
                  "`sub rcx,1` writes, and there is no cmp in the program",
                  (unsigned long long)r);
        else
            CHECK(0, "the countdown did not run");
    }

    /* mov rcx,0x100000000 ; sub ecx,1 ; js -> nine ; mov eax,7 ; ret ; mov eax,9 ; ret
     *
     * The counter's upper half is dirty on purpose. `sub ecx,1` is a 32-bit
     * operation, so the result is 0xFFFFFFFF and the sign flag comes from bit 31:
     * JS is taken and the program returns 9. A translation that emitted the 64-bit
     * SUBS instead would compute the same low half but take N from bit 63, which is
     * clear, fall through, and return 7. Both are plausible return values from a
     * program that ran to completion without trapping, which is what makes this
     * worth running rather than only checking the emitted word. */
    {   static const uint8_t g[] = { 0x48,0xB9,0x00,0x00,0x00,0x00,0x01,0x00,0x00,0x00,
                                     0x83,0xE9,0x01,
                                     0x78,0x06,
                                     0xB8,0x07,0x00,0x00,0x00,
                                     0xC3,
                                     0xB8,0x09,0x00,0x00,0x00,
                                     0xC3 };
        if (run_guest("32-bit SUB sets N from bit 31", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 9u,
                  "sub ecx,1 on a dirty upper half returned %llu, expected 9: the "
                  "sign flag must come from bit 31 of the 32-bit result, and 7 would "
                  "mean a 64-bit SUBS took it from bit 63", (unsigned long long)r);
        else
            CHECK(0, "the 32-bit sign-flag case did not run");
    }

    gs_free(&a);
    printf("  EXECUTED ON aarch64: GRP1 flags - a countdown loop with no compare in "
           "it, and a 32-bit subtract whose sign flag reaches a branch\n");
}
#else
static void test_grp1_flags_execute(void)
{
    printf("executing a branch driven by GRP1's own flags\n");
    printf("  SKIP: host is not aarch64 - nothing was run\n");
}
#endif

#if defined(__aarch64__)
static void test_width32_executes(void)
{
    gs_arena a;
    uint64_t r = 0;
    int      sig = 0;

    printf("executing 32-bit forms on real ARM64, where zero-extension is observable\n");
    if (!gs_alloc(4096, &a)) {
        CHECK(0, "could not allocate a guest stack arena: %s", gs_last_error());
        return;
    }

    /* The discriminating case. RAX is set to all ones by a 64-bit move, then EAX is
     * written with 5. x86-64 zero-extends, so RAX must come back as 5. A
     * translation that emitted the X form, or a W form that did not zero the upper
     * half, returns 0xFFFFFFFF00000005 - correct in its low 32 bits, wrong as a
     * 64-bit value, and invisible unless the upper half is deliberately dirtied
     * first. */
    {
        static const uint8_t g[] = {
            0x48,0xC7,0xC0,0xFF,0xFF,0xFF,0xFF,   /* mov rax,-1  */
            0xB8,0x05,0x00,0x00,0x00,             /* mov eax,5   */
            0xC3
        };
        if (run_guest("zero-extension", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 5u,
                  "mov rax,-1 then mov eax,5 returned 0x%llX, expected 0x5 - the upper "
                  "half was not zeroed by the 32-bit write",
                  (unsigned long long)r);
        else
            CHECK(0, "zero-extension case did not run");
    }
    {
        /* A 32-bit add that overflows 32 bits must wrap at 32 and zero-extend, not
         * carry into the upper half. */
        static const uint8_t g[] = {
            0xB8,0xFF,0xFF,0xFF,0x7F,             /* mov eax,0x7FFFFFFF */
            0x83,0xC0,0x01,                       /* add eax,1          */
            0xC3
        };
        if (run_guest("32-bit wrap", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 0x80000000ull,
                  "mov eax,0x7FFFFFFF; add eax,1 returned 0x%llX, expected 0x80000000",
                  (unsigned long long)r);
        else
            CHECK(0, "32-bit wrap case did not run");
    }
    {
        /* A 32-bit comparison driving a real branch, both ways. Equal takes the
         * jump over the assignment and returns 5; unequal falls through and
         * returns 99. One direction passing by luck would not pass both. */
        static const uint8_t eq[] = {
            0xB8,0x05,0x00,0x00,0x00,   /* mov eax,5   */
            0x83,0xF8,0x05,             /* cmp eax,5   */
            0x74,0x05,                  /* jz -> ret   */
            0xB8,0x63,0x00,0x00,0x00,   /* mov eax,99  */
            0xC3                        /* ret         */
        };
        static const uint8_t ne[] = {
            0xB8,0x05,0x00,0x00,0x00,   /* mov eax,5   */
            0x83,0xF8,0x06,             /* cmp eax,6   */
            0x74,0x05,                  /* jz -> ret   */
            0xB8,0x63,0x00,0x00,0x00,   /* mov eax,99  */
            0xC3                        /* ret         */
        };
        if (run_guest("32-bit cmp equal", eq, sizeof(eq), &a, 0u, &r, &sig))
            CHECK(r == 5u, "cmp eax,5 after mov eax,5 returned %llu, expected 5 "
                           "(the 32-bit branch was not taken)", (unsigned long long)r);
        else
            CHECK(0, "32-bit cmp equal case did not run");
        if (run_guest("32-bit cmp unequal", ne, sizeof(ne), &a, 0u, &r, &sig))
            CHECK(r == 99u, "cmp eax,6 after mov eax,5 returned %llu, expected 99 "
                            "(the 32-bit branch was wrongly taken)",
                  (unsigned long long)r);
        else
            CHECK(0, "32-bit cmp unequal case did not run");
    }

    gs_free(&a);
    printf("  EXECUTED ON aarch64: 32-bit forms - zero-extension into the upper half, "
           "32-bit wrap, and a 32-bit comparison driving a branch both ways\n");
}
#else
static void test_width32_executes(void)
{
    printf("executing 32-bit forms on real ARM64, where zero-extension is observable\n");
    printf("  SKIP: host is not aarch64 - encodings and refusals were checked, "
           "nothing generated was run\n");
}
#endif

/* Assembles one RIP-relative mov at body offset `off` reaching `target`, which is
 * expressed relative to the body's own start so the displacements here are
 * computed rather than hand-worked. Returns the instruction length, which differs
 * by width: REX.W makes it 7 bytes, the 32-bit form has no REX and is 6. Getting
 * that wrong shifts every following displacement by one. */
static size_t put_rip_rel(uint8_t *b, size_t off, int store, int w32,
                          uint64_t target)
{
    size_t  len = w32 ? 6u : 7u;
    int64_t d = (int64_t)target - (int64_t)(off + len);
    size_t  k = 0;
    if (!w32) b[off + k++] = 0x48u;                 /* REX.W */
    b[off + k++] = store ? 0x89u : 0x8Bu;           /* mov r/m,r or mov r,r/m */
    b[off + k++] = 0x05u;                           /* mod=00 reg=000 rm=101  */
    b[off + k++] = (uint8_t)(d & 0xFF);
    b[off + k++] = (uint8_t)((d >> 8) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 16) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 24) & 0xFF);
    return len;
}

/* RIP-relative GRP1 / C7 encodings. `target` is measured from the start of the
 * function, matching put_rip_rel above, so the caller passes g_rva - code_rva. */
static size_t put_rip_rel_grp1(uint8_t *b, size_t off, unsigned regfield, int w32,
                               uint64_t target, int64_t imm)
{
    size_t  len = w32 ? 7u : 8u;   /* opcode+modrm+disp32+imm8, plus REX.W */
    int64_t d = (int64_t)target - (int64_t)(off + len);
    size_t  k = 0;
    if (!w32) b[off + k++] = 0x48u;                 /* REX.W */
    b[off + k++] = 0x83u;                           /* GRP1 imm8 */
    b[off + k++] = (uint8_t)((regfield << 3) | 0x05u);   /* mod=00 rm=101 */
    b[off + k++] = (uint8_t)(d & 0xFF);
    b[off + k++] = (uint8_t)((d >> 8) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 16) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 24) & 0xFF);
    b[off + k++] = (uint8_t)(imm & 0xFF);
    return len;
}

static size_t put_rip_rel_c7(uint8_t *b, size_t off, int w32, uint64_t target,
                             uint32_t imm32)
{
    size_t  len = w32 ? 10u : 11u; /* opcode+modrm+disp32+imm32, plus REX.W */
    int64_t d = (int64_t)target - (int64_t)(off + len);
    size_t  k = 0;
    if (!w32) b[off + k++] = 0x48u;
    b[off + k++] = 0xC7u;
    b[off + k++] = 0x05u;                           /* mod=00 reg=000 rm=101 */
    b[off + k++] = (uint8_t)(d & 0xFF);
    b[off + k++] = (uint8_t)((d >> 8) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 16) & 0xFF);
    b[off + k++] = (uint8_t)((d >> 24) & 0xFF);
    b[off + k++] = (uint8_t)(imm32 & 0xFF);
    b[off + k++] = (uint8_t)((imm32 >> 8) & 0xFF);
    b[off + k++] = (uint8_t)((imm32 >> 16) & 0xFF);
    b[off + k++] = (uint8_t)((imm32 >> 24) & 0xFF);
    return len;
}

/* ---------------------------------------------------------------------------
 * RIP-relative image access: the translation side, which is architecture
 * independent and so runs everywhere. What is NOT checked here is that the words
 * do what they say - that needs real ARM64 and is in the execution test below.
 * ------------------------------------------------------------------------ */
/* The byte a histogram must be indexed by, per map. Indexing by fail_op[0]
 * instead is a silent reporting bug: it collapses every two-byte opcode into the
 * cell labelled "0F 0F", which is a real encoding and so looks like a finding. */
/* jcc rel32, the near form. Same branch as jcc rel8 with a wider displacement,
 * and the condition nibble is in the same place, so the two must not disagree.
 * A compiler emits this form as soon as the target is more than 127 bytes away,
 * which in a real function is most of them: measured on a shipped bundle, 0F 84
 * alone blocked 8 functions and 0F 88 one more. */
static void test_near_jcc_translation(void)
{
    tr_func   f;
    tr_status st;
    uint8_t   g[64];

    printf("translating near conditional jumps (0F 80-0F 8F)\n");

    /* cmp eax,ecx ; je rel32 forward ; mov rax,5 ; ret ; (target) mov rax,9 ; ret */
    memset(g, 0, sizeof g);
    g[0]=0x39; g[1]=0xC8;                                  /* cmp eax,ecx      */
    g[2]=0x0F; g[3]=0x84; g[4]=0x0A; g[5]=0x00; g[6]=0x00; g[7]=0x00;  /* je +10 */
    g[8]=0xB8; g[9]=0x05; g[10]=0x00; g[11]=0x00; g[12]=0x00;          /* mov eax,5 */
    g[13]=0xC3;
    g[14]=0xB8; g[15]=0x09; g[16]=0x00; g[17]=0x00; g[18]=0x00;        /* mov eax,9 */
    g[19]=0xC3;
    /* je at offset 2, length 6, so it targets 8 + 10 = 18... the target is 14 */
    g[4]=0x06;                                             /* je +6 -> offset 14 */
    st = tr_translate_function(g, 20, 0x1000, NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp eax,ecx / je rel32 returned %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK)
        CHECK(f.branches == 1, "a near jcc reported %u branches, expected 1",
              f.branches);

    /* A backward near jump: the loop shape a real counter uses. */
    memset(g, 0, sizeof g);
    g[0]=0x48; g[1]=0x83; g[2]=0xE8; g[3]=0x01;            /* sub rax,1        */
    g[4]=0x48; g[5]=0x85; g[6]=0xC0;                       /* test rax,rax     */
    g[7]=0x0F; g[8]=0x85;                                  /* jne rel32        */
    g[9]=0xF3; g[10]=0xFF; g[11]=0xFF; g[12]=0xFF;         /*   -13 -> offset 0 */
    g[13]=0xC3;
    st = tr_translate_function(g, 14, 0x1000, NULL, NULL, &f);
    CHECK(st == TR_OK, "a backward near jne returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK)
        CHECK(f.backwards == 1, "a backward near jump was not counted backwards "
                                "(%u)", f.backwards);

    /* js rel32, which reads the sign flag - the second largest of these in the
     * measurement, and a different condition from every one already tested.
     *
     * It has to follow a modelled TEST, not the `sub rax,1` a real loop would
     * use. That is the existing rule doing its job rather than a limitation of the
     * near form: this translator's SUB does not write flags, so a branch after it
     * would read whatever the last flag-setting instruction left behind. The first
     * draft of this test used `sub` and was refused for exactly that reason. */
    memset(g, 0, sizeof g);
    g[0]=0x48; g[1]=0x85; g[2]=0xC0;                       /* test rax,rax     */
    g[3]=0x0F; g[4]=0x88; g[5]=0x01; g[6]=0x00; g[7]=0x00; g[8]=0x00;  /* js +1  */
    g[9]=0xC3;
    g[10]=0xC3;
    st = tr_translate_function(g, 11, 0x1000, NULL, NULL, &f);
    CHECK(st == TR_OK, "js rel32 returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");

    /* JP rel32 must still be refused: AArch64 has no parity flag, and the near
     * form is no closer to having one than the short form is. */
    memset(g, 0, sizeof g);
    g[0]=0x0F; g[1]=0x8A; g[2]=0x00; g[3]=0x00; g[4]=0x00; g[5]=0x00;
    g[6]=0xC3;
    st = tr_translate_function(g, 7, 0x1000, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_PARITY,
          "jp rel32 was reported as %s, expected parity-flag",
          tr_reason_name(f.reason));
}

static void test_fail_opcode_is_map_aware(void)
{
    tr_func f;

    printf("choosing the opcode byte that identifies a refusal, per map\n");
    memset(&f, 0, sizeof f);

    f.fail_from_plan = 0; f.fail_map = 0; f.fail_op_len = 1;
    f.fail_op[0] = 0x8B;
    CHECK(tr_fail_opcode(&f) == 0x8B, "a one-byte opcode reported %#02x, expected 0x8B",
          tr_fail_opcode(&f));

    /* movaps xmm0,xmm1 is 0F 28 C8: the discriminator is the SECOND byte. */
    f.fail_map = 1; f.fail_op_len = 2; f.fail_op[0] = 0x0F; f.fail_op[1] = 0x28;
    CHECK(tr_fail_opcode(&f) == 0x28,
          "a two-byte opcode 0F 28 reported %#02x, expected 0x28 - indexing by "
          "fail_op[0] would say 0x0F and hide which SSE instruction it was",
          tr_fail_opcode(&f));

    f.fail_map = 2; f.fail_op_len = 3;
    f.fail_op[0] = 0x0F; f.fail_op[1] = 0x38; f.fail_op[2] = 0xF6;
    CHECK(tr_fail_opcode(&f) == 0xF6, "a 0F 38 opcode reported %#02x, expected 0xF6",
          tr_fail_opcode(&f));

    f.fail_map = 3; f.fail_op_len = 3;
    f.fail_op[0] = 0x0F; f.fail_op[1] = 0x3A; f.fail_op[2] = 0x14;
    CHECK(tr_fail_opcode(&f) == 0x14, "a 0F 3A opcode reported %#02x, expected 0x14",
          tr_fail_opcode(&f));

    /* A record blame() cleared holds no opcode and must not be counted at all. */
    f.fail_from_plan = 1; f.fail_map = 1; f.fail_op_len = 0;
    memset(f.fail_op, 0, sizeof f.fail_op);
    CHECK(tr_fail_opcode(&f) == 0, "a blamed refusal reported %#02x, expected 0 "
                                   "(no opcode to attribute)", tr_fail_opcode(&f));

    f.fail_from_plan = 0; f.fail_op_len = 0; f.fail_op[0] = 0x8B;
    CHECK(tr_fail_opcode(&f) == 0, "a zero-length record reported %#02x, expected 0",
          tr_fail_opcode(&f));
    CHECK(tr_fail_opcode(NULL) == 0, "a NULL record did not report 0");
}

/* ---------------------------------------------------------------------------
 * lea, and the 64-bit immediate that used to be refused.
 *
 * Both are exact rather than approximated, which is why they were worth doing
 * before anything that needs a general guest memory model: lea reads no memory at
 * all, it only forms an address, and MOVZ+MOVK materialises any 64-bit constant.
 * ------------------------------------------------------------------------ */
static void test_lea_and_imm64_translation(void)
{
    tr_func   f;
    tr_status st;

    printf("translating lea and the 64-bit immediate\n");

    /* mov rax, imm64. The refusal this replaces said a 64-bit immediate was
     * outside the subset; the decoder carries all eight bytes, so the refusal was
     * turning away an exact translation. */
    {   static const uint8_t g[] = { 0x48,0xB8,0x05,0,0,0,0,0,0,0, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov rax,imm64 returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK)
            CHECK(f.n == 2 && f.words[0] == a64_movz_x(0u, 5u),
                  "mov rax,5(imm64) -> %zu words starting 0x%08X, expected one "
                  "MOVZ X0,#5 0x%08X", f.n, f.n ? f.words[0] : 0u, a64_movz_x(0u,5u));
    }
    /* The discriminating value: all eight bytes non-zero, so a translation that
     * materialised only the low 32 bits would differ in three of the four words. */
    {   static const uint8_t g[] = { 0x48,0xB8,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov rax,0x0807060504030201 returned %s", tr_status_name(st));
        if (st == TR_OK) {
            CHECK(f.n == 5, "all eight immediate bytes took %zu words, expected 5", f.n);
            if (f.n >= 4) {
                CHECK(f.words[0] == a64_movz_x(0u, 0x0201u), "word 0 is 0x%08X, expected MOVZ X0,#0x0201 0x%08X", f.words[0], a64_movz_x(0u,0x0201u));
                CHECK(f.words[1] == a64_movk_x(0u, 0x0403u, 16), "word 1 is 0x%08X, expected MOVK X0,#0x0403,16 0x%08X", f.words[1], a64_movk_x(0u,0x0403u,16));
                CHECK(f.words[2] == a64_movk_x(0u, 0x0605u, 32), "word 2 is 0x%08X, expected MOVK X0,#0x0605,32 0x%08X", f.words[2], a64_movk_x(0u,0x0605u,32));
                CHECK(f.words[3] == a64_movk_x(0u, 0x0807u, 48), "word 3 is 0x%08X, expected MOVK X0,#0x0807,48 0x%08X - the top half is where truncation would show", f.words[3], a64_movk_x(0u,0x0807u,48));
            }
        }
    }
    /* REX.B reaches the extended registers. */
    {   static const uint8_t g[] = { 0x49,0xBA,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov r10,imm64 returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 1)
            CHECK(f.words[0] == a64_movz_x(8u, 0x0201u),
                  "mov r10,imm64 -> 0x%08X, expected MOVZ X8 (guest R10) 0x%08X",
                  f.words[0], a64_movz_x(8u, 0x0201u));
    }

    /* lea rax,[rip+disp] forms the guest VA, which the encoding fixes, so it is a
     * constant. Baking a guest VA in is not the mistake that baking a host address
     * would be: the guest image is never relocated here, so its VAs are the ones in
     * its PE header, and the cache keys on a hash of the guest bytes. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x05,0x10,0x00,0x00,0x00, 0xC3 };
        uint64_t want = IMAGE_BASE + 7u + 0x10u;
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rax,[rip+0x10] returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK) {
            CHECK(f.needs_gstack == 0 && f.needs_imgbase == 0,
                  "lea touched no memory but asked for an arena or an image base");
            CHECK(f.n == 4, "lea rax,[rip+0x10] took %zu words, expected 4", f.n);
            if (f.n >= 1)
                CHECK(f.words[0] == a64_movz_x(0u, (uint16_t)(want & 0xFFFFu)),
                      "lea rax,[rip] starts 0x%08X, expected MOVZ X0,#0x%04llX 0x%08X",
                      f.words[0], (unsigned long long)(want & 0xFFFFu),
                      a64_movz_x(0u, (uint16_t)(want & 0xFFFFu)));
        }
    }
    /* A 32-bit lea truncates the address and zero-extends, which the W form of MOVZ
     * does by itself. */
    {   static const uint8_t g[] = { 0x8D,0x05,0x10,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea eax,[rip+0x10] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 1)
            CHECK((f.words[0] >> 31) == 0u,
                  "lea eax,[rip] emitted 0x%08X, which is the 64-bit form - the "
                  "upper half would not be zeroed", f.words[0]);
    }
    /* lea from the frame and stack pointers is an add or subtract against X15/X14,
     * and it needs the guest stack arena because the base has to be live. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x45,0xF0, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rax,[rbp-0x10] returned %s", tr_status_name(st));
        if (st == TR_OK) {
            CHECK(f.needs_gstack == 1, "lea from rbp did not ask for the guest stack arena");
            CHECK(f.words[1] == a64_sub_x_imm(0u, 15u, 16u),
                  "lea rax,[rbp-0x10] -> 0x%08X, expected SUB X0,X15,#16 0x%08X",
                  f.n > 1 ? f.words[1] : 0u, a64_sub_x_imm(0u,15u,16u));
        }
    }
    {   static const uint8_t g[] = { 0x48,0x8D,0x4C,0x24,0x08, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rcx,[rsp+8] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n > 1)
            CHECK(f.words[1] == a64_add_x_imm(1u, 14u, 8u),
                  "lea rcx,[rsp+8] -> 0x%08X, expected ADD X1,X14,#8 0x%08X",
                  f.words[1], a64_add_x_imm(1u,14u,8u));
    }
    /* Beyond the 12-bit immediate field: the magnitude goes into X16 and the
     * register form does the arithmetic, which is exact rather than refused. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x85,0x00,0xF0,0xFF,0xFF, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rax,[rbp-0x1000] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n > 2) {
            CHECK(f.words[1] == a64_movz_x(16u, 0x1000u),
                  "lea rax,[rbp-0x1000] materialises 0x%08X, expected MOVZ X16,#0x1000 0x%08X",
                  f.words[1], a64_movz_x(16u,0x1000u));
            CHECK(f.words[2] == a64_sub_reg(0u, 15u, 16u),
                  "lea rax,[rbp-0x1000] subtracts with 0x%08X, expected SUB X0,X15,X16 0x%08X",
                  f.words[2], a64_sub_reg(0u,15u,16u));
        }
    }
    /* Refusals, each with its own reason. An indexed absolute form is NOT the same
     * gap as a plain absolute one: the first needs a general guest register too, so
     * implementing absolute addressing alone would unblock nothing. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x04,0x25,0x00,0x10,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_ABS_ADDR,
              "lea rax,[abs] was reported as %s, expected absolute-addressing",
              tr_reason_name(f.reason));
    }
    {   static const uint8_t g[] = { 0x48,0x8D,0x04,0x45,0x00,0x00,0x00,0x00, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_GUEST_MEM,
              "lea rax,[rax*2+disp] was reported as %s, expected "
              "memory-not-on-guest-stack - a scaled index needs a general register, "
              "not just an absolute address", tr_reason_name(f.reason));
    }
    /* A base in a general guest register. This used to be the refusal above, and the
     * refusal was over-broad: lea dereferences nothing, so unlike a load there is no
     * pointer to bound and no reason to care which register holds the base. It is one
     * ADD. What still has to be checked is WHICH register, because picking the wrong
     * host register yields a valid encoding and a plausible address. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x01, 0xC3 };   /* lea rax,[rcx] */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rax,[rcx] returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK) {
            CHECK(f.words[0] == a64_add_x_imm(0u, 1u, 0u),
                  "lea rax,[rcx] -> 0x%08X, expected ADD X0,X1,#0 (guest RCX is X1) "
                  "0x%08X", f.n ? f.words[0] : 0u, a64_add_x_imm(0u,1u,0u));
            CHECK(f.needs_gstack == 0 && f.needs_imgbase == 0,
                  "lea from a general register asked for an arena or an image base "
                  "it does not use");
        }
    }
    {   static const uint8_t g[] = { 0x48,0x8D,0x53,0x20, 0xC3 };  /* lea rdx,[rbx+0x20] */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea rdx,[rbx+0x20] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 1)
            CHECK(f.words[0] == a64_add_x_imm(2u, 3u, 0x20u),
                  "lea rdx,[rbx+0x20] -> 0x%08X, expected ADD X2,X3,#0x20 0x%08X",
                  f.words[0], a64_add_x_imm(2u,3u,0x20u));
    }
    /* REX.R on the destination and REX.B on the base, at once: r13 <- r11 + 8. Both
     * halves have to survive, and they take different routes: REX.R is folded by the
     * call that maps the destination, while REX.B is already inside the index that
     * classify_mem_base returns. A base register selected from that index without
     * undoing the fold comes out eight places earlier - RBX instead of R11 - and the
     * encoding it produces is still perfectly valid. */
    {   static const uint8_t g[] = { 0x4D,0x8D,0x6B,0x08, 0xC3 };  /* lea r13,[r11+8] */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea r13,[r11+8] returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK && f.n >= 1) {
            CHECK(f.words[0] == a64_add_x_imm(11u, 9u, 8u),
                  "lea r13,[r11+8] -> 0x%08X, expected ADD X11,X9,#8 0x%08X - guest "
                  "R13 is X11 and guest R11 is X9, and R3 in the base slot would mean "
                  "REX.B was dropped", f.words[0], a64_add_x_imm(11u,9u,8u));
            CHECK(f.needs_gstack == 0,
                  "lea r13,[r11+8] asked for the guest stack arena: a base that came "
                  "out as X15 would do that, and X15 is RBP");
        }
    }
    /* A displacement past the 12-bit field takes the magnitude through X16, exactly
     * as the frame-pointer form does. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x83,0x00,0xF0,0xFF,0xFF, 0xC3 };
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);   /* lea rax,[rbx-0x1000] */
        CHECK(st == TR_OK, "lea rax,[rbx-0x1000] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n > 1) {
            CHECK(f.words[0] == a64_movz_x(16u, 0x1000u),
                  "lea rax,[rbx-0x1000] materialises 0x%08X, expected MOVZ X16,#0x1000",
                  f.words[0]);
            CHECK(f.words[1] == a64_sub_reg(0u, 3u, 16u),
                  "lea rax,[rbx-0x1000] subtracts with 0x%08X, expected SUB X0,X3,X16 "
                  "0x%08X", f.words[1], a64_sub_reg(0u,3u,16u));
        }
    }
    /* mov rax,[r11] - the register-base LOAD, which reads its pointer out of the same
     * combined index. It had no REX.B coverage at all, and the execution test for it
     * uses `mov rax,[rax]`, where the fold cannot matter. Without this the wrong
     * register is invisible: the bounds check still runs, on a pointer from RBX. */
    {   static const uint8_t g[] = { 0x49,0x8B,0x03, 0xC3 };   /* mov rax,[r11] */
        st = tr_translate_function_img(g, sizeof(g), IMAGE_BASE, 0, IMAGE_BASE,
                                       0x2000ULL, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov rax,[r11] returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK && f.n >= 2)
            CHECK(f.words[1] == a64_mov_reg(16u, 9u),
                  "mov rax,[r11] moves the pointer with 0x%08X, expected MOV X16,X9 "
                  "(guest R11) 0x%08X - X16,X3 would mean REX.B was dropped and the "
                  "load reads RBX", f.words[1], a64_mov_reg(16u,9u));
    }

    /* The 32-bit form must use the W encoder: a 32-bit lea truncates its result and
     * zero-extends, and only the W form does that. */
    {   static const uint8_t g[] = { 0x8D,0x43,0x08, 0xC3 };   /* lea eax,[ebx+8] */
        st = tr_translate_function(g, sizeof(g), IMAGE_BASE, NULL, NULL, &f);
        CHECK(st == TR_OK, "lea eax,[ebx+8] returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 1) {
            CHECK((f.words[0] >> 31) == 0u,
                  "lea eax,[ebx+8] emitted 0x%08X, the 64-bit form: the upper half "
                  "would not be zeroed", f.words[0]);
            CHECK(f.words[0] == a64_add_w_imm(0u, 3u, 8u),
                  "lea eax,[ebx+8] -> 0x%08X, expected ADD W0,W3,#8 0x%08X",
                  f.words[0], a64_add_w_imm(0u,3u,8u));
        }
    }
}

static void test_image_relative_translation(void)
{
    static const uint64_t img_va   = 0x140000000ULL;
    static const uint64_t img_sz   = 0x2000ULL;
    static const uint64_t code_rva = 0x100ULL;
    static const uint64_t d64_rva  = 0x1008ULL;
    static const uint64_t d32_rva  = 0x1000ULL;
    uint8_t   g[32], body[24];
    size_t    k, gn;
    tr_func   f;
    tr_status st;

    printf("translating RIP-relative access to the module's own image\n");

    /* The emitted form, word for word. The RVA goes into X16 as a 64-bit
     * constant and X19 + X16 does the addressing, so no absolute host address
     * appears anywhere - which is what lets this translation be cached and reused
     * by a process that maps the same image somewhere else. */
    memset(body, 0, sizeof body);
    k = put_rip_rel(body, 0, 0, 0, d64_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov rax,[rip] returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(f.needs_imgbase == 1,
              "a RIP-relative load did not request the image-base frame record");
        CHECK(f.needs_gstack == 0,
              "a RIP-relative load asked for the guest stack arena too");
        CHECK(f.n == 5, "mov rax,[rip] emitted %zu words, expected 5 "
                        "(STP, MOVZ, LDR, LDP, RET)", f.n);
        if (f.n >= 5) {
            CHECK(f.words[0] == a64_stp_imgbase_push(),
                  "word 0 is 0x%08X, expected STP X19,X20 0x%08X",
                  f.words[0], a64_stp_imgbase_push());
            /* The immediate is the RVA from the image base, 0x1008, and NOT the
             * 0xF08 displacement from the code buffer's own start. Those differ by
             * code_rva, so this one assertion is what pins the RVA to the image
             * base: derive it from the wrong origin and every global this function
             * touches is off by a constant, silently, while the code still runs. */
            CHECK(f.words[1] == a64_movz_x(16u, (uint16_t)d64_rva),
                  "word 1 is 0x%08X, expected MOVZ X16,#%#llx (the RVA from the "
                  "image base) 0x%08X", f.words[1], (unsigned long long)d64_rva,
                  a64_movz_x(16u, (uint16_t)d64_rva));
            CHECK(f.words[2] == a64_ldr_reg(0u, 19u, 16u),
                  "word 2 is 0x%08X, expected LDR X0,[X19,X16] 0x%08X",
                  f.words[2], a64_ldr_reg(0u, 19u, 16u));
            CHECK(f.words[3] == a64_ldp_imgbase_pop(),
                  "word 3 is 0x%08X, expected LDP X19,X20 0x%08X",
                  f.words[3], a64_ldp_imgbase_pop());
        }
    }

    /* 32-bit and store forms must pick the W encoders, not the X ones. */
    memset(body, 0, sizeof body);
    k = put_rip_rel(body, 0, 0, 1, d32_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k);
    st = tr_translate_function_img(g, k, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov eax,[rip] returned %s", tr_status_name(st));
    if (st == TR_OK && f.n >= 3)
        CHECK(f.words[2] == a64_ldr_reg_w(0u, 19u, 16u),
              "mov eax,[rip] emitted 0x%08X, expected LDR W0,[X19,X16] 0x%08X",
              f.words[2], a64_ldr_reg_w(0u, 19u, 16u));

    memset(body, 0, sizeof body);
    k = put_rip_rel(body, 0, 1, 0, d64_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k);
    st = tr_translate_function_img(g, k, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov [rip],rax returned %s", tr_status_name(st));
    if (st == TR_OK && f.n >= 3)
        CHECK(f.words[2] == a64_str_reg(0u, 19u, 16u),
              "mov [rip],rax emitted 0x%08X, expected STR X0,[X19,X16] 0x%08X",
              f.words[2], a64_str_reg(0u, 19u, 16u));

    /* An RVA too large for one MOVZ takes a MOVK as well. */
    memset(body, 0, sizeof body);
    k = put_rip_rel(body, 0, 0, 0, 0x123400ULL - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k);
    st = tr_translate_function_img(g, k, img_va + code_rva, 0, img_va, 0x200000ULL,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "a large-RVA load returned %s", tr_status_name(st));
    if (st == TR_OK)
        CHECK(f.n == 6, "a two-part RVA emitted %zu words, expected 6", f.n);

    /* No image base: refused with its own reason, not folded into the general
     * "memory not on the guest stack" bucket. A caller can fix this one by
     * supplying a base, and could not fix the others, so telling them apart is
     * what makes the histogram actionable. */
    memset(body, 0, sizeof body);
    k = put_rip_rel(body, 0, 0, 0, d64_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function(g, gn, img_va + code_rva, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "without an image base the load was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, 0,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "an image base with no size was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));

    /* Out of the image. A RIP-relative displacement can reach anywhere, and one
     * landing past the mapping reads host memory and returns a plausible value,
     * so it is bounded at translation time rather than at run time. */
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, 0x10ULL,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a target outside the image was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));
    st = tr_translate_function_img(g, gn, img_va - 0x1000ULL, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a target below the image base was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));

    /* A dereference through a general register now translates, because this entry
     * point supplies both the base and the extent.
     *
     * The words worth pinning are the ones that do not depend on the constants: the
     * compare, the two branch displacements, the host-base add, the access and the
     * trap. Both displacements are literals in the emitter and are only correct for
     * that exact sequence, so a refactor that inserts or reorders a word breaks them
     * silently - both words stay valid encodings and the function still returns.
     *
     * The trap is located by scanning rather than by an offset from the end, because
     * the guest `ret` and the epilogue are emitted after it. */
    {   static const uint8_t rcx[] = { 0x48, 0x8B, 0x01, 0xC3 };
        st = tr_translate_function_img(rcx, sizeof rcx, img_va + code_rva, 0,
                                       img_va, img_sz, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov rax,[rcx] returned %s (%s)", tr_status_name(st),
              f.detail ? f.detail : "?");
        if (st == TR_OK) {
            size_t brk_found = 0, brk_at = 0;
            CHECK(f.needs_imgbase == 1,
                  "a register-base access reads X19 but did not ask for the record, "
                  "so the prologue would never load it");
            /* Word 0 is not the access: needs_imgbase earned an X19/X20 record, so
             * the prologue comes first. Asserting that ties the flag to code that is
             * actually emitted, which the flag on its own does not prove. */
            CHECK(f.words[0] == a64_stp_imgbase_push(),
                  "word 0 is 0x%08X, expected the image-base record STP X19,X20 "
                  "0x%08X", f.words[0], a64_stp_imgbase_push());
            /* The guest VA is formed with a MOV because the displacement is zero. */
            {   size_t mov_seen = 0;
                for (size_t i = 0; i < f.n; i++)
                    if (f.words[i] == a64_mov_reg(16u, 1u)) mov_seen = 1;
                CHECK(mov_seen == 1,
                      "no MOV X16,X1 (0x%08X) anywhere: a zero displacement should "
                      "copy the base register, not add an immediate to it",
                      a64_mov_reg(16u, 1u));
            }
            for (size_t i = 0; i < f.n; i++)
                if (f.words[i] == a64_brk(A64_BRK_GUEST_OOB)) { brk_at = i; brk_found = 1; }
            CHECK(brk_found == 1, "no bounds-check trap anywhere in the %zu emitted words",
                  f.n);
            if (brk_found == 1 && brk_at >= 5) {
                CHECK(f.words[brk_at-5] == a64_subs_reg(A64_XZR, 17u, 16u),
                      "the compare is 0x%08X, expected CMP X17,X16 0x%08X",
                      f.words[brk_at-5], a64_subs_reg(A64_XZR, 17u, 16u));
                CHECK(f.words[brk_at-4] == a64_b_cond(A64_HS, 4),
                      "the bounds branch is 0x%08X, expected B.HS +4 0x%08X: from "
                      "here +4 is the BRK, past the ADD, the access and the skip",
                      f.words[brk_at-4], a64_b_cond(A64_HS, 4));
                CHECK(f.words[brk_at-3] == a64_add_reg(17u, 19u, 17u),
                      "the host address is 0x%08X, expected ADD X17,X19,X17 0x%08X",
                      f.words[brk_at-3], a64_add_reg(17u, 19u, 17u));
                CHECK(f.words[brk_at-2] == a64_ldur(0u, 17u, 0),
                      "the access is 0x%08X, expected LDUR X0,[X17] 0x%08X",
                      f.words[brk_at-2], a64_ldur(0u, 17u, 0));
                CHECK(f.words[brk_at-1] == a64_b(2),
                      "the skip is 0x%08X, expected B +2 0x%08X, which must land on "
                      "the instruction after the BRK", f.words[brk_at-1], a64_b(2));
            }
        }
    }
    /* A scaled index is still refused, and on its own wording: what it lacks is a
     * shift and a second guest register live across the access, not a place for the
     * pointer to point. Sharing the base-register wording would send the work queue
     * after a problem that is already solved. */
    {   static const uint8_t ix[] = { 0x48, 0x8B, 0x04, 0x04, 0xC3 };
        st = tr_translate_function_img(ix, sizeof ix, img_va + code_rva, 0,
                                       img_va, img_sz, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_GUEST_MEM,
              "mov rax,[rsp+rax] was reported as %s, expected "
              "memory-not-on-guest-stack", tr_reason_name(f.reason));
    }
    {   static const uint8_t ab[] = { 0x48,0x8B,0x04,0x25,0x10,0x00,0x00,0x00,0xC3 };
        st = tr_translate_function_img(ab, sizeof ab, img_va + code_rva, 0,
                                       img_va, img_sz, NULL, NULL, &f);
        CHECK(st == TR_UNSUPPORTED && f.reason == TRR_ABS_ADDR,
              "mov rax,[abs] was reported as %s, expected absolute-addressing",
              tr_reason_name(f.reason));
    }

    /* A function with no image access must not get the X19 record. plan_uses_imgbase
     * is deliberately not shaped like plan_uses_gstack: that one falls through to a
     * register-field test, and the same fall-through here would make a plain
     * `push rax` demand the record, because its rd is the guest stack pointer. */
    {   static const uint8_t pu[] = { 0x50, 0x58, 0xC3 };
        st = tr_translate_function(pu, sizeof pu, img_va + code_rva, NULL, NULL, &f);
        CHECK(st == TR_OK, "push rax/pop rax returned %s", tr_status_name(st));
        if (st == TR_OK)
            CHECK(f.needs_imgbase == 0,
                  "push/pop asked for the image-base record without using X19");
    }

    /* Stack locals now come in both widths, and the load/store sense has to be
     * right: 0x89 is a store, 0x8B is a load. Swapping them is silent - the words
     * are both valid and the function still returns. */
    {   static const uint8_t loc[] = { 0x48,0x89,0x45,0xF8, 0x48,0x8B,0x45,0xF8, 0xC3 };
        st = tr_translate_function(loc, sizeof loc, img_va + code_rva, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov [rbp-8],rax returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 3) {
            CHECK(f.words[1] == a64_stur(0u, 15u, -8),
                  "mov [rbp-8],rax emitted 0x%08X, expected STUR X0,[X15,#-8] "
                  "0x%08X - a store, not a load", f.words[1], a64_stur(0u,15u,-8));
            CHECK(f.words[2] == a64_ldur(0u, 15u, -8),
                  "mov rax,[rbp-8] emitted 0x%08X, expected LDUR X0,[X15,#-8] "
                  "0x%08X", f.words[2], a64_ldur(0u,15u,-8));
        }
    }
    {   static const uint8_t l32[] = { 0x89,0x45,0xF8, 0x8B,0x45,0xF8, 0xC3 };
        st = tr_translate_function(l32, sizeof l32, img_va + code_rva, NULL, NULL, &f);
        CHECK(st == TR_OK, "mov [rbp-8],eax returned %s", tr_status_name(st));
        if (st == TR_OK && f.n >= 3)
            CHECK(f.words[1] == a64_stur_w(0u, 15u, -8),
                  "mov [rbp-8],eax emitted 0x%08X, expected STUR W0,[X15,#-8] "
                  "0x%08X", f.words[1], a64_stur_w(0u,15u,-8));
    }
}

#if defined(__aarch64__)
static void test_lea_and_imm64_executes(void)
{
    gs_arena a;
    uint64_t r = 0;
    int      sig = 0;

    printf("executing lea and the 64-bit immediate on real ARM64\n");
    if (!gs_alloc(4096, &a)) {
        CHECK(0, "could not allocate a guest stack arena: %s", gs_last_error());
        return;
    }

    /* All eight immediate bytes, and the top half is where truncation would show:
     * a translation that materialised only the low 32 bits returns 0x04030201 and
     * still looks like a plausible constant. */
    {   static const uint8_t g[] = { 0x48,0xB8,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08, 0xC3 };
        if (run_guest("mov rax,imm64", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 0x0807060504030201ULL,
                  "mov rax,0x0807060504030201 returned %#llx - the upper half did "
                  "not survive", (unsigned long long)r);
        else
            CHECK(0, "mov rax,imm64 did not run");
    }

    /* lea from the frame pointer, inside a real prologue and epilogue. push rbp
     * puts the guest stack at top-8, mov rbp,rsp copies that into rbp, so
     * lea rax,[rbp-8] has to be top-16 - and pop rbp must leave the stack balanced
     * at top again, which the arena's own accounting checks. */
    {   static const uint8_t g[] = { 0x55, 0x48,0x89,0xE5, 0x48,0x8D,0x45,0xF8,
                                     0x5D, 0xC3 };
        if (run_guest("lea rax,[rbp-8]", g, sizeof(g), &a, 0u, &r, &sig)) {
            CHECK(r == (uint64_t)a.top - 16u,
                  "lea rax,[rbp-8] returned %#llx, expected the arena top less 16 "
                  "(%#llx)", (unsigned long long)r,
                  (unsigned long long)((uint64_t)a.top - 16u));
            /* No claim about the stack being balanced here: gs_used needs the
             * guest RSP and run_guest does not return one. Push/pop balance is
             * asserted where a guest RSP is available, in the guest stack test. */
        } else {
            CHECK(0, "lea rax,[rbp-8] did not run");
        }
    }

    /* lea from rip has to produce the GUEST address the encoding names, not a host
     * one: the value is what guest code will later pass around as a pointer. */
    {   static const uint8_t g[] = { 0x48,0x8D,0x05,0x10,0x00,0x00,0x00, 0xC3 };
        uint64_t want = IMAGE_BASE + 7u + 0x10u;
        if (run_guest("lea rax,[rip+0x10]", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == want, "lea rax,[rip+0x10] returned %#llx, expected the guest "
                             "VA %#llx", (unsigned long long)r, (unsigned long long)want);
        else
            CHECK(0, "lea rax,[rip+0x10] did not run");
    }

    /* A displacement too large for the 12-bit immediate field takes the register
     * form, and has to land on the same address the immediate form would. */
    {   static const uint8_t g[] = { 0x55, 0x48,0x89,0xE5,
                                     0x48,0x8D,0x85,0x00,0xF0,0xFF,0xFF,
                                     0x5D, 0xC3 };
        if (run_guest("lea rax,[rbp-0x1000]", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == (uint64_t)a.top - 8u - 0x1000u,
                  "lea rax,[rbp-0x1000] returned %#llx, expected %#llx",
                  (unsigned long long)r,
                  (unsigned long long)((uint64_t)a.top - 8u - 0x1000u));
        else
            CHECK(0, "lea rax,[rbp-0x1000] did not run");
    }

    /* lea from a base in a GENERAL guest register, executed. The body loads the base
     * first because run_guest sets only the argument register: nothing else in the
     * guest state is defined. A wrong base register here returns a wrong address
     * rather than trapping, so this is one of the cases where running it is the only
     * check that means anything. */
    {   static const uint8_t g[] = { 0x48,0xB9,0x78,0x56,0x34,0x12,0x00,0x00,0x00,0x00,
                                     0x48,0x8D,0x41,0x08, 0xC3 };
        if (run_guest("lea rax,[rcx+8]", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 0x12345680ULL,
                  "lea rax,[rcx+8] returned %#llx, expected 0x12345680",
                  (unsigned long long)r);
        else
            CHECK(0, "lea rax,[rcx+8] did not run");
    }
    /* The same with REX.B on the base and REX.R on the destination: r13 <- r11 + 8,
     * then r13 copied out. This is the encoding that caught a real defect - the base
     * index arriving from classify_mem_base already has REX.B folded in, and mapping
     * it as a plain field silently selects the register eight places earlier, which
     * emits a valid ADD against the wrong guest register. */
    {   static const uint8_t g[] = { 0x49,0xBB,0x78,0x56,0x34,0x12,0x00,0x00,0x00,0x00,
                                     0x4D,0x8D,0x6B,0x08,
                                     0x4C,0x89,0xE8, 0xC3 };
        if (run_guest("lea r13,[r11+8]; mov rax,r13", g, sizeof(g), &a, 0u, &r, &sig))
            CHECK(r == 0x12345680ULL,
                  "lea r13,[r11+8] returned %#llx, expected 0x12345680 - a base read "
                  "from RBX instead of R11 gives 8", (unsigned long long)r);
        else
            CHECK(0, "lea r13,[r11+8] did not run");
    }

    /* lea from a general register base, executed. The trampoline puts its argument in
     * X0, which is guest RAX, so a `mov rcx,rax` first gives the lea a base whose value
     * the test controls - and a translation that read the base from the wrong host
     * register returns whatever that register happened to hold, which is not this. */
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax    */
                                     0x48,0x8D,0x49,0x08,          /* lea rax,[rcx+8] */
                                     0xC3 };
        if (run_guest("lea rax,[rcx+8]", g, sizeof(g), &a, 0x12345678u, &r, &sig))
            CHECK(r == 0x12345680ULL,
                  "lea rax,[rcx+8] with rcx=0x12345678 returned %#llx, expected "
                  "0x12345680", (unsigned long long)r);
        else
            CHECK(0, "lea from a general base did not run");
    }
    /* The same with REX.R and REX.B both set, which is the case where the two register
     * conventions in this file meet: the decoder hands the translator a ModRM field and
     * an extension bit, and classify_mem_base folds them into one index. Passing that
     * index to a function that folds its own flag selects the register eight places
     * earlier, every emitted word stays legal, and `lea r13,[r11+8]` adds 8 to RBX. */
    {   static const uint8_t g[] = { 0x49,0x89,0xC3,              /* mov r11,rax    */
                                     0x4D,0x8D,0x6B,0x08,          /* lea r13,[r11+8] */
                                     0x4C,0x89,0xE8,              /* mov rax,r13    */
                                     0xC3 };
        if (run_guest("lea r13,[r11+8]", g, sizeof(g), &a, 0x12345678u, &r, &sig))
            CHECK(r == 0x12345680ULL,
                  "lea r13,[r11+8] returned %#llx, expected 0x12345680 - a dropped "
                  "REX.B here reads RBX instead of R11", (unsigned long long)r);
        else
            CHECK(0, "lea from a REX.B base did not run");
    }

    /* A byte read of a register whose upper bits are set: movzx has to clear them and
     * movsx has to fill them, which is the whole difference between UBFM and SBFM. */
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax     */
                                     0x0F,0xB6,0xC1,              /* movzx eax,cl    */
                                     0xC3 };
        if (run_guest("movzx eax,cl", g, sizeof(g), &a, 0xDEADBEEFCAFEBABEULL, &r, &sig))
            CHECK(r == 0xBEULL,
                  "movzx eax,cl of 0x..BE returned %#llx, expected 0xBE with the upper "
                  "half zeroed", (unsigned long long)r);
        else
            CHECK(0, "movzx from a register did not run");
    }
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax     */
                                     0x48,0x0F,0xBE,0xC1,          /* movsx rax,cl    */
                                     0xC3 };
        if (run_guest("movsx rax,cl", g, sizeof(g), &a, 0x0000000000000080ULL, &r, &sig))
            CHECK(r == 0xFFFFFFFFFFFFFF80ULL,
                  "movsx rax,cl of 0x80 returned %#llx, expected the sign extended "
                  "0xFFFFFFFFFFFFFF80", (unsigned long long)r);
        else
            CHECK(0, "movsx from a register did not run");
    }
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax     */
                                     0x48,0x63,0xC1,               /* movsxd rax,ecx  */
                                     0xC3 };
        if (run_guest("movsxd rax,ecx", g, sizeof(g), &a, 0x0000000080000000ULL, &r, &sig))
            CHECK(r == 0xFFFFFFFF80000000ULL,
                  "movsxd rax,ecx of 0x80000000 returned %#llx, expected "
                  "0xFFFFFFFF80000000", (unsigned long long)r);
        else
            CHECK(0, "movsxd from a register did not run");
    }
    /* A byte on the guest stack, read two ways. The 64-bit store writes 0xFF..FE, so a
     * load that took more than one byte could not return 0xFE, and one that took the
     * wrong byte of it could not either. */
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax      */
                                     0x48,0x89,0x4D,0xF8,          /* mov [rbp-8],rcx  */
                                     0x0F,0xB6,0x45,0xF8,          /* movzx eax,[rbp-8]*/
                                     0xC3 };
        if (run_guest("movzx eax,[rbp-8]", g, sizeof(g), &a, 0xDEADBEEFCAFEBABEULL,
                      &r, &sig))
            CHECK(r == 0xBEULL,
                  "movzx eax,byte ptr [rbp-8] returned %#llx, expected 0xBE",
                  (unsigned long long)r);
        else
            CHECK(0, "movzx from the guest stack did not run");
    }
    {   static const uint8_t g[] = { 0x48,0x89,0xC1,              /* mov rcx,rax      */
                                     0x48,0x89,0x4D,0xF8,          /* mov [rbp-8],rcx  */
                                     0x48,0x0F,0xBE,0x45,0xF8,      /* movsx rax,[rbp-8]*/
                                     0xC3 };
        if (run_guest("movsx rax,[rbp-8]", g, sizeof(g), &a, 0x00000000000000FEULL,
                      &r, &sig))
            CHECK(r == 0xFFFFFFFFFFFFFFFEULL,
                  "movsx rax,byte ptr [rbp-8] of 0xFE returned %#llx, expected the sign "
                  "extended 0xFFFFFFFFFFFFFFFE", (unsigned long long)r);
        else
            CHECK(0, "movsx from the guest stack did not run");
    }

    gs_free(&a);
    printf("  EXECUTED ON aarch64: lea from a general register base including one "
           "with REX.B set, and movzx/movsx/movsxd from a register and from the guest "
           "stack\n");
    printf("  EXECUTED ON aarch64: lea and the 64-bit immediate - all eight "
           "immediate bytes, an address formed from the frame pointer, and a guest "
           "VA taken from a rip-relative operand\n");
}
#else
static void test_lea_and_imm64_executes(void)
{
    printf("executing lea and the 64-bit immediate on real ARM64\n");
    printf("  SKIP: host is not aarch64 - encodings and refusals were checked, "
           "nothing generated was run\n");
}
#endif

#if defined(__aarch64__)
/* ---------------------------------------------------------------------------
 * RIP-relative access to the module's own image, executed on real ARM64.
 *
 * The emitted form is MOVZ/MOVK of the RVA into X16 followed by LDR Xt,[X19,X16].
 * Two things have to be true for that to be correct, and neither is visible from
 * the words alone:
 *
 *   - X19 has to hold the address RVA 0 actually lives at, supplied by the caller
 *     and preserved across calls. The trampoline sets it; the frame record saves
 *     and restores it so a translated function cannot leak it to its caller.
 *   - the RVA has to come from the image base, not from the address the code sits
 *     at. Those are two different buffers here on purpose: confuse them and the
 *     load reads the code page, which still returns a number and still looks like
 *     a pass.
 * ------------------------------------------------------------------------ */

static void test_image_relative_executes(void)
{
    static const uint64_t img_va   = 0x140000000ULL; /* guest VA of RVA 0      */
    static const uint64_t img_sz   = 0x2000ULL;      /* mapped image size      */
    static const uint64_t code_rva = 0x100ULL;       /* where the body sits    */
    static const uint64_t d32_rva  = 0x1000ULL;      /* a dword global         */
    static const uint64_t d64_rva  = 0x1008ULL;      /* a qword global         */
    uint8_t   g[32], body[24];
    uint32_t  prog[TRAMP_MAX];
    uint64_t  r = 0;
    size_t    gn = 0, k = 0, pn = 0, plen = 0;
    void     *img = NULL, *page = NULL;
    gs_arena  a;
    int       sig = 0, to = 0, ok;
    tr_func   f;
    tr_status st;

    printf("executing RIP-relative image access on real ARM64\n");

    /* MAP_SHARED, and not MAP_PRIVATE like every other mapping in this file.
     *
     * exec_generated runs the translated code in a FORKED child, so with
     * MAP_PRIVATE the image is copy-on-write: the child's store lands in its own
     * copy and the parent's buffer never changes. The round trip still returns the
     * right value, because it happens entirely inside the child, and the only thing
     * that fails is the parent looking at its own memory afterwards. That is easy
     * to misread as the translator storing to the wrong RVA. A shared anonymous
     * mapping is visible to both, so the assertion means what it says. */
    img = mmap(NULL, img_sz, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
               -1, 0);
    if (img == MAP_FAILED) {
        CHECK(0, "could not map a guest image");
        return;
    }
    if (!gs_alloc(4096, &a)) {
        CHECK(0, "no guest stack arena: %s", gs_last_error());
        munmap(img, img_sz);
        return;
    }
    *(uint32_t *)((uint8_t *)img + d32_rva) = 0xDEADBEEFu;
    *(uint64_t *)((uint8_t *)img + d64_rva) = 0x1122334455667788ULL;

    /* ---- 1. a 64-bit load reads its global through X19 + RVA ---- */
    memset(body, 0, sizeof body);
    k  = put_rip_rel(body, 0, 0, 0, d64_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "64-bit RIP-relative load: translation returned %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(f.needs_imgbase == 1,
              "a RIP-relative load did not request the image-base frame record");
        pn = build_trampoline(prog, 0, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "64-bit RIP-relative load did not run cleanly (to=%d sig=%d)",
                  to, sig);
            CHECK(r == 0x1122334455667788ULL,
                  "loaded %#llx, expected the qword global 0x1122334455667788",
                  (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 2. a 32-bit load must zero-extend, not sign-extend ---- */
    memset(body, 0, sizeof body);
    k = 0;
    /* mov rax,-1 first: dirties the upper half, so a translation that wrote only
     * 32 bits and left the rest stale cannot pass by luck. Sign extension would
     * give 0xFFFFFFFFDEADBEEF, a stale upper half the same, and only the W-form
     * load gives 0xDEADBEEF. */
    body[k++] = 0x48; body[k++] = 0xC7; body[k++] = 0xC0;
    body[k++] = 0xFF; body[k++] = 0xFF; body[k++] = 0xFF; body[k++] = 0xFF;
    k += put_rip_rel(body, k, 0, 1, d32_rva - code_rva);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "32-bit RIP-relative load: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 0, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "32-bit load did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 0xDEADBEEFu,
                  "a 32-bit load of 0xDEADBEEF returned %#llx: zero-extension "
                  "did not happen", (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 3. a store then a load round-trips through the image ---- */
    memset(body, 0, sizeof body);
    k = 0;
    k += put_rip_rel(body, k, 1, 0, d32_rva - code_rva);   /* mov [rip+d],rax */
    body[k++] = 0x48; body[k++] = 0xC7; body[k++] = 0xC0;  /* mov rax,-1      */
    body[k++] = 0xFF; body[k++] = 0xFF; body[k++] = 0xFF; body[k++] = 0xFF;
    k += put_rip_rel(body, k, 0, 0, d32_rva - code_rva);   /* mov rax,[rip+d] */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    /* the global is clobbered first: if the store silently did not happen, the
     * load would return the old 0xDEADBEEF and the round trip would look broken
     * rather than look passed, so the assertion below is the sharper one */
    *(uint64_t *)((uint8_t *)img + d32_rva) = 0ULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "RIP-relative store/load pair: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 0xA5A5ULL, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "store/load pair did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 0xA5A5ULL,
                  "round trip returned %#llx, expected the argument 0xA5A5",
                  (unsigned long long)r);
            CHECK(*(uint32_t *)((uint8_t *)img + d32_rva) == 0xA5A5u,
                  "the store did not land in the guest image at its RVA");
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 4. no image base: refused, never guessed at ---- */
    st = tr_translate_function(g, gn, img_va + code_rva, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "without an image base the load was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));

    /* ---- 5. an out-of-image target is refused at translation time ---- */
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, 0x10ULL,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a target outside the image was reported as %s, expected "
          "image-base-unknown", tr_reason_name(f.reason));

    /* ---- 6. a guest pointer in a register, pointing INTO the image ----
     *
     * This is the test that validates the two branch displacements, and word-level
     * assertions cannot do it: a wrong B.HS offset is still a perfectly valid
     * encoding, and so is a wrong B. If B.HS did not land on the BRK, or if the
     * skip did not land past it, an in-image pointer would either trap or execute
     * the trap on the way out. Loading the right value proves both at once. */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x48; body[k++] = 0x8B; body[k++] = 0x00;   /* mov rax,[rax] */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "register-base load returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        /* arg arrives in X0, which is guest RAX, so the pointer is the argument. */
        pn = build_trampoline(prog, img_va + d64_rva, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "an in-image pointer did not run cleanly (ok=%d to=%d sig=%d): a "
                  "bounds branch landing in the wrong place would stop it here",
                  ok, to, sig);
            CHECK(r == 0x1122334455667788ULL,
                  "loaded %#llx through the bounds check, expected 0x1122334455667788",
                  (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 7. the same instruction with a pointer OUTSIDE the image ----
     *
     * The claim is deliberately "it stopped", not "it raised SIGTRAP". Which signal
     * arrives is not portable - a sanitizer intercepts some of them - and the
     * property that matters is that an out-of-range guest pointer is stopped instead
     * of quietly reading whatever the host happens to have at that address and
     * handing back a plausible looking value. */
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + img_sz + 0x1000ULL, a.top,
                              (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(!to && sig != 0,
                  "a pointer one page past the image was NOT stopped (ok=%d to=%d "
                  "sig=%d) - the bounds check let an out-of-range guest address "
                  "through", ok, to, sig);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 8. read-modify-write against a global, executed ----
     *
     * Word-level assertions cannot prove this one. LDR / ADD / STR through X19+X17 is
     * three valid encodings whether or not X17 still holds the RVA by the time the
     * store runs, and a translation that clobbered it would store somewhere else in
     * the image rather than trap. Only running it and looking at the global tells the
     * two apart - which is why these cases come after the load cases above: they
     * change the memory those cases read. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 0u, 0, d64_rva - code_rva, 1);   /* add [rip],1 */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d64_rva) = 0x1122334455667788ULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add qword [rip],1: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 0, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "add qword [rip],1 did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(*(uint64_t *)((uint8_t *)img + d64_rva) == 0x1122334455667789ULL,
                  "the global holds %#llx, expected 0x1122334455667789: a "
                  "read-modify-write that lost its RVA would not land here",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d64_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 9. the same at 32 bits must not widen the store ----
     *
     * The upper half is set to all-ones on purpose. A 64-bit store of a zero-extended
     * W value would clear it, and the lower half would still come out right, so
     * checking only the dword would pass on a translation that writes eight bytes
     * where the guest wrote four. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 0u, 1, d32_rva - code_rva, 1);   /* add [rip],1 */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d32_rva) = 0xFFFFFFFFDEADBEEFULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add dword [rip],1: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 0, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "add dword [rip],1 did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(*(uint64_t *)((uint8_t *)img + d32_rva) == 0xFFFFFFFFDEADBEF0ULL,
                  "the global holds %#llx, expected 0xFFFFFFFFDEADBEF0: a 32-bit "
                  "read-modify-write must leave the upper half alone",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d32_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 10. an immediate store to a global, executed ---- */
    memset(body, 0, sizeof body);
    k = put_rip_rel_c7(body, 0, 0, d64_rva - code_rva, 0x2Au);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d64_rva) = 0ULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov qword [rip],0x2A: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 0, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "mov qword [rip],0x2A did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(*(uint64_t *)((uint8_t *)img + d64_rva) == 0x2AULL,
                  "the global holds %#llx, expected 0x2A",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d64_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 11. the flags a global compare sets must reach a branch ----
     *
     * cmp qword [rip+d],3 ; jz +4 ; add rax,1 ; ret
     *
     * Run twice with the global set to 3 and then to 4, so the two outcomes are
     * different return values rather than "it did not trap". RAX arrives as the
     * trampoline argument, which is why there is no `mov rax` in the body. A
     * read-modify-write that emitted ADDS instead of SUBS, or a compare that stored,
     * shows up here as the wrong branch - and the second run also checks the compare
     * left the global alone, which is the run-time half of "a compare writes nothing
     * back". */
    memset(body, 0, sizeof body);
    k  = put_rip_rel_grp1(body, 0, 7u, 0, d64_rva - code_rva, 3);
    body[k++] = 0x74; body[k++] = 0x04;              /* jz over the add */
    body[k++] = 0x48; body[k++] = 0x83; body[k++] = 0xC0; body[k++] = 0x01;
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp qword [rip],3 with a branch: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, 10, a.top, (uint64_t)img, f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            *(uint64_t *)((uint8_t *)img + d64_rva) = 3ULL;
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "the equal case did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 10ULL,
                  "with the global equal to the operand it returned %llu, expected "
                  "10: the branch was not taken, so ZF was not set",
                  (unsigned long long)r);
            CHECK(*(uint64_t *)((uint8_t *)img + d64_rva) == 3ULL,
                  "a compare changed the global to %#llx",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d64_rva));

            *(uint64_t *)((uint8_t *)img + d64_rva) = 4ULL;
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && !sig,
                  "the unequal case did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 11ULL,
                  "with the global one past the operand it returned %llu, expected "
                  "11: the branch was taken when it should not have been",
                  (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 12. a register-base load whose pointer arrives in an EXTENDED register ----
     *
     * mov r11,rax ; mov rax,[r11] ; ret, with the argument holding the guest VA of the
     * qword global. Case 6 covers the same instruction with the pointer in RAX, where
     * REX.B cannot matter, so it could not have caught the fold being dropped: the
     * bounds check still runs and still passes, on a pointer read out of the wrong
     * guest register. What makes this sharp is that RBX is zero here, so a dropped
     * REX.B bounds-checks address 0 and stops instead of loading. */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x49; body[k++] = 0x89; body[k++] = 0xC3;   /* mov r11,rax   */
    body[k++] = 0x49; body[k++] = 0x8B; body[k++] = 0x03;   /* mov rax,[r11] */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d64_rva) = 0x1122334455667788ULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "register-base load through r11: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + d64_rva, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "a pointer in an extended register did not run cleanly (ok=%d "
                  "to=%d sig=%d)", ok, to, sig);
            CHECK(r == 0x1122334455667788ULL,
                  "loaded %#llx through [r11], expected the qword global "
                  "0x1122334455667788", (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 13. read-modify-write through a POINTER in a guest register, executed ----
     *
     * The argument arrives in X0, which is guest RAX, so `add qword [rax],1` uses the
     * argument as its pointer. Nothing but running this can tell a translation that
     * stored back through the right address from one that stored through a register the
     * bounds check had already overwritten: both emit valid words, and only the second
     * leaves the global alone or lands somewhere else in the image. */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x48; body[k++] = 0x83; body[k++] = 0x00; body[k++] = 0x01;
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d64_rva) = 0x1122334455667788ULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add qword [rax],1: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + d64_rva, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "add qword [rax],1 did not run cleanly (ok=%d to=%d sig=%d)",
                  ok, to, sig);
            CHECK(*(uint64_t *)((uint8_t *)img + d64_rva) == 0x1122334455667789ULL,
                  "the global reached through a register holds %#llx, expected "
                  "0x1122334455667789",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d64_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 14. the same at 32 bits, with the upper half seeded ---- */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x83; body[k++] = 0x00; body[k++] = 0x01;      /* add dword [rax],1 */
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    *(uint64_t *)((uint8_t *)img + d32_rva) = 0xFFFFFFFFDEADBEEFULL;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add dword [rax],1: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + d32_rva, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "add dword [rax],1 did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(*(uint64_t *)((uint8_t *)img + d32_rva) == 0xFFFFFFFFDEADBEF0ULL,
                  "the global holds %#llx, expected 0xFFFFFFFFDEADBEF0: a 32-bit "
                  "read-modify-write through a pointer must leave the upper half alone",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d32_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 15. the flags a bounded compare sets must reach a branch ----
     *
     * cmp qword [rax],3 ; jz +6 ; mov eax,7 ; ret ; mov eax,9 ; ret
     *
     * Run with the global equal to and one past the operand, so the two outcomes are 9
     * and 7 rather than "it did not trap". */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x48; body[k++] = 0x83; body[k++] = 0x38; body[k++] = 0x03;
    body[k++] = 0x74; body[k++] = 0x06;
    body[k++] = 0xB8; body[k++] = 0x07; body[k++] = 0x00; body[k++] = 0x00; body[k++] = 0x00;
    body[k++] = 0xC3;
    body[k++] = 0xB8; body[k++] = 0x09; body[k++] = 0x00; body[k++] = 0x00; body[k++] = 0x00;
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp qword [rax],3 with a branch: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + d64_rva, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            *(uint64_t *)((uint8_t *)img + d64_rva) = 3ULL;
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "the bounded equal case did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 9ULL,
                  "with the global equal to the operand it returned %llu, expected 9: "
                  "the branch was not taken, so the compare's ZF never arrived",
                  (unsigned long long)r);
            *(uint64_t *)((uint8_t *)img + d64_rva) = 4ULL;
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "the bounded unequal case did not run cleanly (to=%d sig=%d)", to, sig);
            CHECK(r == 7ULL,
                  "with the global one past the operand it returned %llu, expected 7: "
                  "the branch was taken when it should not have been",
                  (unsigned long long)r);
            CHECK(*(uint64_t *)((uint8_t *)img + d64_rva) == 4ULL,
                  "a bounded compare changed the global to %#llx",
                  (unsigned long long)*(uint64_t *)((uint8_t *)img + d64_rva));
            munmap(page, plen); page = NULL;
        }
    }

    /* ---- 16. a pointer OUTSIDE the image is stopped, for the read-modify-write too ----
     *
     * Case 7 covers a load. A read-modify-write is worth its own case because it writes:
     * a bounds check that fired for loads and not for stores would let the guest scribble
     * on whatever the host has a page past the mapping. */
    memset(body, 0, sizeof body);
    k = 0;
    body[k++] = 0x48; body[k++] = 0x83; body[k++] = 0x00; body[k++] = 0x01;
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    if (st == TR_OK) {
        pn = build_trampoline(prog, img_va + img_sz + 0x1000ULL, a.top, (uint64_t)img,
                              f.words, f.n);
        page = code_page(prog, pn, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(!to && sig != 0,
                  "a read-modify-write through a pointer one page past the image was "
                  "NOT stopped (ok=%d to=%d sig=%d)", ok, to, sig);
            munmap(page, plen); page = NULL;
        }
    }

    gs_free(&a);
    munmap(img, img_sz);
    printf("  EXECUTED ON aarch64: RIP-relative image access - a 64-bit load, a "
           "32-bit load that zero-extends, and a store that lands at its RVA\n");
    printf("  EXECUTED ON aarch64: a guest pointer in a register - an in-image "
           "address loads exactly, an out-of-image address is stopped by the "
           "bounds check\n");
    printf("  EXECUTED ON aarch64: a global read-modify-write at both widths, an "
           "immediate store to a global, and a compare whose flags reach a branch "
           "without writing back\n");
    printf("  EXECUTED ON aarch64: the same four through a POINTER in a guest "
           "register, bounds-checked on every access, with a pointer outside the "
           "image stopped instead of written through\n");
}
#else
static void test_image_relative_executes(void)
{
    printf("executing RIP-relative image access on real ARM64, where X19 is observable\n");
    printf("  SKIP: host is not aarch64 - encodings, RVA bounds and refusals were "
           "checked, nothing generated was run\n");
}
#endif

/* ---------------------------------------------------------------------------
 * The AAPCS bridge: calling a real host function from translated guest code.
 *
 * Two things are checked, and they are checked differently because only one of
 * them can be made deterministic by execution.
 *
 * Argument order and the return value ARE checked by running it: a wrong shuffle
 * gives a wrong sum, and there is no way for a broken bridge to produce the right
 * one by luck.
 *
 * Register preservation is checked structurally, by the words. Whether a host
 * callee actually destroys guest RBX depends on what the compiler happened to emit
 * for it, so an execution test alone can pass with the save/restore missing.
 * abi_sink below makes the destruction as close to certain as portable C allows - a
 * call with eight arguments forces X0..X7 to be loaded, and guest RBX is X3 - and
 * the execution check still runs, but the word-level check is the one that cannot be
 * satisfied by luck.
 * ------------------------------------------------------------------------- */
__attribute__((noinline))
static uint64_t abi_sink(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                         uint64_t e, uint64_t f, uint64_t g, uint64_t h)
{ return (a ^ b) + (c ^ d) + (e ^ f) + (g ^ h); }

/* Stands in for a Win32 function the shim layer provides.
 *
 * It reports what it received through the RETURN VALUE, positionally weighted, and
 * not through a global. The generated code runs in a forked child, so a global it
 * writes is written in the child's address space and the parent reads back zeros -
 * which is what the first version of this test did, and it reported "the host
 * received 0,0,0,0" while the same run proved the call returned correctly. Only
 * what crosses back through the child's exit path is observable.
 *
 * Weighting the positions also makes the check stronger than a sum: a+b+c+d cannot
 * tell an argument that landed in the wrong register from one that landed in the
 * right one, and 1234 can. */
__attribute__((noinline))
static uint64_t abi_target(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    uint64_t s = abi_sink(1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u);
    return a * 1000u + b * 100u + c * 10u + d + (s - s);
}

/* Answers an IMPORT question with a GUEST-CALL answer, which is what a composite
 * resolver does when it cannot tell the two apart - an import slot sitting in a section
 * the linker marked executable looks exactly like a call target by address alone. */
static uint64_t resolve_wrong_tag_for_import(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    (void)user; (void)iat_va;
    return 0x380u | TR_GUEST_CALL;      /* slot 112's byte offset, tagged */
}

/* The mirror: answers a CALL REL32 question with a host-ABI answer. */
static uint64_t resolve_wrong_tag_for_call(uint64_t tgt, tr_question q, void *user)
{
    (void)q;
    (void)user; (void)tgt;
    return 0x3040u | TR_ABI_HOST;
}

/* Answers an import correctly, as the control for the refusal above. */
static uint64_t resolve_import_indirect(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    (void)user;
    return (uint64_t)(iat_va - IMAGE_BASE) | TR_ABI_HOST | TR_ABI_INDIRECT;
}


/* GRP1 and `mov imm` against a GLOBAL rather than a stack slot.
 *
 * Why this is a separate test from test_grp1_memory: the destination changes the
 * addressing, not the arithmetic. A stack slot is X14/X15 plus a signed offset that
 * the load itself can carry. A global is X19 plus an RVA, and the RVA has to stay
 * live in a register across the whole read-modify-write because the store addresses
 * through it a second time. That is the part worth pinning: it is where a
 * one-scratch implementation would silently overwrite the RVA with the value. */
static void test_grp1_image_destination(void)
{
    static const uint64_t img_va   = 0x140000000ULL;
    static const uint64_t img_sz   = 0x2000ULL;
    static const uint64_t code_rva = 0x100ULL;
    static const uint64_t g_rva    = 0x1800ULL;
    uint8_t   g[32], body[24];
    size_t    k, gn;
    tr_func   f;
    tr_status st;

    printf("translating GRP1 and mov-imm against a RIP-relative global\n");

    /* add qword [rip+d], 1 ; ret  ->  MOVZ X17 / LDR X16 / ADD X16 / STR X16 */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 0u, 0, g_rva - code_rva, 1);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add qword [rip],1 returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_movz_x(17u, (uint16_t)g_rva),
                          a64_ldr_reg(16u, 19u, 17u),
                          a64_adds_imm(16u, 16u, 1u)),
              "add qword [rip],1 did not emit MOVZ X17,#%#llx / LDR X16,[X19,X17] / "
              "ADD X16,X16,#1 in that order", (unsigned long long)g_rva);
        CHECK(has_seq3(&f, a64_ldr_reg(16u, 19u, 17u),
                          a64_adds_imm(16u, 16u, 1u),
                          a64_str_reg(16u, 19u, 17u)),
              "add qword [rip],1 did not store back through the same X17 RVA");
        /* The RVA goes in X17, not X16: X16 is the value. A translation that put the
         * RVA in X16 would still look right until the ADD clobbered it. */
        CHECK(!has_seq3(&f, a64_movz_x(16u, (uint16_t)g_rva),
                           a64_ldr_reg(16u, 19u, 16u),
                           a64_adds_imm(16u, 16u, 1u)),
              "add qword [rip],1 put the RVA in X16, which the ADD then clobbers");
        CHECK(f.needs_imgbase, "a global read-modify-write did not request the "
                               "image-base frame record");
    }

    /* sub qword [rip+d], 2 ; ret - the same shape with a SUB and a negated effect. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 5u, 0, g_rva - code_rva, 2);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "sub qword [rip],2 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_ldr_reg(16u, 19u, 17u),
                          a64_subs_imm(16u, 16u, 2u),
                          a64_str_reg(16u, 19u, 17u)),
              "sub qword [rip],2 did not emit LDR / SUB X16,X16,#2 / STR");
        CHECK(has_word(&f, a64_movz_x(17u, (uint16_t)g_rva)),
              "sub qword [rip],2 did not materialise the RVA in X17");
        CHECK(!has_word(&f, a64_movz_x(16u, (uint16_t)g_rva)),
              "sub qword [rip],2 put the RVA in X16, which the SUB then clobbers");
    }

    /* cmp qword [rip+d], 3 ; ret - and it must store NOTHING. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 7u, 0, g_rva - code_rva, 3);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp qword [rip],3 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        size_t i, stores = 0;
        CHECK(has_seq3(&f, a64_ldr_reg(16u, 19u, 17u),
                          a64_subs_imm(31u, 16u, 3u),
                          a64_ldp_imgbase_pop()),
              "cmp qword [rip],3 did not emit LDR / SUBS XZR,X16,#3 and then stop");
        CHECK(has_word(&f, a64_movz_x(17u, (uint16_t)g_rva)) &&
              !has_word(&f, a64_movz_x(16u, (uint16_t)g_rva)),
              "cmp qword [rip],3 did not keep the RVA in X17 and out of X16");
        for (i = 0; i < f.n; i++)
            if (f.words[i] == a64_str_reg(16u, 19u, 17u) ||
                f.words[i] == a64_stur(16u, 15u, 0))
                stores++;
        CHECK(stores == 0,
              "cmp qword [rip],3 emitted %zu store(s): a compare writes nothing back",
              stores);
    }

    /* The 32-bit form must use the W encoders throughout, because AArch64's
     * zero-extension is what makes a 32-bit x86 write match. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 0u, 1, g_rva - code_rva, 1);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "add dword [rip],1 returned %s", tr_status_name(st));
    if (st == TR_OK)
        CHECK(has_seq3(&f, a64_ldr_reg_w(16u, 19u, 17u),
                          a64_adds_w_imm(16u, 16u, 1u),
                          a64_str_reg_w(16u, 19u, 17u)),
              "add dword [rip],1 did not use the 32-bit load/arith/store encoders");

    /* mov qword [rip+d], imm32 ; ret - an immediate store to a global. This is how a
     * compiler initialises a file-scope variable, and 181 functions stopped here. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_c7(body, 0, 0, g_rva - code_rva, 0x2Au);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov qword [rip],0x2A returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_movz_x(17u, (uint16_t)g_rva),
                          a64_movz_x(16u, 0x2Au),
                          a64_str_reg(16u, 19u, 17u)),
              "mov qword [rip],0x2A did not emit RVA / value / STR in that order");
        CHECK(!has_word(&f, a64_movz_x(16u, (uint16_t)g_rva)),
              "mov qword [rip],0x2A built the RVA in X16, which the value overwrites");
    }

    /* The 32-bit immediate store, with a value that needs two words to build: the
     * RVA still has to survive them, which is why it lives in X17. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_c7(body, 0, 1, g_rva - code_rva, 0x00010002u);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_OK, "mov dword [rip],0x10002 returned %s", tr_status_name(st));
    if (st == TR_OK) {
        CHECK(has_seq3(&f, a64_movz_w(16u, 0x0002u), a64_movk_w(16u, 0x0001u, 16u),
                          a64_str_reg_w(16u, 19u, 17u)),
              "mov dword [rip],0x10002 did not build the value in X16 and store it");
        CHECK(f.words[0] == a64_stp_imgbase_push() &&
              f.words[1] == a64_movz_x(17u, (uint16_t)g_rva),
              "the RVA was not materialised before the value that clobbers X16");
    }

    /* An RVA outside the image is refused on its own reason, not translated into an
     * access past the host mapping - the same bound the loads and stores make. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_grp1(body, 0, 0u, 0, 0x9000ULL - code_rva, 1);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "an out-of-image global returned %s/%s, expected TRR_IMG_BASE",
          tr_status_name(st), tr_reason_name(f.reason));

    /* No image base supplied at all: refused, with the reason that names the fix. */
    memset(body, 0, sizeof body);
    k = put_rip_rel_c7(body, 0, 0, g_rva - code_rva, 1u);
    body[k++] = 0xC3;
    memcpy(g, body, k); gn = k;
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, 0, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMG_BASE,
          "a global store with no image base returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));

    /* An immediate past the 12-bit field is still refused, now for the image form
     * too: the arithmetic instruction cannot carry it. */
    {   /* add qword [rip+d], 0x10000 : 48 81 05 d32 imm32 */
        int64_t d = (int64_t)(g_rva - code_rva) - 11;
        memset(body, 0, sizeof body);
        k = 0;
        body[k++] = 0x48u; body[k++] = 0x81u; body[k++] = 0x05u;
        body[k++] = (uint8_t)(d & 0xFF);
        body[k++] = (uint8_t)((d >> 8) & 0xFF);
        body[k++] = (uint8_t)((d >> 16) & 0xFF);
        body[k++] = (uint8_t)((d >> 24) & 0xFF);
        body[k++] = 0x00; body[k++] = 0x00; body[k++] = 0x01; body[k++] = 0x00;
        body[k++] = 0xC3;
        memcpy(g, body, k); gn = k;
    }
    st = tr_translate_function_img(g, gn, img_va + code_rva, 0, img_va, img_sz,
                                   NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMM_RANGE,
          "0x81 with a 0x10000 immediate against a global returned %s/%s",
          tr_status_name(st), tr_reason_name(f.reason));
}

static void test_resolver_tag_mismatch(void)
{
    /* call [rip+0] ; ret - an indirect call through an import slot */
    static const uint8_t imp[] = { 0xFF,0x15, 0,0,0,0, 0xC3 };
    /* call +5 ; ret - a direct call to the ret, so the target is inside the buffer */
    static const uint8_t dir[] = { 0xE8, 0x01,0,0,0, 0xC3 };
    tr_func   f;
    tr_status st;
    size_t    k;
    int       leaked;

    printf("a resolver answer tagged for the other question is refused, not emitted\n");

    /* The bug this pins. The import site stripped the two tags it knew and emitted
     * whatever was left, so TR_GUEST_CALL survived into the constant materialised in the
     * branch register and the call went to 0x2000000000000380 - which the CPU truncated
     * to 0x380. Sixteen records on a real game bundle faulted there. Every emitted word
     * was a correct rendering of the value it had been handed, so no word-level check
     * could have caught it: only refusing the answer can. */
    /* Through the image variant, so both this and its control are on the same footing
     * and the refusal cannot be an artefact of a missing image base firing first. */
    st = tr_translate_function_img(imp, sizeof(imp), IMAGE_BASE + 0x1000u, 0u,
                                   IMAGE_BASE, 0x3000u,
                                   resolve_wrong_tag_for_import, NULL, &f);
    CHECK(st == TR_UNSUPPORTED,
          "an import call answered with TR_GUEST_CALL was translated: the tag would be "
          "materialised into the branch target, got %s", tr_status_name(st));
    leaked = 0;
    for (k = 0; k < f.n; k++)
        if ((f.words[k] & 0x0000801Fu) == 0x00008011u) leaked = 1;  /* MOVZ/MOVK into X17 */
    CHECK(!leaked || st != TR_OK,
          "a refused translation must not have emitted the slot-address constant");

    /* The control: the same bytes with a correctly tagged answer still translate. Without
     * this, "refuse anything tagged" would pass the test above and break every real
     * import call. */
    st = tr_translate_function_img(imp, sizeof(imp), IMAGE_BASE + 0x1000u, 0u,
                                   IMAGE_BASE, 0x3000u,
                                   resolve_import_indirect, NULL, &f);
    CHECK(st == TR_OK,
          "a correctly tagged indirect import call must still translate, got %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");

    /* The mirror at the call rel32 site: it already required its own tag, but requiring
     * TR_GUEST_CALL is not rejecting TR_ABI_HOST alongside it. */
    st = tr_translate_function(dir, sizeof(dir), IMAGE_BASE,
                               resolve_wrong_tag_for_call, NULL, &f);
    CHECK(st == TR_UNSUPPORTED,
          "a call rel32 answered with TR_ABI_HOST was translated: the host-ABI bit would "
          "be materialised into the slot offset, got %s", tr_status_name(st));
}

static uint64_t abi_resolve_tagged(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    (void)iat_va;
    return (uint64_t)(uintptr_t)*(void **)user | TR_ABI_HOST;
}

/* The control: the same address with no tag. */
static uint64_t abi_resolve_untagged(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    (void)iat_va;
    return (uint64_t)(uintptr_t)*(void **)user;
}

static void test_host_abi_bridge(void)
{
    /* mov rcx,1 ; mov rdx,2 ; mov r8,3 ; mov r9,4 ; call [rip+0] ; ret */
    static const uint8_t call4[] = {
        0x48,0xC7,0xC1, 0x01,0,0,0,
        0x48,0xC7,0xC2, 0x02,0,0,0,
        0x49,0xC7,0xC0, 0x03,0,0,0,
        0x49,0xC7,0xC1, 0x04,0,0,0,
        0xFF,0x15, 0,0,0,0,
        0xC3
    };
    /* keepbx lives inside the aarch64 block: only execution can observe whether
     * a callee-saved register survived, so on another host it would be unused. */
    void *target = (void *)(uintptr_t)&abi_target;
    tr_func f;
    tr_status st;

    printf("translating and running a call across the host ABI bridge\n");

    st = tr_translate_function(call4, sizeof(call4), IMAGE_BASE,
                               abi_resolve_tagged, &target, &f);
    CHECK(st == TR_OK, "a tagged host call returned %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        /* Four save pairs, a single STR for guest RSP, then the six shuffle MOVs.
         * Checked by word because a host callee that happens not to touch RBX would
         * let a missing save pass an execution test.
         *
         * X14 is a single STR and not a pair with itself, and the last check below
         * pins that for every register. LDP with Rt == Rt2 is CONSTRAINED
         * UNPREDICTABLE and UNDEFINED is a permitted resolution, so pairing X14 with
         * X14 emitted an instruction that real aarch64 hardware and QEMU both took
         * as illegal. The word-level assertions passed at the time, because they
         * asserted the sequence that was intended and the intention was the bug. */
        static const unsigned sv[4][2] = {
            { 3u, 4u }, { 5u, 15u }, { 10u, 11u }, { 12u, 13u }
        };
        size_t base = 0, found = 0;
        for (size_t i = 0; i + 4 < f.n && !found; i++)
            if (f.words[i] == a64_stp_pre(sv[0][0], sv[0][1], 31u, -16)) {
                base = i; found = 1;
            }
        CHECK(found == 1, "the bridge's first STP is not in the %zu emitted words",
              f.n);
        if (found) {
            for (unsigned k = 1; k < 4u; k++)
                CHECK(f.words[base+k] == a64_stp_pre(sv[k][0], sv[k][1], 31u, -16),
                      "save pair %u is 0x%08X, expected STP X%u,X%u,[SP,#-16]! "
                      "0x%08X", k, f.words[base+k], sv[k][0], sv[k][1],
                      a64_stp_pre(sv[k][0], sv[k][1], 31u, -16));
            CHECK(f.words[base+4] == a64_str_pre(14u, 31u, -16),
                  "guest RSP is saved as 0x%08X, expected STR X14,[SP,#-16]! "
                  "0x%08X - a single register, never a pair with itself",
                  f.words[base+4], a64_str_pre(14u, 31u, -16));
            /* Exhaustive: no load-pair anywhere in the function may name the same
             * register twice. This is the assertion that would have caught the
             * SIGILL before it reached a runner. */
            {   size_t bad = 0;
                for (size_t i = 0; i < f.n; i++)
                    for (unsigned rg = 0; rg < 31u; rg++)
                        if (f.words[i] == a64_ldp_post(rg, rg, 31u, 16)) bad = 1;
                CHECK(bad == 0,
                      "an LDP with Rt == Rt2 was emitted: CONSTRAINED UNPREDICTABLE, "
                      "and UNDEFINED is a permitted resolution, so hardware is "
                      "entitled to take it as an illegal instruction");
            }
            CHECK(f.words[base+5]  == a64_mov_reg(16u, 1u),
                  "the shuffle must save guest RCX before X1 is overwritten");
            CHECK(f.words[base+6]  == a64_mov_reg(17u, 2u),
                  "the shuffle must save guest RDX before X2 is overwritten");
            CHECK(f.words[base+7]  == a64_mov_reg(0u, 16u), "host arg0 = guest RCX");
            CHECK(f.words[base+8]  == a64_mov_reg(1u, 17u), "host arg1 = guest RDX");
            CHECK(f.words[base+9]  == a64_mov_reg(2u, 6u),  "host arg2 = guest R8");
            CHECK(f.words[base+10] == a64_mov_reg(3u, 7u),  "host arg3 = guest R9");
            /* Every pop present. Located by scan rather than by an offset from the
             * BLR, because the target constant between them is a variable number of
             * words. */
            {   size_t seen = 0;
                for (size_t i = base + 11; i < f.n; i++)
                    if (f.words[i] == a64_ldr_post(14u, 31u, 16)) { seen = 1; break; }
                CHECK(seen == 1, "the LDR restoring guest RSP (X14) is missing");
            }
            for (unsigned k = 0; k < 4u; k++) {
                size_t seen = 0;
                for (size_t i = base + 11; i < f.n; i++)
                    if (f.words[i] ==
                        a64_ldp_post(sv[3u-k][0], sv[3u-k][1], 31u, 16)) { seen = 1; break; }
                CHECK(seen == 1, "the pop restoring save pair %u (X%u,X%u) is missing",
                      3u-k, sv[3u-k][0], sv[3u-k][1]);
            }
        }
    }

    /* An untagged resolve must keep today's behaviour exactly: BLR with the guest
     * register state passed through, because the callee is translated guest code
     * expecting the x86-64 convention. Bridging it would break the pipeline test,
     * and the two paths must not drift into each other. */
    st = tr_translate_function(call4, sizeof(call4), IMAGE_BASE,
                               abi_resolve_untagged, &target, &f);
    CHECK(st == TR_OK, "an untagged call returned %s", tr_status_name(st));
    if (st == TR_OK) {
        size_t stp = 0;
        for (size_t i = 0; i < f.n; i++)
            if (f.words[i] == a64_stp_pre(3u, 4u, 31u, -16)) stp = 1;
        CHECK(stp == 0,
              "an untagged call emitted the bridge: a guest-to-guest call would have "
              "its arguments shuffled into the wrong registers");
    }

    /* The regression that moved the tag out of bit 0. On x86-64 instructions are
     * variable length and a function may legitimately start at an odd address -
     * measured on this host, &abi_target came back 0x55ec35b5a435. A resolver
     * returning an odd address therefore still means "untagged", and with the tag in
     * bit 0 this exact call emitted the bridge: the translator would have shuffled
     * the arguments of a guest-to-guest call into AAPCS positions on the strength of
     * nothing but where the linker happened to place a function. */
    {
        void *odd = (void *)((uintptr_t)target + 1u);
        st = tr_translate_function(call4, sizeof(call4), IMAGE_BASE,
                                   abi_resolve_untagged, &odd, &f);
        CHECK(st == TR_OK, "an odd untagged target returned %s", tr_status_name(st));
        if (st == TR_OK) {
            size_t stp = 0;
            for (size_t i = 0; i < f.n; i++)
                if (f.words[i] == a64_stp_pre(3u, 4u, 31u, -16)) stp = 1;
            CHECK(stp == 0,
                  "an odd host address was read as the ABI tag: on x86-64 a function "
                  "need not be aligned, so bit 0 of a real address is not free");
        }
    }

#if defined(__aarch64__)
    {
        /* mov rbx,0x1111 ; call [rip+0] ; mov rax,rbx ; ret */
        static const uint8_t keepbx[] = {
            0x48,0xC7,0xC3, 0x11,0x11,0,0,
            0xFF,0x15, 0,0,0,0,
            0x48,0x89,0xD8,
            0xC3
        };
        gs_arena a;
        uint64_t r = 0;
        int      sig = 0, to = 0, ok;
        uint32_t prog[TRAMP_MAX];
        size_t   n, plen = 0;
        void    *page;

        if (!gs_alloc(4096, &a)) {
            CHECK(0, "could not allocate an arena: %s", gs_last_error());
            return;
        }
        st = tr_translate_function(call4, sizeof(call4), IMAGE_BASE,
                                   abi_resolve_tagged, &target, &f);
        if (st == TR_OK) {
            n = build_trampoline(prog, 0u, a.top, 0u, f.words, f.n);
            page = code_page(prog, n, &plen);
            CHECK(page != NULL, "could not map an executable page");
            if (page) {
                fflush(stdout);
                ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
                CHECK(ok && !to && sig == 0,
                      "the bridged call did not run cleanly (ok=%d to=%d sig=%d)",
                      ok, to, sig);
                /* 1234 means guest RCX,RDX,R8,R9 = 1,2,3,4 arrived as AAPCS
                 * X0,X1,X2,X3 in that order, and that the host's return value in X0
                 * came back as guest RAX needing no shuffling of its own. Any other
                 * number names the permutation that went wrong. */
                CHECK(r == 1234,
                      "the bridged call returned %llu, expected 1234 - guest "
                      "RCX,RDX,R8,R9 holding 1,2,3,4 must arrive as AAPCS X0..X3 in "
                      "that order, and the host's X0 return must come back as guest "
                      "RAX", (unsigned long long)r);
                munmap(page, plen); page = NULL;
            }
        }

        st = tr_translate_function(keepbx, sizeof(keepbx), IMAGE_BASE,
                                   abi_resolve_tagged, &target, &f);
        if (st == TR_OK) {
            n = build_trampoline(prog, 0u, a.top, 0u, f.words, f.n);
            page = code_page(prog, n, &plen);
            if (page) {
                fflush(stdout);
                ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
                CHECK(ok && !to && sig == 0,
                      "the RBX-survival call did not run cleanly (sig=%d)", sig);
                CHECK(r == 0x1111,
                      "guest RBX came back as %#llx, expected 0x1111: the host callee "
                      "called through X0..X7 and RBX maps to X3, which the AAPCS "
                      "makes caller-saved, so only the bridge's save and restore "
                      "keeps it", (unsigned long long)r);
                munmap(page, plen); page = NULL;
            }
        }
        gs_free(&a);
        printf("  EXECUTED ON aarch64: the host ABI bridge - guest RCX,RDX,R8,R9 "
               "arrive as AAPCS X0..X3, the return value comes back in RAX, and "
               "guest RBX survives a callee that clobbers X3\n");
    }
#else
    printf("  SKIP: host is not aarch64 - the bridge's words were checked, the call "
           "was not made\n");
#endif
}

/* ---------------------------------------------------------------------------
 * A complete guest program, translated and run.
 *
 * This is not a unit test of one instruction. It is the sequence a small Windows
 * console program's entry point actually performs:
 *
 *     h = GetStdHandle(STD_OUTPUT_HANDLE);
 *     ok = WriteFile(h, msg, len, NULL);
 *     ExitProcess(0);
 *     return ok;
 *
 * assembled here as x86-64, translated to AArch64, and executed. The three calls
 * cross the host ABI bridge into C shims, so the message below reaches stdout only
 * if every layer held: the decoder, the translator, the bridge's argument shuffle,
 * the shim's guest-pointer translation, and the bridge's preservation of RBX, which
 * this program uses to carry WriteFile's result across the ExitProcess call.
 *
 * That is why the message is the assertion. No C code in the parent process writes
 * it. It can only appear if the translated guest code ran.
 * ------------------------------------------------------------------------- */
#define GP_IMG_VA     0x140000000ULL
#define GP_CODE_RVA   0x1000u
#define GP_IAT_RVA    0x2000u
#define GP_MSG_RVA    0x2100u
#define GP_IMG_SZ     0x3000u
#define GP_STD_HANDLE 7u          /* an opaque token, not a real descriptor */

static uint8_t  gp_img[GP_IMG_SZ];
static int32_t  gp_last_std = 0;
static uint32_t gp_wrote    = 0;
static uint32_t gp_exit     = 0;
static int      gp_exited   = 0;

/* A guest pointer is a guest VA. The shim has to do what the emitted bounds check
 * does for a load: prove it falls inside the image, then add the host base. Passing
 * it straight to fwrite would hand the host an address from the guest's space. */
static const uint8_t *gp_guest_ptr(uint64_t va, uint64_t need)
{
    if (need == 0 || need > GP_IMG_SZ) return NULL;
    if (va < GP_IMG_VA || va - GP_IMG_VA > GP_IMG_SZ - need) return NULL;
    return gp_img + (va - GP_IMG_VA);
}

static uint64_t shim_GetStdHandle(uint64_t nStdHandle)
{
    /* The guest wrote ECX, and x86-64 zero-extends a 32-bit write into the full
     * register, so -11 arrives as 0x00000000FFFFFFF5. Reading it as a 64-bit
     * signed value would see 4294967285 and refuse the request. The real API takes
     * a DWORD, so this reads it as one - a detail of the convention that is easy to
     * miss and silently breaks every negative constant. */
    gp_last_std = (int32_t)(uint32_t)nStdHandle;
    return (gp_last_std == -11) ? GP_STD_HANDLE : 0u;
}

static uint64_t shim_WriteFile(uint64_t hFile, uint64_t lpBuffer,
                               uint64_t nBytes, uint64_t lpWritten)
{
    const uint8_t *p = gp_guest_ptr(lpBuffer, nBytes);
    if (hFile != GP_STD_HANDLE || !p) return 0;            /* FALSE */
    fwrite(p, 1, (size_t)nBytes, stdout);
    fflush(stdout);
    if (lpWritten) {
        uint8_t *w = (uint8_t *)gp_guest_ptr(lpWritten, 4u);
        if (!w) return 0;
        w[0] = (uint8_t)(nBytes);       w[1] = (uint8_t)(nBytes >> 8);
        w[2] = (uint8_t)(nBytes >> 16); w[3] = (uint8_t)(nBytes >> 24);
    }
    gp_wrote = (uint32_t)nBytes;
    return 1;                                              /* TRUE */
}

static uint64_t shim_ExitProcess(uint64_t code)
{
    gp_exit = (uint32_t)code;
    gp_exited = 1;
    /* Deliberately does NOT terminate. A real ExitProcess never returns, and
     * honouring that from inside generated code needs either a longjmp out of it or
     * an actual process to end - the harness still has to collect the return value.
     * Recorded and returned, and stated here rather than left to look faithful. */
    return 0;
}

static uint64_t gp_resolve(uint64_t iat_va, tr_question q, void *user)
{
    (void)q;
    (void)user;
    if (iat_va == GP_IMG_VA + GP_IAT_RVA + 0u)
        return (uint64_t)(uintptr_t)&shim_GetStdHandle | TR_ABI_HOST;
    if (iat_va == GP_IMG_VA + GP_IAT_RVA + 8u)
        return (uint64_t)(uintptr_t)&shim_WriteFile    | TR_ABI_HOST;
    if (iat_va == GP_IMG_VA + GP_IAT_RVA + 16u)
        return (uint64_t)(uintptr_t)&shim_ExitProcess  | TR_ABI_HOST;
    return 0;
}

static void gp_put32(uint8_t *p, int32_t d)
{
    uint32_t u = (uint32_t)d;
    p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8);
    p[2] = (uint8_t)(u >> 16); p[3] = (uint8_t)(u >> 24);
}

static size_t gp_build(const char *msg, uint32_t msg_len)
{
    uint8_t *c = gp_img + GP_CODE_RVA;
    size_t   n = 0, at_call[3], at_lea, k;

    memset(gp_img, 0, sizeof gp_img);
    memcpy(gp_img + GP_MSG_RVA, msg, msg_len);

    /* mov ecx, -11                      STD_OUTPUT_HANDLE */
    c[n++] = 0xB9; c[n++] = 0xF5; c[n++] = 0xFF; c[n++] = 0xFF; c[n++] = 0xFF;
    /* call [rip -> IAT[0]]              GetStdHandle */
    at_call[0] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;
    /* mov rcx, rax                      handle becomes arg0 */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xC1;
    /* lea rdx, [rip -> msg]             buffer, an image-relative guest VA */
    at_lea = n; c[n++] = 0x48; c[n++] = 0x8D; c[n++] = 0x15; n += 4;
    /* mov r8d, msg_len */
    c[n++] = 0x41; c[n++] = 0xC7; c[n++] = 0xC0;
    c[n++] = (uint8_t)msg_len; c[n++] = 0; c[n++] = 0; c[n++] = 0;
    /* mov r9d, 0                        lpOverlapped = NULL */
    c[n++] = 0x41; c[n++] = 0xC7; c[n++] = 0xC1; c[n++] = 0; c[n++] = 0; c[n++] = 0; c[n++] = 0;
    /* call [rip -> IAT[1]]              WriteFile */
    at_call[1] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;
    /* mov rbx, rax                      carry TRUE across the next call; RBX is
     * callee-saved in x86-64 but maps to X3, which the AAPCS makes caller-saved, so
     * only the bridge's save and restore keeps it. */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xC3;
    /* mov ecx, 0 */
    c[n++] = 0xB9; c[n++] = 0; c[n++] = 0; c[n++] = 0; c[n++] = 0;
    /* call [rip -> IAT[2]]              ExitProcess */
    at_call[2] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;
    /* mov rax, rbx                      return WriteFile's result */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xD8;
    /* ret */
    c[n++] = 0xC3;

    /* RIP-relative displacements are relative to the END of each instruction, so
     * they cannot be filled in until the lengths are known. Written byte by byte
     * rather than by memcpy of an int32_t, so nothing here assumes the host's
     * byte order matches the guest's. */
    for (k = 0; k < 3u; k++)
        gp_put32(c + at_call[k] + 2,
                 (int32_t)((GP_IMG_VA + GP_IAT_RVA + 8u * (uint32_t)k)
                           - (GP_IMG_VA + GP_CODE_RVA + at_call[k] + 6u)));
    gp_put32(c + at_lea + 3,
             (int32_t)((GP_IMG_VA + GP_MSG_RVA)
                       - (GP_IMG_VA + GP_CODE_RVA + at_lea + 7u)));
    return n;
}

static void test_guest_program_runs(void)
{
    static const char msg[] =
        "GUEST PROGRAM RAN: x86-64 code, translated to AArch64, called "
        "GetStdHandle and WriteFile through the host ABI bridge\r\n";
    const uint32_t msg_len = (uint32_t)(sizeof msg - 1u);
    size_t   gn;
    tr_func  f;
    tr_status st;

    printf("running a whole guest program through the shims\n");
    gn = gp_build(msg, msg_len);

    st = tr_translate_function(gp_img + GP_CODE_RVA, gn, GP_IMG_VA + GP_CODE_RVA,
                               gp_resolve, NULL, &f);
    CHECK(st == TR_OK, "the guest program did not translate: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st != TR_OK) return;
    CHECK(f.needs_frame == 1,
          "three import calls did not request the X29/X30 record");

#if defined(__aarch64__)
    {
        gs_arena a;
        uint64_t r = 0;
        int      sig = 0, to = 0, ok;
        uint32_t prog[TRAMP_MAX];
        size_t   n, plen = 0;
        void    *page;

        if (!gs_alloc(64u * 1024u, &a)) {
            CHECK(0, "could not allocate an arena: %s", gs_last_error());
            return;
        }
        gp_last_std = 0; gp_wrote = 0; gp_exit = 0; gp_exited = 0;

        /* X19 is the host address the guest image is mapped at, which is what makes
         * the RIP-relative and register-base accesses land in gp_img. */
        n = build_trampoline(prog, 0u, a.top, (uint64_t)(uintptr_t)gp_img,
                             f.words, f.n);
        page = code_page(prog, n, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            fflush(stdout);
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            /* The message above was written by the CHILD, so the parent cannot read
             * the shim globals back - a forked child's writes stay in its own
             * address space. What crosses back is the return value, which is
             * WriteFile's TRUE, so it is only 1 if GetStdHandle returned a usable
             * handle AND the buffer bounds check accepted the guest VA AND the write
             * happened. The message in the log is the other half of the evidence, and
             * no C code in the parent writes it. */
            CHECK(ok && !to && sig == 0,
                  "the guest program did not run cleanly (ok=%d to=%d sig=%d)",
                  ok, to, sig);
            CHECK(r == 1,
                  "the guest program returned %llu, expected WriteFile's TRUE: a "
                  "shim that got a bad handle, a bad buffer pointer or a wrong "
                  "argument order returns FALSE", (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
        gs_free(&a);
        printf("  EXECUTED ON aarch64: a whole guest program - GetStdHandle, "
               "WriteFile and ExitProcess through the bridge, carrying a result in "
               "RBX across the last call\n");
    }
#else
    printf("  SKIP: host is not aarch64 - the program translated but was not run\n");
#endif
}

#define GP_BUF_RVA    0x2200u   /* the line buffer the countdown writes into */

/* Builds a guest program with a LOOP in it. The countdown is 9 down to 0, and
 * every line is its own WriteFile call through the host ABI bridge, so the loop
 * exercises the backward branch, the bounds-checked store into the image and ten
 * bridged calls in one body.
 *
 * The counter is decremented BEFORE the digit is printed, which is not the obvious
 * shape and is deliberate: GRP1 with mod=3 is emitted as a 64-bit op, so a counter
 * that ran past zero would wrap to 0xFFFFFFFFFFFFFFFF, `cmp esi,0` would never see
 * zero and the loop would not terminate. Decrementing first makes the last value
 * exactly zero and the loop ends on its own condition. */
static size_t gp_build_loop(const uint8_t *mark, uint32_t mark_len)
{
    uint8_t *c = gp_img + GP_CODE_RVA;
    size_t   n = 0;
    size_t   at_call[4], at_lea_buf, at_lea_mark, at_movlen, at_top, at_jnz;
    size_t   k;

    memset(gp_img, 0, sizeof gp_img);
    memcpy(gp_img + GP_MSG_RVA, mark, mark_len);

    c[n++] = 0xB9; c[n++] = 0xF5; c[n++] = 0xFF; c[n++] = 0xFF; c[n++] = 0xFF; /* mov ecx,-11 */
    at_call[0] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;                     /* call GetStdHandle */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xC3;                               /* mov rbx,rax */
    /* xor edi,edi - the iteration counter zeroes ITSELF. The trampoline sets X0, X14,
     * X15 and X19 and leaves every other host register at whatever the caller had,
     * so RDI (X5) on entry is garbage. The first run of this test on a real aarch64
     * runner reported "the loop ran 11 times, expected 10": the accumulator started
     * at 1. A real program initialises its own locals and so does this one, which is
     * also the only way the count it returns means anything. */
    c[n++] = 0x31; c[n++] = 0xFF;                                              /* xor edi,edi */
    c[n++] = 0xBE; c[n++] = 0x0A; c[n++] = 0; c[n++] = 0; c[n++] = 0;          /* mov esi,10 */

    at_top = n;
    c[n++] = 0x83; c[n++] = 0xEE; c[n++] = 0x01;                               /* sub esi,1 */
    c[n++] = 0x44; c[n++] = 0x8B; c[n++] = 0xC6;                               /* mov r8d,esi */
    c[n++] = 0x41; c[n++] = 0x83; c[n++] = 0xC0; c[n++] = 0x30;                /* add r8d,'0' */
    at_lea_buf = n; c[n++] = 0x48; c[n++] = 0x8D; c[n++] = 0x15; n += 4;       /* lea rdx,[rip->buf] */
    c[n++] = 0x44; c[n++] = 0x89; c[n++] = 0x02;                               /* mov [rdx],r8d */
    c[n++] = 0x41; c[n++] = 0xB9; c[n++] = 0x0A; c[n++] = 0; c[n++] = 0; c[n++] = 0; /* mov r9d,10 */
    c[n++] = 0x44; c[n++] = 0x89; c[n++] = 0x4A; c[n++] = 0x01;                /* mov [rdx+1],r9d */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xD9;                               /* mov rcx,rbx */
    c[n++] = 0x41; c[n++] = 0xB8; c[n++] = 0x02; c[n++] = 0; c[n++] = 0; c[n++] = 0; /* mov r8d,2 */
    c[n++] = 0x41; c[n++] = 0xB9; c[n++] = 0; c[n++] = 0; c[n++] = 0; c[n++] = 0;    /* mov r9d,0 */
    at_call[1] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;                      /* call WriteFile */
    c[n++] = 0x83; c[n++] = 0xC7; c[n++] = 0x01;                               /* add edi,1 */
    c[n++] = 0x83; c[n++] = 0xFE; c[n++] = 0x00;                               /* cmp esi,0 */
    at_jnz = n; c[n++] = 0x75; c[n++] = 0x00;                                  /* jnz top */

    at_lea_mark = n; c[n++] = 0x48; c[n++] = 0x8D; c[n++] = 0x15; n += 4;      /* lea rdx,[rip->mark] */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xD9;                               /* mov rcx,rbx */
    at_movlen = n; c[n++] = 0x41; c[n++] = 0xB8; n += 4;                       /* mov r8d,mark_len */
    c[n++] = 0x41; c[n++] = 0xB9; c[n++] = 0; c[n++] = 0; c[n++] = 0; c[n++] = 0;    /* mov r9d,0 */
    at_call[2] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;                      /* call WriteFile */
    c[n++] = 0xB9; c[n++] = 0; c[n++] = 0; c[n++] = 0; c[n++] = 0;             /* mov ecx,0 */
    at_call[3] = n; c[n++] = 0xFF; c[n++] = 0x15; n += 4;       /* call ExitProcess */
    c[n++] = 0x48; c[n++] = 0x89; c[n++] = 0xF8;                               /* mov rax,rdi */
    c[n++] = 0xC3;                                                             /* ret */

    /* RIP-relative displacements are relative to the END of their own instruction. */
    for (k = 0; k < 4u; k++)
        gp_put32(c + at_call[k] + 2u,
                 (int32_t)((GP_IMG_VA + GP_IAT_RVA + ((k == 3u) ? 16u : (k == 0u ? 0u : 8u)))
                           - (GP_IMG_VA + GP_CODE_RVA + at_call[k] + 6u)));
    gp_put32(c + at_lea_buf  + 3u, (int32_t)((GP_IMG_VA + GP_BUF_RVA) - (GP_IMG_VA + GP_CODE_RVA + at_lea_buf  + 7u)));
    gp_put32(c + at_lea_mark + 3u, (int32_t)((GP_IMG_VA + GP_MSG_RVA) - (GP_IMG_VA + GP_CODE_RVA + at_lea_mark + 7u)));
    gp_put32(c + at_movlen   + 2u, (int32_t)mark_len);
    c[at_jnz + 1u] = (uint8_t)(uint32_t)(int32_t)((int64_t)at_top - (int64_t)(at_jnz + 2u));
    return n;
}

static void test_guest_program_loops(void)
{
    static const char mark[] =
        "GUEST LOOP RAN: ten iterations of a backward branch, each one a WriteFile "
        "through the host ABI bridge\r\n";
    const uint32_t mark_len = (uint32_t)(sizeof mark - 1u);
    size_t   gn;
    tr_func  f;
    tr_status st;

    printf("running a guest program with a loop through the shims\n");
    gn = gp_build_loop((const uint8_t *)mark, mark_len);

    /* The _img variant, not the plain one: the countdown stores its digit through a
     * register-base pointer, and that access is only bounds-checkable when the
     * module's size is known. Without it the store is refused rather than guessed. */
    st = tr_translate_function_img(gp_img + GP_CODE_RVA, gn, GP_IMG_VA + GP_CODE_RVA,
                                   0, GP_IMG_VA, GP_IMG_SZ, gp_resolve, NULL, &f);
    CHECK(st == TR_OK, "the looping guest program did not translate: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st != TR_OK) return;
    CHECK(f.needs_frame == 1, "the looping program did not request the X29/X30 record");
    /* A loop is a branch whose target comes before it. The translator already counts
     * those, and asserting the count here is what separates "a backward branch was
     * emitted" from "the jnz was silently dropped", which would also translate fine
     * and would simply not loop. */
    CHECK(f.backwards >= 1,
          "the countdown's backward branch was not emitted (backwards=%u)",
          (unsigned)f.backwards);

#if defined(__aarch64__)
    {
        gs_arena a;
        uint64_t r = 0;
        int      sig = 0, to = 0, ok;
        uint32_t prog[TRAMP_MAX];
        size_t   n, plen = 0;
        void    *page;

        if (!gs_alloc(64u * 1024u, &a)) {
            CHECK(0, "could not allocate an arena: %s", gs_last_error());
            return;
        }
        gp_last_std = 0; gp_wrote = 0; gp_exit = 0; gp_exited = 0;

        n = build_trampoline(prog, 0u, a.top, (uint64_t)(uintptr_t)gp_img,
                             f.words, f.n);
        page = code_page(prog, n, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            fflush(stdout);
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            /* Ten is the iteration count accumulated in RDI, which the bridge saves
             * and restores around every one of the ten calls. A bridge that clobbered
             * RDI, or a loop that ran the wrong number of times, gives a different
             * number - and a loop that never terminated is caught as a timeout
             * instead of passing quietly. */
            CHECK(ok && !to && sig == 0,
                  "the looping guest program did not run cleanly (ok=%d to=%d sig=%d)"
                  " - a timeout here means the countdown did not terminate",
                  ok, to, sig);
            CHECK(r == 10,
                  "the loop ran %llu times, expected 10: RDI is the accumulator and "
                  "the bridge must preserve it across every WriteFile call",
                  (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
        gs_free(&a);
        printf("  EXECUTED ON aarch64: a guest program with a loop - a backward "
               "branch taken ten times, ten WriteFile calls through the host ABI "
               "bridge, and an accumulator in RDI that survived all ten\n");
    }
#else
    printf("  SKIP: host is not aarch64, the looping guest program was translated "
           "but not executed (%u words, %u branches, %u backwards)\n",
           (unsigned)f.n, (unsigned)f.branches, (unsigned)f.backwards);
#endif
}

/* C7 with a memory destination: the store half of the immediate mov.
 *
 * This is the instruction that stood between the first real PE this pipeline was
 * pointed at and translating past its first call. mingw-w64 compiled an entry point
 * that opened `sub $0x38,%rsp` and then passed WriteFile's fifth argument with
 * `movq $0x0,0x20(%rsp)`. AArch64 has no store-immediate, so the constant is
 * materialised in the scratch register and a STUR follows it. */
/* 0x90 was the seventh most common blocker on a real game module - 127 functions
 * stopped there - and it is padding, not code. These check both halves of the
 * decision: that a NOP costs nothing, and that the prefix is what distinguishes it
 * from the instruction sharing its opcode byte. */
/* Does this exact three-word sequence appear contiguously anywhere in the body? Used
 * instead of fixed indices because where a body starts depends on which frame records
 * the whole function needs, not on the instruction being tested. */

/* GRP1 with a memory destination: 459 functions on a real game module stopped at 0x83
 * and 109 at 0x81, while the register form of the same group already worked. The sharp
 * assertion here is that the load uses the DISPLACEMENT and the arithmetic uses the
 * IMMEDIATE, because those are two different numbers in one instruction and one field
 * cannot hold both - the first version of this did try, and loaded from the immediate. */
static void test_grp1_memory(void)
{
    /* add qword [rbp-8], 1 ; ret */
    static const uint8_t addq[] = { 0x48,0x83,0x45,0xF8,0x01, 0xC3 };
    /* sub qword [rbp-8], 1 ; ret */
    static const uint8_t subq[] = { 0x48,0x83,0x6D,0xF8,0x01, 0xC3 };
    /* cmp qword [rbp-8], 0 ; ret */
    static const uint8_t cmpq[] = { 0x48,0x83,0x7D,0xF8,0x00, 0xC3 };
    /* add dword [rbp-8], 1 ; ret - the 32-bit form */
    static const uint8_t addd[] = { 0x83,0x45,0xF8,0x01, 0xC3 };
    /* add qword [rsp+0x10], 5 ; ret - an RSP base, which needs a SIB byte */
    static const uint8_t addsp[] = { 0x48,0x83,0x44,0x24,0x10,0x05, 0xC3 };
    /* cmp qword [rbp-8], 0 ; jz to the ret ; ret - the flags have to reach a branch */
    static const uint8_t cmpjz[] = { 0x48,0x83,0x7D,0xF8,0x00, 0x74,0x00, 0xC3 };
    /* add qword [rbp+8], 1 - the caller's frame */
    static const uint8_t caller[] = { 0x48,0x83,0x45,0x08,0x01, 0xC3 };
    /* add qword [rsp-8], 1 - the red zone */
    static const uint8_t red[] = { 0x48,0x83,0x44,0x24,0xF8,0x01, 0xC3 };
    /* add qword [rbp-8], 0x10000 - an immediate past the 12-bit field */
    static const uint8_t big[] = { 0x48,0x81,0x45,0xF8, 0x00,0x00,0x01,0x00, 0xC3 };
    /* add qword [rbp-8], 256 - the imm32 opcode, and this one does fit */
    static const uint8_t imm32[] = { 0x48,0x81,0x45,0xF8, 0x00,0x01,0x00,0x00, 0xC3 };
    tr_func   f;
    tr_status st;

    printf("grp1 with a memory destination reads, applies, and writes back\n");

    st = tr_translate_function(addq, sizeof(addq), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "add qword [rbp-8],1 was refused: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        /* Six, and the composition matters more than the number: one word for the
         * guest-stack record this function needs, three for the read-modify-write, and
         * two for the epilogue that restores it and returns. Asserting three - just the
         * instruction itself - is what the first version of this test did, and it was
         * wrong about the translation rather than about the instruction. */
        CHECK(f.n == 6u, "gstack record + load/add/store + pop/ret is six words, got %zu",
              f.n);
        CHECK(f.insns == 2u, "two guest instructions translated, got %u", f.insns);
        CHECK(f.needs_gstack == 1,
              "a stack-slot read-modify-write needs the X14/X15 record");
        /* Found by search, not by index. Where the body starts is a property of the
         * whole translation - which records it needs - and not of this instruction, so
         * indexing from words[0] breaks the first time a prologue is emitted ahead of
         * the body. That is not hypothetical; it is how this test first failed. */
        {
            size_t k, at = (size_t)-1;
            for (k = 0; k + 2u < f.n; k++)
                if (f.words[k] == a64_ldur(16u, 15u, -8)) { at = k; break; }
            CHECK(at != (size_t)-1,
                  "no LDUR X16,[X15,#-8] anywhere in the body: the load is missing or "
                  "used the wrong offset");
            if (at != (size_t)-1) {
                /* The displacement and the immediate, kept apart. If one field held
                 * both, the load would be at offset 1 and the add would be by 8, and
                 * every word would still be a valid encoding. */
                CHECK(f.words[at + 1u] == a64_adds_imm(16u, 16u, 1u),
                      "the arithmetic must use the IMMEDIATE 1, got 0x%08X",
                      f.words[at + 1u]);
                CHECK(f.words[at + 2u] == a64_stur(16u, 15u, -8),
                      "the store must go back to the same slot at -8, got 0x%08X",
                      f.words[at + 2u]);
            }
        }
        /* No sets_flags assertion: tr_func does not expose it, and the observable form
         * of the same fact is pinned above - the arithmetic word is ADD, not ADDS, so
         * nothing downstream can mistake this instruction for a compare. */
    }

    st = tr_translate_function(subq, sizeof(subq), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "sub qword [rbp-8],1 was refused: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        size_t k, at = (size_t)-1;
        for (k = 0; k + 2u < f.n; k++)
            if (f.words[k] == a64_ldur(16u, 15u, -8)) { at = k; break; }
        CHECK(at != (size_t)-1, "sub: no load of the slot was emitted");
        if (at != (size_t)-1) {
            /* sub 1 is planned as the negated effect, so the emitted form is SUB by 1. */
            CHECK(f.words[at + 1u] == a64_subs_imm(16u, 16u, 1u),
                  "sub must emit a subtract of the immediate, got 0x%08X",
                  f.words[at + 1u]);
            CHECK(f.words[at + 2u] == a64_stur(16u, 15u, -8),
                  "sub must write the same slot it read, got 0x%08X", f.words[at + 2u]);
        }
    }

    st = tr_translate_function(cmpq, sizeof(cmpq), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp qword [rbp-8],0 was refused: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        size_t k, at = (size_t)-1, stores = 0;
        CHECK(f.n == 5u, "gstack record + load/compare + pop/ret is five words, got %zu",
              f.n);
        for (k = 0; k < f.n; k++) {
            if (f.words[k] == a64_stur(16u, 15u, -8)) stores++;
            if (k + 1u < f.n && f.words[k] == a64_ldur(16u, 15u, -8) && at == (size_t)-1)
                at = k;
        }
        CHECK(at != (size_t)-1, "cmp: no load of the slot was emitted");
        if (at != (size_t)-1)
            CHECK(f.words[at + 1u] == a64_subs_imm(31u, 16u, 0u),
                  "cmp must emit SUBS against XZR, got 0x%08X", f.words[at + 1u]);
        /* The important negative, and position-independent: a compare that also stored
         * would corrupt a guest slot the instruction is defined to leave alone, and it
         * would still run - the failure would surface later, in whatever read that
         * slot next. */
        CHECK(stores == 0,
              "cmp emitted %zu store(s) to the slot: a compare must write nothing back",
              stores);
    }

    /* The flags have to be usable, which is the only reason to model CMP at all. */
    st = tr_translate_function(cmpjz, sizeof(cmpjz), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "cmp [rbp-8],0 followed by jz was refused: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK)
        CHECK(f.branches >= 1u, "the jz after a memory compare was not counted");

    /* Each of these asks the same question of a different encoding: is the sequence
     * present, in order, anywhere in the body. */
    st = tr_translate_function(addd, sizeof(addd), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_seq3(&f, a64_ldur_w(16u, 15u, -8),
                                      a64_adds_w_imm(16u, 16u, 1u),
                                      a64_stur_w(16u, 15u, -8)),
          "the 32-bit form must use the W encodings throughout, so that the "
          "zero-extension a 32-bit x86-64 write performs is the one AArch64 performs");

    st = tr_translate_function(addsp, sizeof(addsp), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_seq3(&f, a64_ldur(16u, 14u, 0x10),
                                      a64_adds_imm(16u, 16u, 5u),
                                      a64_stur(16u, 14u, 0x10)),
          "an RSP base must read and write X14 at +0x10");

    st = tr_translate_function(imm32, sizeof(imm32), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && has_seq3(&f, a64_ldur(16u, 15u, -8),
                                      a64_adds_imm(16u, 16u, 256u),
                                      a64_stur(16u, 15u, -8)),
          "the imm32 opcode 0x81 must sign-extend and still fit");

    st = tr_translate_function(caller, sizeof(caller), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
          "[rbp+8] is the caller's frame and must be refused as such, got %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");

    st = tr_translate_function(red, sizeof(red), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
          "[rsp-8] is the red zone and must be refused as such, got %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");

    st = tr_translate_function(big, sizeof(big), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_IMM_RANGE,
          "an immediate past the 12-bit field must be refused, not truncated: got %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
}

static void test_nop(void)
{
    /* nop ; ret */
    static const uint8_t plain[]   = { 0x90, 0xC3 };
    /* rex.w nop (xchg rax,rax, a no-op) ; ret */
    static const uint8_t rexw[]    = { 0x48, 0x90, 0xC3 };
    /* rex.b 0x90 is `xchg r8, eax` - a real instruction, not a NOP */
    static const uint8_t rexb[]    = { 0x41, 0x90, 0xC3 };
    /* nop dword [rax], the multi-byte alignment form ; ret */
    static const uint8_t multinop[]= { 0x0F, 0x1F, 0x00, 0xC3 };
    /* jmp +0, landing exactly on a NOP, then ret */
    static const uint8_t to_nop[]  = { 0xEB, 0x00, 0x90, 0xC3 };
    tr_func   f;
    tr_status st;

    printf("nop emits nothing, and rex.b 0x90 is not one\n");

    st = tr_translate_function(plain, sizeof(plain), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "nop;ret was refused: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(f.n == 1u, "a NOP must cost zero words, so nop;ret is one word, got %zu",
              f.n);
        CHECK(f.words[0] == 0xD65F03C0u,
              "the single word must be the RET, got 0x%08X: a NOP that emitted a "
              "placeholder would leave it here", f.words[0]);
    }

    st = tr_translate_function(rexw, sizeof(rexw), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n == 1u,
          "rex.w + 0x90 is xchg rax,rax, a no-op, and must also cost nothing");

    /* The case that would silently delete an operation. 0x41 is REX.B, and REX.B makes
     * 0x90 mean xchg r8, eax: accepting it as a NOP would drop a register exchange and
     * every word would still look correct. */
    st = tr_translate_function(rexb, sizeof(rexb), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED,
          "rex.b + 0x90 is xchg r8,eax and must be refused, not treated as a NOP: "
          "accepting it would delete a register exchange and still look correct");

    st = tr_translate_function(multinop, sizeof(multinop), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK && f.n == 1u,
          "the multi-byte NOP compilers use for alignment must cost nothing too: got "
          "%s with %zu words", tr_status_name(st), f.n);

    /* A branch to a NOP is the reason a NOP is planned rather than dropped from the
     * plan. It has to occupy a position in the layout even though it occupies no words,
     * and that position is the RET's - so the jump must target the RET. */
    st = tr_translate_function(to_nop, sizeof(to_nop), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "jmp to a NOP was refused: %s (%s)", tr_status_name(st),
          f.detail ? f.detail : "?");
    if (st == TR_OK) {
        CHECK(f.n == 2u, "jmp + ret is two words with the NOP between them free, got %zu",
              f.n);
        CHECK(f.words[0] == 0x14000001u,
              "the jump must land on the word after it (B +1 = 0x14000001), got 0x%08X: "
              "a NOP with no layout position would send it somewhere else", f.words[0]);
        CHECK(f.words[1] == 0xD65F03C0u, "and that word must be the RET, got 0x%08X",
              f.words[1]);
    }
}

/* An import cell inside the caller's own image needs no resolver at all. This is the
 * property the 128 refusals on a real bundle were missing: they were refused because
 * no resolver answered, and no resolver answered because the cell was in no import
 * range the loader parses. But the displacement is knowable at the call site - it is
 * the cell's offset from the image base, which is exactly what X19 will hold - and a
 * RIP-relative FF /2 landing inside this module is an import call by construction.
 *
 * It is also the only version of this that is unambiguous. "Which module owns this
 * address" cannot be answered from the address when two modules declare the same
 * preferred image base, because then their guest VA ranges coincide exactly; the
 * caller's own image base has no such problem. */
static void test_import_cell_needs_no_resolver(void)
{
    /* call [rip+0xFFA] ; ret - from IMAGE_BASE+0x1006 that reaches IMAGE_BASE+0x2000 */
    static const uint8_t in_img[] = { 0xFF,0x15, 0xFA,0x0F,0,0, 0xC3 };
    /* call [rip+0x4000] ; ret - from IMAGE_BASE+0x1006 that reaches IMAGE_BASE+0x5006,
     * past the 0x3000-byte image this test supplies. The displacement is written out
     * rather than derived: an earlier version of this control meant to land outside
     * the image and actually landed at RVA 0x2100, comfortably inside it, so the
     * control passed by testing the in-image path twice. */
    static const uint8_t out_img[] = { 0xFF,0x15, 0x00,0x40,0,0, 0xC3 };
    tr_func   f;
    tr_status st;
    size_t    k;
    int       saw_indirect = 0, imm_ok = 0;

    printf("an import cell inside the caller's own image needs no resolver\n");

    st = tr_translate_function_img(in_img, sizeof(in_img), IMAGE_BASE + 0x1000u, 0u,
                                   IMAGE_BASE, 0x3000u, NULL, NULL, &f);
    CHECK(st == TR_OK,
          "a cell inside the caller's image is translatable with no resolver installed, "
          "got %s (%s)", tr_status_name(st), f.detail ? f.detail : "?");
    if (st != TR_OK) return;

    /* The displacement must be the cell's offset from the image base and nothing else:
     * MOVZ X17,#0x2000 / ADD X17,X19,X17 / LDUR X16,[X17] / BLR X16. Decoded rather
     * than compared against a hand-computed word, because the point is the number and
     * not its encoding. */
    for (k = 0; k + 3u <= f.n; k++) {
        if (f.words[k] == 0x8B110271u && f.words[k + 1u] == 0xF8400230u &&
            f.words[k + 2u] == 0xD63F0200u) {
            saw_indirect = 1;
            if (k > 0u && (f.words[k - 1u] & 0xFFE0001Fu) == 0xD2800011u &&
                ((f.words[k - 1u] >> 5) & 0xFFFFu) == 0x2000u)
                imm_ok = 1;
        }
    }
    CHECK(saw_indirect,
          "the cell must be reached through the image base (ADD X17,X19,X17 / "
          "LDUR X16,[X17] / BLR X16), not called directly");
    CHECK(imm_ok, "and the displacement must be the cell's RVA 0x2000");

    /* Control one: without an image base there is nothing to reach the cell through,
     * so this must stay a refusal. Without it, "always emit the indirect form" would
     * pass the checks above and emit a load through a register holding nothing. */
    st = tr_translate_function(in_img, sizeof(in_img), IMAGE_BASE + 0x1000u,
                               NULL, NULL, &f);
    CHECK(st != TR_OK,
          "with no image base supplied the cell is unreachable and must be refused, "
          "got %s", tr_status_name(st));

    /* Control two: a cell outside the image is not the caller's own, so the same
     * reasoning does not apply and the refusal must stand. This is what keeps the
     * in-image case from becoming a blanket rule that loads from anywhere. */
    st = tr_translate_function_img(out_img, sizeof(out_img), IMAGE_BASE + 0x1000u, 0u,
                                   IMAGE_BASE, 0x3000u, NULL, NULL, &f);
    CHECK(st != TR_OK,
          "a cell outside the image must not be reached through the image base, got %s",
          tr_status_name(st));
    CHECK(st == TR_OK || f.iat_va == IMAGE_BASE + 0x5006u,
          "and the refusal must name the cell it could not reach, got 0x%llX",
          (unsigned long long)f.iat_va);
}

static void test_mov_imm_to_stack(void)
{
    /* mov qword [rsp+0x10], 0x1234 ; ret */
    static const uint8_t sto[] = {
        0x48,0xC7,0x44,0x24,0x10, 0x34,0x12,0x00,0x00, 0xC3 };
    /* mov dword [rsp+0x10], -1 ; ret - no REX.W, so a 32-bit store */
    static const uint8_t sto32[] = {
        0xC7,0x44,0x24,0x10, 0xFF,0xFF,0xFF,0xFF, 0xC3 };
    /* mov qword [rsp-8], 1 ; ret - the red zone, unmapped below the arena */
    static const uint8_t red[] = {
        0x48,0xC7,0x44,0x24,0xF8, 0x01,0,0,0, 0xC3 };
    /* mov qword [rbp+8], 1 ; ret - the caller's frame, not laid out here */
    static const uint8_t caller[] = {
        0x48,0xC7,0x45,0x08, 0x01,0,0,0, 0xC3 };
    tr_func   f;
    tr_status st;

    printf("mov imm32 to a memory destination\n");

    st = tr_translate_function(sto, sizeof(sto), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "mov qword [rsp+0x10],imm was refused: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");
    if (st == TR_OK)
        CHECK(f.n >= 2u, "a constant plus a store needs at least two words, got %zu", f.n);

    st = tr_translate_function(sto32, sizeof(sto32), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_OK, "mov dword [rsp+0x10],imm was refused: %s (%s)",
          tr_status_name(st), f.detail ? f.detail : "?");

    st = tr_translate_function(red, sizeof(red), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
          "a negative RSP displacement was not refused as the red zone: %s (%s)",
          tr_status_name(st), tr_reason_name(f.reason));

    st = tr_translate_function(caller, sizeof(caller), IMAGE_BASE, NULL, NULL, &f);
    CHECK(st == TR_UNSUPPORTED && f.reason == TRR_STACK,
          "a non-negative RBP displacement was not refused as the caller's frame: "
          "%s (%s)", tr_status_name(st), tr_reason_name(f.reason));

#if defined(__aarch64__)
    {
        /* sub rsp,0x20 ; mov qword [rsp+0x10],0x1234 ; mov rax,[rsp+0x10] ;
         * add rsp,0x20 ; ret
         *
         * The SUB is not decoration. The arena grows downward from its top, which is
         * the guest's entry RSP, so a positive displacement from an unadjusted RSP
         * addresses memory ABOVE the arena. The real compiler-generated code does the
         * same thing for the same reason: sub $0x38,%rsp, then movq $0,0x20(%rsp),
         * which lands 0x18 below the entry value and inside the frame it just made.
         * Reading the slot back with the register-source load proves the store wrote
         * where the load reads, not merely that neither faulted. */
        static const uint8_t g[] = {
            0x48,0x83,0xEC,0x20,
            0x48,0xC7,0x44,0x24,0x10, 0x34,0x12,0x00,0x00,
            0x48,0x8B,0x44,0x24,0x10,
            0x48,0x83,0xC4,0x20,
            0xC3
        };
        gs_arena a;
        uint64_t r = 0;
        int      sig = 0;

        if (!gs_alloc(64u * 1024u, &a)) {
            CHECK(0, "could not allocate an arena: %s", gs_last_error());
        } else {
            if (run_guest("an immediate stored to a stack slot and read back",
                          g, sizeof(g), &a, 0u, &r, &sig))
                CHECK(sig == 0 && r == 0x1234u,
                      "the immediate store round trip gave 0x%llx with sig=%d, "
                      "expected 0x1234 and no fault",
                      (unsigned long long)r, sig);
            gs_free(&a);
            printf("  EXECUTED ON aarch64: an immediate stored to a guest stack slot "
                   "and read back through the register-source load - the instruction a "
                   "real compiler uses to pass a stack argument\n");
        }
    }
#endif
}

/* Answers for exactly one target: the callee's guest VA, as slot 0 of the table. */
static uint64_t ct_resolve(uint64_t tgt, tr_question q, void *user)
{
    (void)q;
    if (tgt == *(const uint64_t *)user)
        return (uint64_t)(0u * 8u) | TR_GUEST_CALL;
    return 0;
}

/* A guest function calling another guest function.
 *
 * This is the shape 609 refused Luanti functions stop at and, with indirect calls,
 * 46% of every refusal in a real downloaded binary. A direct call's target is a guest
 * address, and the host address of that guest's translated code cannot be known when
 * the caller is translated - the callee may not have been discovered yet. So the caller
 * emits a load from a slot the loader fills in afterwards, which is the same trick the
 * IAT indirection uses and for the same reason: no absolute host address in the words,
 * so the cached caller stays valid whatever order things were translated in and
 * wherever the callee's code ends up.
 *
 * The callee returns 7 and the caller adds 1, so 8 comes back only if the call reached
 * the callee, the callee's RET found the address the caller's BLR put in X30, and the
 * caller's own X30 survived being clobbered by that BLR - which is what needs_frame is
 * for and why the assertion below checks it separately. */
static void test_guest_to_guest_call(void)
{
    /* call rel32 +4 ; add eax,1 ; ret */
    static const uint8_t caller[] = { 0xE8, 0x04,0x00,0x00,0x00, 0x83,0xC0,0x01, 0xC3 };
    /* mov eax,7 ; ret */
    static const uint8_t callee[] = { 0xB8, 0x07,0x00,0x00,0x00, 0xC3 };
    uint64_t   callee_va = IMAGE_BASE + (uint64_t)sizeof(caller);
    tr_func    fc, fg;
    tr_status  st;

    printf("a guest function calling another guest function\n");

    st = tr_translate_function(callee, sizeof(callee), callee_va, NULL, NULL, &fg);
    CHECK(st == TR_OK, "the callee did not translate: %s (%s)",
          tr_status_name(st), fg.detail ? fg.detail : "?");
    if (st != TR_OK) return;

    st = tr_translate_function(caller, sizeof(caller), IMAGE_BASE,
                               ct_resolve, &callee_va, &fc);
    CHECK(st == TR_OK, "call rel32 did not translate given a call-table slot: %s (%s)",
          tr_status_name(st), fc.detail ? fc.detail : "?");
    if (st != TR_OK) return;
    /* BLR clobbers X30, so a function containing one must save it or it cannot return
     * to its own caller. Asserted on its own because getting it wrong still runs: the
     * callee returns correctly and only the caller's return to the harness is lost. */
    CHECK(fc.needs_frame == 1,
          "a guest-to-guest call did not request the X29/X30 record, so the caller "
          "would lose its own return address to the BLR");

    /* With no resolver at all the refusal has to be exactly what it always was. A
     * feature that quietly starts accepting calls it cannot honour is worse than no
     * feature.
     *
     * Into its OWN tr_func, and that is not tidiness. An out parameter is cleared
     * before it is filled, so a refusal leaves n at 0 and words empty. Translating
     * this control into fc - as the first version did - destroyed the caller's body,
     * and the execution block below then appended zero words for it, which put the
     * callee exactly where the trampoline's BL aims. The chain "returned the callee's
     * value instead of the caller's" because the callee was the only thing there and
     * the caller had never been placed. A negative control that writes to the same
     * state the positive case is about to use does not test anything; it corrupts it. */
    {
        tr_func fu;
        st = tr_translate_function(caller, sizeof(caller), IMAGE_BASE, NULL, NULL, &fu);
        CHECK(st == TR_UNSUPPORTED,
              "call rel32 translated with no resolver: a target nobody resolved must "
              "stay refused, not be guessed at");
    }
    /* Guarding the thing the failure above hid. A body of zero words is never a
     * function, and appending one silently places whatever comes next at the entry. */
    CHECK(fc.n > 0, "the caller's body is empty, so there is nothing to execute");

#if defined(__aarch64__)
    {
        gs_arena a;
        uint64_t r = 0;
        int      sig = 0, to = 0, ok;
        uint32_t prog[TRAMP_MAX];
        size_t   n, callee_at, plen = 0;
        void    *page;

        if (!gs_alloc(64u * 1024u, &a)) {
            CHECK(0, "could not allocate an arena: %s", gs_last_error());
            return;
        }
        test_calltab   = (uint64_t)(uintptr_t)calltab_slots;
        calltab_slots[0] = 0;

        /* Caller body first, then the callee body appended after it, so both live in
         * one executable page and the slot can be filled once the page's address is
         * known. That ordering is the point: the caller's words were produced before
         * the callee's address existed. */
        n = build_trampoline(prog, 0u, a.top, 0u, fc.words, fc.n);

        /* X21 is callee-saved and this trampoline is entered from C, so the call-table
         * pointer has to be pushed and popped around the body. Pinned as literals and
         * counted rather than indexed, because the pop's position moves with the number
         * of constant words and a fixed index would fail for a reason that is not a bug.
         * Nothing else can catch this drifting: the pair is only load-bearing on a host
         * whose C caller is holding something in X21 across the call, and no test here
         * can arrange that. */
        {
            size_t k, pushes = 0, pops = 0;
            for (k = 0; k < n; k++) {
                if (prog[k] == 0xF81F0FF5u) pushes++;   /* STR X21,[SP,#-16]! */
                if (prog[k] == 0xF84107F5u) pops++;     /* LDR X21,[SP],#16   */
            }
            CHECK(pushes == 1 && pops == 1,
                  "the trampoline must save and restore X21 exactly once each, found "
                  "%zu push(es) and %zu pop(s): an unpaired one corrupts SP", pushes, pops);
            CHECK(n >= 4u && prog[3] == 0xF81F0FF5u,
                  "the X21 push must come after the three STP records or the pops "
                  "unpair, word 3 is 0x%08X", n >= 4u ? prog[3] : 0u);
        }

        callee_at = n;
        if (callee_at + fg.n > TRAMP_MAX) {
            CHECK(0, "the two bodies do not fit the trampoline window");
            gs_free(&a);
            return;
        }
        memcpy(prog + callee_at, fg.words, fg.n * sizeof fg.words[0]);
        n = callee_at + fg.n;

        page = code_page(prog, n, &plen);
        CHECK(page != NULL, "could not map an executable page");
        if (page) {
            /* Fill the slot now - after translation, after mapping - exactly as a
             * loader fills an IAT. */
            calltab_slots[0] = (uint64_t)(uintptr_t)
                ((uint8_t *)page + callee_at * sizeof(uint32_t));
            fflush(stdout);
            ok = exec_generated((uint64_t (*)(void))page, &r, &to, &sig);
            CHECK(ok && !to && sig == 0,
                  "the guest-to-guest call did not run cleanly (ok=%d to=%d sig=%d)",
                  ok, to, sig);
            CHECK(r == 8u,
                  "the call chain returned %llu, expected 8 (the callee's 7 plus the "
                  "caller's 1): the callee was reached, so the slot and the BLR are "
                  "right, but the caller's instruction after the call did not run",
                  (unsigned long long)r);
            munmap(page, plen); page = NULL;
        }
        gs_free(&a);
        printf("  EXECUTED ON aarch64: a guest function called another guest function "
               "through a slot in the call table, filled in after both were translated\n");
    }
#else
    printf("  SKIP: host is not aarch64, the call chain was translated but not run "
           "(caller %u words, callee %u words)\n", (unsigned)fc.n, (unsigned)fg.n);
#endif
}

int main(void)
{
    printf("=== exe + dll translation, end to end ===\n");
    test_images_are_real();
    test_translation();
    test_function_translation();
    test_unsupported_is_refused();
    test_guest_stack_arena();
    test_guest_stack_translation();
    test_guest_stack_executes();
    test_buffer_cap_is_named();
    test_width32_translation();
    test_width32_executes();
    test_near_jcc_translation();
    test_fail_opcode_is_map_aware();
    test_lea_and_imm64_translation();
    test_image_relative_translation();
    test_image_relative_executes();
    test_lea_and_imm64_executes();
    test_host_abi_bridge();
    test_guest_program_runs();
    test_guest_program_loops();
    test_mov_imm_to_stack();
    test_nop();
    test_grp1_memory();
    test_grp1_flags_translation();
    test_grp1_guest_pointer();
    test_width_conversions();
    test_grp1_flags_execute();
    test_grp1_image_destination();
    test_resolver_tag_mismatch();
    test_import_cell_needs_no_resolver();
    test_guest_to_guest_call();
    test_pipeline();
#if defined(__aarch64__)
    printf("VERDICT arch=aarch64 exe_words=%zu const_ok=%d first=%s/%llu(to=%d,sig=%d) "
           "cached=%s/%llu(to=%d,sig=%d)\n",
           verdict.exe_words, verdict.rebuilt_matches,
           verdict.first_ok ? "ok" : "FAIL",
           (unsigned long long)verdict.first_result, verdict.first_timed_out,
           verdict.first_sig,
           verdict.cached_ok ? "ok" : "FAIL",
           (unsigned long long)verdict.cached_result, verdict.cached_timed_out,
           verdict.cached_sig);
#else
    printf("VERDICT arch=other exe_words=%zu const_ok=%d first=n/a cached=n/a "
           "(translation and cache round trip checked as bytes only)\n",
           verdict.exe_words, verdict.rebuilt_matches);
#endif
    printf("\n%d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
