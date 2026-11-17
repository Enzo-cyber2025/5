/* Diagnostics for large programs: when the recompiled program crashes or the runtime gives
 * up, print which translated functions were running (as addresses in the original
 * executable) and the last Windows API calls. Optional: builds that leave this file out
 * still link, the runtime refers to it weakly. */
#define _GNU_SOURCE
#ifdef __ANDROID__
#include <unwind.h>
/* bionic has no backtrace() before API 33: the unwinder does the same job */
struct bt_state { void **pcs; int n, max; };
static _Unwind_Reason_Code bt_step(struct _Unwind_Context *ctx, void *arg) {
  struct bt_state *s = arg;
  if (s->n >= s->max) return _URC_END_OF_STACK;
  s->pcs[s->n++] = (void *)_Unwind_GetIP(ctx);
  return _URC_NO_REASON;
}
static int backtrace(void **pcs, int max) { struct bt_state s = {pcs, 0, max}; _Unwind_Backtrace(bt_step, &s); return s.n; }
#else
#include <execinfo.h>
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>
#include "rt.h"
#include "rt_host.h"

/* host code address -> the translated function that contains it (the program's, or one of a recompiled library) */
static uint64_t guest_of(void *pc, uint64_t *off) {
  uintptr_t p = (uintptr_t)pc, best = 0, top = 0; uint64_t addr = 0;
  for (unsigned i = 0; i < rt_nfuncs; i++) {
    uintptr_t f = (uintptr_t)rt_funcs[i].fn;
    if (f > top) top = f;
    if (f <= p && f > best) { best = f; addr = rt_funcs[i].addr; }
  }
  if (rt_extra_modules) for (unsigned m = 0; rt_extra_modules[m]; m++) {
    const RtModule *M = rt_extra_modules[m];
    for (unsigned i = 0; i < M->nfuncs; i++) {
      uintptr_t f = (uintptr_t)M->funcs[i].fn;
      if (f > top) top = f;
      if (f <= p && f > best) { best = f; addr = M->funcs[i].addr; }
    }
  }
  if (!best || p - best > (1u << 20)) return 0;
  if (best == top && p - best > 4096) return 0;         /* past the last translated function: runtime code */
  /* The runtime is linked right after the translated code, so an address inside the runtime has the last translated
   * function as its nearest one below. A function of the runtime between the two says which it is. */
  const uintptr_t own[] = { (uintptr_t)rt_fatal, (uintptr_t)rt_call, (uintptr_t)rt_find, (uintptr_t)rt_cpuid, (uintptr_t)rt_guest_call };
  for (unsigned i = 0; i < sizeof own / sizeof own[0]; i++) if (own[i] > best && own[i] <= p) return 0;
  *off = p - best;
  return addr;
}
/* where a host address sits: library and nearest exported name */
#include <dlfcn.h>
static void host_where(const char *what, uintptr_t a) {
  Dl_info di;
  memset(&di, 0, sizeof di);
  if (a && dladdr((void *)a, &di) && di.dli_fname) {
    const char *b = strrchr(di.dli_fname, '/');
    fprintf(stderr, "[host] %s %p: %s+%#lx", what, (void *)a, b ? b + 1 : di.dli_fname, (unsigned long)(a - (uintptr_t)di.dli_fbase));
    if (di.dli_sname) fprintf(stderr, " (%s+%#lx)", di.dli_sname, (unsigned long)(a - (uintptr_t)di.dli_saddr));
    uint64_t off = 0, g = guest_of((void *)a, &off);
    if (g) fprintf(stderr, " = translated function %#llx +%#llx host bytes", (unsigned long long)g, (unsigned long long)off);
    fprintf(stderr, "\n");
  } else fprintf(stderr, "[host] %s %p: not inside a loaded library\n", what, (void *)a);
}

void rt_guest_backtrace(void) {
  void *pcs[400];
  int n = backtrace(pcs, 400), shown = 0;
  uint64_t last = 0;
  fprintf(stderr, "[recomp] call stack, innermost first (addresses in the original executable):\n");
  for (int i = 0; i < n && shown < 40; i++) {
    uint64_t off, g = guest_of(pcs[i], &off);
    if (!g || g == last) continue;
    last = g;
    fprintf(stderr, "[stack] %#llx\n", (unsigned long long)g);
    shown++;
  }
  if (!shown) fprintf(stderr, "[stack] (no translated function on the host stack; %d host frames)\n", n);
}

/* Read memory that may be invalid without faulting. */
static int safe_read(uintptr_t addr, void *out, size_t n) {
  struct iovec l = {out, n}, r = {(void *)addr, n};
  return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
/* Walk the frame-pointer chain from the faulting frame. Unlike the unwinder this cannot
 * fault, and unoptimized builds keep a frame pointer in every function. */
static void frame_walk(uintptr_t pc, uintptr_t fp, uintptr_t lr) {
  uint64_t last = 0, off;
  int shown = 0;
  fprintf(stderr, "[recomp] call stack, innermost first (addresses in the original executable):\n");
  uint64_t g = guest_of((void *)pc, &off);
  if (g) { fprintf(stderr, "[stack] %#llx\n", (unsigned long long)g); last = g; shown++; }
  if (lr && (g = guest_of((void *)lr, &off)) && g != last) { fprintf(stderr, "[stack] %#llx\n", (unsigned long long)g); last = g; shown++; }
  for (int i = 0; i < 4000 && shown < 60 && fp; i++) {
    uintptr_t rec[2];
    if ((fp & 7) || !safe_read(fp, rec, sizeof rec)) break;
    g = guest_of((void *)rec[1], &off);
    if (g && g != last) { fprintf(stderr, "[stack] %#llx\n", (unsigned long long)g); last = g; shown++; }
    if (rec[0] <= fp) break;
    fp = rec[0];
  }
  if (!shown) fprintf(stderr, "[stack] (no translated function found on the stack)\n");
}

/* The program's own view at the moment of the fault: its registers, and the return
 * addresses on its stack (the exact call chain, in addresses of the original executable). */
void rt_guest_state(void) {
  static const char *nm[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
  CPU *c = rt_thread_cpu_peek();
  if (!c) { fprintf(stderr, "[recomp] this thread has no program state\n"); return; }
  for (int i = 0; i < 16; i += 4)
    fprintf(stderr, "[reg] %s=%#llx %s=%#llx %s=%#llx %s=%#llx\n", nm[i], (unsigned long long)c->r[i], nm[i + 1], (unsigned long long)c->r[i + 1],
            nm[i + 2], (unsigned long long)c->r[i + 2], nm[i + 3], (unsigned long long)c->r[i + 3]);
  uint64_t lo = ~0ull, hi = 0;
  for (unsigned i = 0; i < rt_nfuncs; i++) { if (rt_funcs[i].addr < lo) lo = rt_funcs[i].addr; if (rt_funcs[i].addr > hi) hi = rt_funcs[i].addr; }
  int shown = 0;
  for (int i = 0; i < 1500 && shown < 30; i++) {
    uint64_t v;
    if (!safe_read((uintptr_t)(c->r[4] + 8ull * (unsigned)i), &v, 8)) break;
    if (v >= lo && v <= hi + 0x10000) { fprintf(stderr, "[gstack] +%#x %#llx\n", i * 8, (unsigned long long)v); shown++; }
  }
}

static void on_crash(int sig, siginfo_t *si, void *uc_) {
  static volatile int busy;
  if (__sync_lock_test_and_set(&busy, 1)) { for (;;) pause(); }   /* another thread is already reporting */
  ucontext_t *uc = uc_;
  uintptr_t pc = 0, fp = 0, lr = 0;
#if defined(__aarch64__)
  pc = (uintptr_t)uc->uc_mcontext.pc; fp = (uintptr_t)uc->uc_mcontext.regs[29]; lr = (uintptr_t)uc->uc_mcontext.regs[30];
#elif defined(__x86_64__)
  pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP]; fp = (uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
#endif
  uint64_t off = 0, g = guest_of((void *)pc, &off);
  fprintf(stderr, "[recomp] crash: signal %d (%s), bad address %p, in translated function %#llx (+%#llx host bytes)\n",
          sig, sig == SIGSEGV ? "invalid memory access" : sig == SIGBUS ? "bus error" : sig == SIGFPE ? "arithmetic" : sig == SIGILL ? "illegal instruction" : "abort",
          si ? si->si_addr : 0, (unsigned long long)g, (unsigned long long)off);
  fprintf(stderr, "[host] fault code %d (%s)\n", si ? si->si_code : 0, si && si->si_code == SEGV_MAPERR ? "nothing is mapped at that address" : si && si->si_code == SEGV_ACCERR ? "the memory is there but may not be used this way" : "other");
  host_where("pc", pc); host_where("return address", lr);
#if defined(__aarch64__)
  fprintf(stderr, "[host] x0=%#llx x1=%#llx x2=%#llx x3=%#llx x4=%#llx x5=%#llx\n", (unsigned long long)uc->uc_mcontext.regs[0], (unsigned long long)uc->uc_mcontext.regs[1],
          (unsigned long long)uc->uc_mcontext.regs[2], (unsigned long long)uc->uc_mcontext.regs[3], (unsigned long long)uc->uc_mcontext.regs[4], (unsigned long long)uc->uc_mcontext.regs[5]);
#endif
  {
    uint32_t w[5];                                        /* the machine instructions around the fault (host code, 4 bytes each) */
    if (pc > 8 && safe_read(pc - 8, w, sizeof w)) fprintf(stderr, "[host] instructions around pc: %08x %08x >%08x< %08x %08x\n", w[0], w[1], w[2], w[3], w[4]);
    uintptr_t f = fp;
    for (int i = 0; i < 8 && f && !(f & 7); i++) {         /* the host's own call chain, by frame pointer */
      uintptr_t rec[2];
      if (!safe_read(f, rec, sizeof rec)) break;
      host_where("caller", rec[1]);
      if (rec[0] <= f) break;
      f = rec[0];
    }
  }
  rt_api_tail();
  fflush(stderr);
  frame_walk(pc, fp, lr);
  fflush(stderr);
  rt_guest_state();
  fflush(stderr);
  _exit(71);
}

void rt_diag_thread(void) {                      /* crash handlers need their own stack: the fault may be a stack overflow */
  stack_t ss;
  ss.ss_size = 256 * 1024; ss.ss_sp = malloc(ss.ss_size); ss.ss_flags = 0;
  if (ss.ss_sp) sigaltstack(&ss, 0);
}

void rt_diag_install(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = on_crash;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
  for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, 0);
  rt_diag_thread();
}
