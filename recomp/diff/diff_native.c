/* Runs the ORIGINAL x86-64 machine code of each function of a Windows executable, on the processor itself,
 * from generated starting states, and records what each call left behind (see diff_common.h).
 *
 *   diff_native program.exe functions.txt out.vec [seeds [limit]]
 *
 * functions.txt: one hexadecimal function address per line (the recompiler's own list).
 */
#include "diff_host.h"
#include <sys/syscall.h>
#ifndef __x86_64__
#error "the original code can only run on an x86-64 processor"
#endif

/* symbols rt.c expects from generated code; unused here */
const RtFunc rt_funcs[1] = {{0, 0}};
const unsigned rt_nfuncs = 0;
const RtImport rt_imports[1] = {{0, 0, 0, 0}};
const unsigned rt_nimports = 0;
const uint64_t rt_entry = 0, rt_image_base = 0, rt_image_size = 0;
const uint64_t rt_tls_callbacks[1] = {0};

uint64_t d_host_rsp, d_target;
DState d_out;
uint32_t d_guest_mxcsr = 0x1F80, d_host_mxcsr = 0x1F80;
uint16_t d_guest_fcw = 0x027F;                        /* x87 as 64-bit Windows sets it */
/* fxsave image of a floating point unit nobody has used: x87 control word 0x027F, MXCSR 0x1F80, registers empty and zero */
unsigned char d_clean_fx[512] __attribute__((aligned(64))) = {[0] = 0x7F, [1] = 0x02, [24] = 0x80, [25] = 0x1F};
void d_enter(const DState *in, uint64_t fn);
void d_landing(void);
void d_import_entry(void);
__asm__(
    ".text\n"
    ".globl d_enter\n"
    "d_enter:\n"
    "  push %rbx\n  push %rbp\n  push %r12\n  push %r13\n  push %r14\n  push %r15\n"
    "  sub $8, %rsp\n"
    "  mov %rsp, d_host_rsp(%rip)\n"
    "  mov %rsi, d_target(%rip)\n"
    "  fxrstor64 d_clean_fx(%rip)\n"                     /* floating point unit as new: nothing left over from the test before */
    "  pushq $0x202\n  popfq\n"                       /* arithmetic and direction flags clear */
    "  movdqu 128(%rdi), %xmm0\n  movdqu 144(%rdi), %xmm1\n  movdqu 160(%rdi), %xmm2\n  movdqu 176(%rdi), %xmm3\n"
    "  movdqu 192(%rdi), %xmm4\n  movdqu 208(%rdi), %xmm5\n  movdqu 224(%rdi), %xmm6\n  movdqu 240(%rdi), %xmm7\n"
    "  movdqu 256(%rdi), %xmm8\n  movdqu 272(%rdi), %xmm9\n  movdqu 288(%rdi), %xmm10\n  movdqu 304(%rdi), %xmm11\n"
    "  movdqu 320(%rdi), %xmm12\n  movdqu 336(%rdi), %xmm13\n  movdqu 352(%rdi), %xmm14\n  movdqu 368(%rdi), %xmm15\n"
    "  mov 32(%rdi), %rsp\n"
    "  mov 0(%rdi), %rax\n  mov 8(%rdi), %rcx\n  mov 16(%rdi), %rdx\n  mov 24(%rdi), %rbx\n  mov 40(%rdi), %rbp\n  mov 48(%rdi), %rsi\n"
    "  mov 64(%rdi), %r8\n  mov 72(%rdi), %r9\n  mov 80(%rdi), %r10\n  mov 88(%rdi), %r11\n"
    "  mov 96(%rdi), %r12\n  mov 104(%rdi), %r13\n  mov 112(%rdi), %r14\n  mov 120(%rdi), %r15\n"
    "  mov 56(%rdi), %rdi\n"
    "  jmp *d_target(%rip)\n"
    ".globl d_landing\n"
    "d_landing:\n"
    "  mov %rax, d_out+0(%rip)\n  mov %rcx, d_out+8(%rip)\n  mov %rdx, d_out+16(%rip)\n  mov %rbx, d_out+24(%rip)\n"
    "  mov %rsp, d_out+32(%rip)\n  mov %rbp, d_out+40(%rip)\n  mov %rsi, d_out+48(%rip)\n  mov %rdi, d_out+56(%rip)\n"
    "  mov %r8, d_out+64(%rip)\n  mov %r9, d_out+72(%rip)\n  mov %r10, d_out+80(%rip)\n  mov %r11, d_out+88(%rip)\n"
    "  mov %r12, d_out+96(%rip)\n  mov %r13, d_out+104(%rip)\n  mov %r14, d_out+112(%rip)\n  mov %r15, d_out+120(%rip)\n"
    "  movdqu %xmm0, d_out+128(%rip)\n  movdqu %xmm1, d_out+144(%rip)\n  movdqu %xmm2, d_out+160(%rip)\n  movdqu %xmm3, d_out+176(%rip)\n"
    "  movdqu %xmm4, d_out+192(%rip)\n  movdqu %xmm5, d_out+208(%rip)\n  movdqu %xmm6, d_out+224(%rip)\n  movdqu %xmm7, d_out+240(%rip)\n"
    "  movdqu %xmm8, d_out+256(%rip)\n  movdqu %xmm9, d_out+272(%rip)\n  movdqu %xmm10, d_out+288(%rip)\n  movdqu %xmm11, d_out+304(%rip)\n"
    "  movdqu %xmm12, d_out+320(%rip)\n  movdqu %xmm13, d_out+336(%rip)\n  movdqu %xmm14, d_out+352(%rip)\n  movdqu %xmm15, d_out+368(%rip)\n"
    "  mov d_host_rsp(%rip), %rsp\n"
    "  cld\n  fninit\n  ldmxcsr d_host_mxcsr(%rip)\n"
    "  add $8, %rsp\n"
    "  pop %r15\n  pop %r14\n  pop %r13\n  pop %r12\n  pop %rbp\n  pop %rbx\n"
    "  ret\n"
    ".globl d_import_entry\n"                         /* the function called an operating system function: stop there */
    "d_import_entry:\n"
    "  mov d_host_rsp(%rip), %rsp\n"
    "  sub $512, %rsp\n  and $-16, %rsp\n"
    "  cld\n"
    "  call d_import_stop\n"
    "  ud2\n");
void d_import_stop(void) { siglongjmp(g_jmp, 100 + D_IMPORT); }

static void d_execute(uint64_t addr, DState *st) {
  d_enter(st, addr);
  *st = d_out;
}
static int d_outcome_of(int k) {
  __asm__ volatile("fninit");                         /* the function may have left the floating point unit in any state */
  __builtin_ia32_ldmxcsr(0x1F80);
  return k - 100;
}
static uint64_t import_addr(unsigned idx, const char *dll, const char *name) {
  (void)dll; (void)name;
  return RT_IMPORT_BASE + (uint64_t)idx * RT_IMPORT_STEP;
}

static uint64_t *g_funcs;
static uint64_t g_nfuncs;
static unsigned g_seeds = 3;
static DRecord *g_recs;
static void job(uint64_t i) { for (unsigned s = 0; s < g_seeds; s++) d_run_case(g_funcs[i], s, &g_recs[i * g_seeds + s], 0); }
static void lost(uint64_t i) {
  for (unsigned s = 0; s < g_seeds; s++) {
    DRecord *r = &g_recs[i * g_seeds + s];
    memset(r, 0, sizeof *r);
    r->addr = g_funcs[i]; r->seed = s; r->outcome = D_TIMEOUT;         /* not usable: left out of the comparison */
  }
}

int main(int argc, char **argv) {
  if (argc < 4) { fprintf(stderr, "usage: %s program.exe functions.txt out.vec [seeds [limit]]\n", argv[0]); return 64; }
  size_t size;
  unsigned char *pe = d_read_file(argv[1], &size);
  if (argc > 4) g_seeds = (unsigned)atoi(argv[4]);
  uint64_t limit = argc > 5 ? strtoull(argv[5], 0, 10) : 0;
  FILE *f = fopen(argv[2], "r");
  if (!f) { perror(argv[2]); return 66; }
  size_t cap = 1 << 16;
  g_funcs = malloc(cap * 8);
  char line[128];
  while (fgets(line, sizeof line, f)) {
    if (g_nfuncs == cap) g_funcs = realloc(g_funcs, (cap *= 2) * 8);
    uint64_t a = strtoull(line, 0, 16);
    if (a) g_funcs[g_nfuncs++] = a;
  }
  fclose(f);
  if (limit && g_nfuncs > limit) g_nfuncs = limit;

  d_setup(pe, size, 1, import_addr);
  /* the return address handed to every function: a jump to d_landing */
  unsigned char *ret = d_map(D_RET, 0x1000, PROT_READ | PROT_WRITE);
  static const unsigned char jmp_ind[6] = {0xFF, 0x25, 0, 0, 0, 0};
  uint64_t target = (uint64_t)d_landing;
  memcpy(ret, jmp_ind, 6); memcpy(ret + 6, &target, 8);
  mprotect(ret, 0x1000, PROT_READ | PROT_EXEC);
  /* the addresses the import table holds (the same numbers the recompiled program uses): each one stops the test */
  uint64_t nimp = 0x10000, stubs = nimp * RT_IMPORT_STEP;
  unsigned char *imp = d_map(RT_IMPORT_BASE, stubs + 0x1000, PROT_READ | PROT_WRITE);
  target = (uint64_t)d_import_entry;
  memcpy(imp + stubs, &target, 8);
  for (uint64_t i = 0; i < nimp; i++) {
    unsigned char *p = imp + i * RT_IMPORT_STEP;
    int32_t disp = (int32_t)(stubs - (i * RT_IMPORT_STEP + 6));
    p[0] = 0xFF; p[1] = 0x25; memcpy(p + 2, &disp, 4);
  }
  mprotect(imp, stubs + 0x1000, PROT_READ | PROT_EXEC);
  syscall(SYS_arch_prctl, 0x1001 /* ARCH_SET_GS */, D_TEB);
  d_signals();
  g_limit_ms = 20;
  if (d_why_mode()) return 0;
  if (d_dump_mode()) return 0;

  g_recs = d_shared(g_nfuncs * g_seeds * sizeof(DRecord));
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  uint64_t losses = d_run_jobs(g_nfuncs, 64, d_procs(), job, lost);
  clock_gettime(CLOCK_MONOTONIC, &t1);

  DHeader h;
  memset(&h, 0, sizeof h);
  memcpy(h.magic, D_MAGIC, 8);
  h.image_digest = d_hash(size, pe, size & ~7ull);
  h.seeds = g_seeds; h.nfuncs = (uint32_t)g_nfuncs; h.nrecords = g_nfuncs * g_seeds;
  FILE *o = fopen(argv[3], "wb");
  if (!o) { perror(argv[3]); return 73; }
  fwrite(&h, sizeof h, 1, o);
  fwrite(g_recs, sizeof(DRecord), h.nrecords, o);
  fclose(o);
  uint64_t kinds[D_NKINDS] = {0}, fn_ret = 0;
  for (uint64_t i = 0; i < g_nfuncs; i++) {
    int any = 0;
    for (unsigned s = 0; s < g_seeds; s++) { DRecord *r = &g_recs[i * g_seeds + s]; kinds[r->outcome]++; any |= r->outcome == D_OK; }
    fn_ret += (uint64_t)any;
  }
  printf("original code on this x86-64 processor: %llu functions, %u starting states each, %llu calls in %.1f s\n", (unsigned long long)g_nfuncs, g_seeds,
         (unsigned long long)h.nrecords, (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
  for (int k = 0; k < D_NKINDS; k++) if (kinds[k]) printf("  %-40s %llu\n", d_kind_name[k], (unsigned long long)kinds[k]);
  printf("  functions that returned from at least one state: %llu\n  functions that took the test process down: %llu\n", (unsigned long long)fn_ret, (unsigned long long)losses);
  return 0;
}
