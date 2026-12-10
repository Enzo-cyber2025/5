/* What diff_native.c and diff_replay.c share: the fixed memory, the image with write tracking, the signal
 * handling around one test, and running the tests in child processes (a test that wrecks the process only
 * costs that one function). Each program provides d_execute(). */
#ifndef RECOMP_DIFF_HOST_H
#define RECOMP_DIFF_HOST_H
#define _GNU_SOURCE
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <time.h>
#include <unistd.h>
#include "diff_common.h"
#include "rt_host.h"

#define D_MAXDIRTY 512
static uint64_t g_img_base, g_img_size;
static unsigned char *g_pristine;                      /* the image as it is right after loading */
static struct { uint64_t lo, hi; } g_wr[64];           /* writable sections, whole pages */
static int g_nwr;
static uint64_t g_dirty[D_MAXDIRTY];
static int g_ndirty;
static sigjmp_buf g_jmp;
static volatile int g_in_case;
static int g_limit_ms = 50;

static void d_execute(uint64_t addr, DState *st);      /* runs the function; st holds the registers before and after */

static unsigned char *d_read_file(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) { perror(path); exit(66); }
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  unsigned char *p = malloc((size_t)sz + 16);
  if (fread(p, 1, (size_t)sz, f) != (size_t)sz) exit(66);
  fclose(f);
  *n = (size_t)sz;
  return p;
}
static void *d_map(uint64_t at, uint64_t size, int prot) {
  void *m = mmap((void *)at, size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  if (m == MAP_FAILED || (uint64_t)m != at) { fprintf(stderr, "cannot map %#llx: %s\n", (unsigned long long)at, strerror(errno)); exit(70); }
  return m;
}
/* Maps the test's own memory and the image. exec: the image's code must be executable (native runs only). */
static struct { uint64_t lo, hi; } g_code[64];         /* executable sections */
static int g_ncode;
static int d_code_page(uint64_t a) {
  for (int i = 0; i < g_ncode; i++) if (a >= g_code[i].lo && a < g_code[i].hi) return 1;
  return 0;
}
static void d_setup(const unsigned char *pe, size_t size, int exec, uint64_t (*import_addr)(unsigned, const char *, const char *)) {
  d_map(D_STACK, D_STACK_SZ, PROT_READ | PROT_WRITE);
  for (int i = 0; i < D_NBUF; i++) d_map(D_BUF(i), D_BUF_SZ, PROT_READ | PROT_WRITE);
  d_map(D_TEB, D_TEB_SZ, PROT_READ | PROT_WRITE);
  if (rt_map_image(pe, size, exec, import_addr)) { fprintf(stderr, "cannot load the image\n"); exit(65); }
  uint32_t nt;
  memcpy(&nt, pe + 0x3C, 4);
  uint16_t nsec, optsz;
  memcpy(&nsec, pe + nt + 6, 2); memcpy(&optsz, pe + nt + 20, 2);
  memcpy(&g_img_base, pe + nt + 24 + 24, 8);
  uint32_t isz;
  memcpy(&isz, pe + nt + 24 + 56, 4);
  g_img_size = (isz + 0xFFFFull) & ~0xFFFFull;
  /* same protection on both sides: headers and read-only sections read-only, code read(+execute), writable
   * sections read-only too - the first write to a page is noticed, noted and then allowed */
  mprotect((void *)g_img_base, g_img_size, PROT_READ);
  const unsigned char *sec = pe + nt + 24 + optsz;
  for (unsigned i = 0; i < nsec; i++, sec += 40) {
    uint32_t vsize, va, ch;
    memcpy(&vsize, sec + 8, 4); memcpy(&va, sec + 12, 4); memcpy(&ch, sec + 36, 4);
    uint64_t lo = (g_img_base + va) & ~0xFFFull, hi = (g_img_base + va + vsize + 0xFFF) & ~0xFFFull;
    if (ch & 0x80000000u) { if (g_nwr < 64) { g_wr[g_nwr].lo = lo; g_wr[g_nwr++].hi = hi; } }
    else if (ch & 0x20000000u) {
      if (g_ncode < 64) { g_code[g_ncode].lo = lo; g_code[g_ncode++].hi = hi; }
      if (exec) mprotect((void *)lo, hi - lo, PROT_READ | PROT_EXEC);
    }
  }
  g_pristine = mmap(0, g_img_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  memcpy(g_pristine, (void *)g_img_base, g_img_size);
}
static int d_writable_page(uint64_t a) {
  for (int i = 0; i < g_nwr; i++) if (a >= g_wr[i].lo && a < g_wr[i].hi) return 1;
  return 0;
}
static uint64_t g_sig_addr, g_sig_pc;                  /* of the signal that ended the last test */
static int g_sig_no;
static void d_on_signal(int sig, siginfo_t *si, void *uc) {
  g_sig_addr = (uint64_t)si->si_addr; g_sig_no = sig;
#if defined(__x86_64__)
  g_sig_pc = (uint64_t)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
  g_sig_pc = (uint64_t)((ucontext_t *)uc)->uc_mcontext.pc;
#else
  (void)uc;
#endif
  if (!g_in_case) { signal(sig, SIG_DFL); raise(sig); return; }
  if (sig == SIGSEGV) {
    uint64_t a = (uint64_t)si->si_addr & ~0xFFFull;
    if (d_writable_page(a)) {
      int seen = 0;
      for (int i = 0; i < g_ndirty; i++) if (g_dirty[i] == a) seen = 1;
      if (!seen) {
        if (g_ndirty >= D_MAXDIRTY) siglongjmp(g_jmp, 100 + D_TOOMUCH);
        g_dirty[g_ndirty++] = a;
        mprotect((void *)a, 0x1000, PROT_READ | PROT_WRITE);
        return;                                        /* the write is tried again and goes through */
      }
    }
    siglongjmp(g_jmp, 100 + D_FAULT);
  }
  siglongjmp(g_jmp, 100 + (sig == SIGBUS ? D_FAULT : sig == SIGALRM ? D_TIMEOUT : D_TRAP));
}
static void d_signals(void) {
  static char alt[1 << 16];
  stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
  sigaltstack(&ss, 0);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = d_on_signal;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
  int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGALRM};
  for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, 0);
}
static void d_timer(int ms) {
  struct itimerval it = {{0, 0}, {ms / 1000, (ms % 1000) * 1000}};
  setitimer(ITIMER_REAL, &it, 0);
}
static int d_cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static FILE *g_dump;
static void d_dump_mem(uint64_t at, uint64_t n) {
  for (uint64_t i = 0; i < n; i += 8) { uint64_t w; memcpy(&w, (void *)(at + i), 8); fprintf(g_dump, "%llx %016llx\n", (unsigned long long)(at + i), (unsigned long long)w); }
}
/* translate what sigsetjmp gave back into an outcome; each program adds its own cases */
static int d_outcome_of(int k);

/* One test: fills rec (and, when st_out is given, the final registers). */
static void d_run_case(uint64_t addr, uint32_t seed, DRecord *rec, DState *st_out) {
  static DState st;                                   /* not on the stack: survives the jump back */
  static volatile int outcome;
  d_make_input(addr, seed, &st);
  g_ndirty = 0;
  outcome = D_OK;
  int k = sigsetjmp(g_jmp, 1);
  if (!k) { g_in_case = 1; d_timer(g_limit_ms); d_execute(addr, &st); }
  else outcome = d_outcome_of(k);
  d_timer(0);
  g_in_case = 0;
  memset(rec, 0, sizeof *rec);
  rec->addr = addr; rec->seed = seed; rec->outcome = (uint8_t)outcome; rec->dirty_pages = (uint32_t)g_ndirty;
  if (outcome == D_FAULT && g_sig_pc >= g_img_base && g_sig_pc < g_img_base + g_img_size && d_code_page(g_sig_pc)) {
    unsigned char op = *(const unsigned char *)g_sig_pc;
    rec->at_ret = op == 0xC3 || op == 0xC2;
  }
  if (outcome == D_OK) {
    for (int i = 0; i < 16; i++) { rec->gpr[i] = d_fold(st.r[i]); rec->xmm[i] = d_fold(d_mix(st.x[i][0], st.x[i][1])); }
    uint64_t h = d_hash_memory();
    qsort(g_dirty, (size_t)g_ndirty, 8, d_cmp_u64);
    for (int i = 0; i < g_ndirty; i++) {
      if (!memcmp((void *)g_dirty[i], g_pristine + (g_dirty[i] - g_img_base), 0x1000)) continue;     /* written with the same bytes */
      h = d_hash(d_mix(h, g_dirty[i]), (void *)g_dirty[i], 0x1000);
    }
    rec->hmem = h;
    if (st_out) *st_out = st;
  }
  if (g_dump) {                                        /* DIFF_DUMP=address:state:file writes everything that is compared */
    fprintf(g_dump, "outcome %d (%s)", outcome, d_kind_name[outcome]);
    if (outcome != D_OK) fprintf(g_dump, " signal %d at pc %#llx, address %#llx", g_sig_no, (unsigned long long)g_sig_pc, (unsigned long long)g_sig_addr);
    fprintf(g_dump, "\n");
    for (int i = 0; i < 16; i++) fprintf(g_dump, "r%d %016llx\n", i, (unsigned long long)st.r[i]);
    for (int i = 0; i < 16; i++) fprintf(g_dump, "xmm%d %016llx %016llx\n", i, (unsigned long long)st.x[i][1], (unsigned long long)st.x[i][0]);
    for (int i = 0; i < D_NBUF; i++) d_dump_mem(D_BUF(i), D_BUF_SZ);
    d_dump_mem(D_TEB, D_TEB_SZ);
    d_dump_mem(D_ENTRY_RSP + 8, D_STACK + D_STACK_SZ - (D_ENTRY_RSP + 8));
    for (int i = 0; i < g_ndirty; i++) d_dump_mem(g_dirty[i], 0x1000);
    fflush(g_dump);
  }
  for (int i = 0; i < g_ndirty; i++) {
    memcpy((void *)g_dirty[i], g_pristine + (g_dirty[i] - g_img_base), 0x1000);
    mprotect((void *)g_dirty[i], 0x1000, PROT_READ);
  }
}
/* DIFF_WHY=file: for each line "0x<address> state <n>..." of that file (a differences list), run that one test
 * and print how it ended and, when it did not return, at which instruction. Returns 1 when done. */
static int d_why_mode(void) {
  const char *e = getenv("DIFF_WHY");
  if (!e) return 0;
  FILE *f = fopen(e, "r");
  if (!f) { perror(e); exit(66); }
  char line[512];
  int n = 0;
  while (fgets(line, sizeof line, f) && n < 400) {
    unsigned long long addr; unsigned seed;
    if (sscanf(line, "%llx state %u", &addr, &seed) != 2) continue;
    n++;
    fflush(stdout);
    pid_t pid = fork();
    if (!pid) {
      DRecord r;
      g_sig_pc = g_sig_addr = 0; g_sig_no = 0;
      d_run_case(addr, seed, &r, 0);
      printf("%#llx state %u: %s", addr, seed, d_kind_name[r.outcome]);
      if (r.outcome != D_OK) printf("; signal %d at pc %#llx, memory address %#llx", g_sig_no, (unsigned long long)g_sig_pc, (unsigned long long)g_sig_addr);
      printf("\n");
      fflush(stdout);
      _exit(0);
    }
    int st;
    waitpid(pid, &st, 0);
    if (!WIFEXITED(st)) printf("%#llx state %u: the test process died\n", addr, seed);
  }
  fclose(f);
  return 1;
}
/* DIFF_DUMP=address:state:file -> run only that test and write its full result there. Returns 1 when done. */
static int d_dump_mode(void) {
  const char *e = getenv("DIFF_DUMP");
  if (!e) return 0;
  unsigned long long addr; unsigned seed; char path[512];
  if (sscanf(e, "%llx:%u:%511s", &addr, &seed, path) != 3) { fprintf(stderr, "DIFF_DUMP=address:state:file\n"); exit(64); }
  g_dump = fopen(path, "w");
  if (!g_dump) { perror(path); exit(73); }
  DRecord r;
  d_run_case(addr, seed, &r, 0);
  fclose(g_dump);
  return 1;
}

/* ---- running a list of jobs in child processes ---- */
#define D_MAXPROC 16
typedef struct DSlot { volatile uint64_t cur, beat; } DSlot;
static DSlot *g_slots;
static void *d_shared(size_t n) {
  void *p = mmap(0, n ? n : 1, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) { perror("mmap"); exit(70); }
  return p;
}
/* job(i) runs in a child process, `procs` of them at a time; when a child dies or hangs in job i, lost(i)
 * runs in the parent and the rest of that child's jobs are handed to a new child. Returns the jobs lost. */
static uint64_t d_run_jobs(uint64_t n, unsigned batch, unsigned procs, void (*job)(uint64_t), void (*lost)(uint64_t)) {
  uint64_t next = 0, losses = 0;
  struct { pid_t pid; uint64_t end, beat; struct timespec t0; } ch[D_MAXPROC];
  struct { uint64_t lo, hi; } redo[D_MAXPROC * 2];
  int nredo = 0, running = 0;
  if (procs < 1) procs = 1;
  if (procs > D_MAXPROC) procs = D_MAXPROC;
  memset(ch, 0, sizeof ch);
  g_slots = d_shared(sizeof(DSlot) * D_MAXPROC);
  fflush(stdout);
  for (;;) {
    for (unsigned k = 0; k < procs; k++) {
      if (ch[k].pid) continue;
      uint64_t lo, hi;
      if (nredo) { nredo--; lo = redo[nredo].lo; hi = redo[nredo].hi; }
      else if (next < n) { lo = next; hi = next + batch < n ? next + batch : n; next = hi; }
      else continue;
      g_slots[k].cur = lo; g_slots[k].beat = 0;
      pid_t pid = fork();
      if (pid < 0) { perror("fork"); exit(70); }
      if (!pid) {
        for (uint64_t j = lo; j < hi; j++) { g_slots[k].cur = j; g_slots[k].beat++; job(j); }
        g_slots[k].cur = hi;
        _exit(0);
      }
      ch[k].pid = pid; ch[k].end = hi; ch[k].beat = 0;
      clock_gettime(CLOCK_MONOTONIC, &ch[k].t0);
      running++;
    }
    if (!running) break;
    usleep(500);
    for (unsigned k = 0; k < procs; k++) {
      if (!ch[k].pid) continue;
      int status = 0, dead = waitpid(ch[k].pid, &status, WNOHANG) == ch[k].pid, ok = 0;
      if (dead) ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
      else {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (g_slots[k].beat != ch[k].beat) { ch[k].beat = g_slots[k].beat; ch[k].t0 = t; continue; }
        if (t.tv_sec - ch[k].t0.tv_sec <= 60) continue;
        kill(ch[k].pid, SIGKILL);
        waitpid(ch[k].pid, &status, 0);
      }
      if (!ok) {
        uint64_t j = g_slots[k].cur;
        if (j < ch[k].end) {
          lost(j); losses++;
          if (j + 1 < ch[k].end) { redo[nredo].lo = j + 1; redo[nredo].hi = ch[k].end; nredo++; }
        }
      }
      ch[k].pid = 0; running--;
    }
  }
  return losses;
}
static unsigned d_procs(void) {
  const char *e = getenv("DIFF_PROCS");
  long n = e ? atol(e) : sysconf(_SC_NPROCESSORS_ONLN);
  return n < 1 ? 1 : (unsigned)n;
}
#endif
