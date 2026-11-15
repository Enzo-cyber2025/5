/* Diagnostics for large programs: when the recompiled program crashes or the runtime gives
 * up, print which translated functions were running (as addresses in the original
 * executable) and the last Windows API calls. Optional: builds that leave this file out
 * still link, the runtime refers to it weakly. */
#define _GNU_SOURCE
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
#include "rt.h"
#include "rt_host.h"

/* host code address -> the translated function that contains it */
static uint64_t guest_of(void *pc, uint64_t *off) {
  uintptr_t p = (uintptr_t)pc, best = 0; uint64_t addr = 0;
  for (unsigned i = 0; i < rt_nfuncs; i++) {
    uintptr_t f = (uintptr_t)rt_funcs[i].fn;
    if (f <= p && f > best) { best = f; addr = rt_funcs[i].addr; }
  }
  if (!best || p - best > (1u << 20)) return 0;
  *off = p - best;
  return addr;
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

static void on_crash(int sig, siginfo_t *si, void *uc_) {
  static volatile int busy;
  if (__sync_lock_test_and_set(&busy, 1)) _exit(71);
  ucontext_t *uc = uc_;
  void *pc = 0;
#if defined(__aarch64__)
  pc = (void *)uc->uc_mcontext.pc;
#elif defined(__x86_64__)
  pc = (void *)uc->uc_mcontext.gregs[REG_RIP];
#endif
  uint64_t off = 0, g = guest_of(pc, &off);
  fprintf(stderr, "[recomp] crash: signal %d (%s), bad address %p, in translated function %#llx (+%#llx host bytes)\n",
          sig, sig == SIGSEGV ? "invalid memory access" : sig == SIGBUS ? "bus error" : sig == SIGFPE ? "arithmetic" : sig == SIGILL ? "illegal instruction" : "abort",
          si ? si->si_addr : 0, (unsigned long long)g, (unsigned long long)off);
  rt_guest_backtrace();
  rt_api_tail();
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
