/* Runs the RECOMPILED form of each function from the same starting states and compares every bit with what
 * the original machine code left behind (the record written by diff_native; see diff_common.h). Built for
 * the target processor with the generated C linked in.
 *
 *   diff_replay program.exe record.vec [details.txt]
 */
#include "diff_host.h"

extern __thread sigjmp_buf *rt_trap_jmp;
extern __thread int rt_trap_kind;
extern unsigned long rt_env_reads;        /* cpuid / rdtsc executed by recompiled code (rt.c) */
#define INC(x) __atomic_fetch_add(&(x), 1, __ATOMIC_RELAXED)

static void d_execute(uint64_t addr, DState *st) {
  static CPU c;
  memset(&c, 0, sizeof c);
  memcpy(c.r, st->r, sizeof c.r);
  memcpy(c.x, st->x, sizeof st->x);
  c.mxcsr = 0x1F80; c.fcw = 0x027F;
  c.gs_base = D_TEB;
  rt_fn fn = rt_find(addr);
#ifdef RT_HOST_FPFLAGS
  rt_hostfl_set(0);                    /* the original starts every call with the six status bits clear */
#endif
  fn(&c);
  /* The original only counts as returned when its `ret` took the address it was given. Recompiled code returns
   * to its C caller whatever address the `ret` popped, so that is checked here. */
  uint64_t ra;
  memcpy(&ra, (void *)(c.r[4] - 8), 8);
  if (ra != D_RET) siglongjmp(g_jmp, 100 + D_BADCALL);
  memcpy(st->r, c.r, sizeof c.r);
  memcpy(st->x, c.x, sizeof st->x);
}
static int d_outcome_of(int k) {
  if (k >= 100) return k - 100;
  int t = rt_trap_kind;                                /* the runtime stopped the function */
  return t >= 1 && t <= 5 ? D_TRAP : t == 97 ? D_BADCALL : t == 98 ? D_UNTRANSLATED : D_IMPORT;
}
static int bad_call(CPU *c, uint64_t target) { (void)c; (void)target; siglongjmp(g_jmp, 100 + D_BADCALL); return 0; }

typedef struct Stats {
  uint64_t cases, same, differ, stop_agree, stop_differ, skipped, not_function, env, smashed;
  uint64_t fn_tested, fn_same, fn_differ, fn_returned;
  uint64_t pair[D_NKINDS][D_NKINDS];                   /* original outcome x recompiled outcome */
  uint64_t d_gpr, d_xmm, d_mem, d_outcome;             /* what differed, per differing call */
  uint32_t ndetail;
  char detail[400][240];
} Stats;
static Stats *S;
static DRecord *g_recs;
static DHeader g_h;

static void job(uint64_t i) {
  DRecord *base = &g_recs[i * g_h.seeds];
  uint64_t addr = base->addr;
  if (!rt_find(addr)) { INC(S->not_function); return; }
  int tested = 0, bad = 0, returned = 0;
  for (unsigned s = 0; s < g_h.seeds; s++) {
    DRecord *want = &base[s], got;
    if (want->outcome == D_TIMEOUT) { INC(S->skipped); continue; }
    DState st;
    unsigned long env0 = rt_env_reads;
    d_run_case(addr, want->seed, &got, &st);
    char why[160] = "";
    int differs = 0, g = 0, x = 0, m = 0;
    if (want->outcome != D_OK) {                       /* the original did not return: neither may the recompiled code */
      if (got.outcome == D_OK) { differs = 1; snprintf(why, sizeof why, "original: %s; recompiled: returned", d_kind_name[want->outcome]); }
    } else if (got.outcome != D_OK) {
      differs = 1;
      snprintf(why, sizeof why, "original: returned; recompiled: %s", d_kind_name[got.outcome]);
    } else {
      static const char *rn[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
      int n = 0;
      m = got.hmem != want->hmem || got.dirty_pages != want->dirty_pages;
      for (int k = 0; k < 16; k++)
        if (got.gpr[k] != want->gpr[k]) { g++; if (n < 100) n += snprintf(why + n, sizeof why - (size_t)n, "%s=%#llx ", rn[k], (unsigned long long)st.r[k]); }
      for (int k = 0; k < 16; k++)
        if (got.xmm[k] != want->xmm[k]) { x++; if (n < 100) n += snprintf(why + n, sizeof why - (size_t)n, "xmm%d=%016llx:%016llx ", k, (unsigned long long)st.x[k][1], (unsigned long long)st.x[k][0]); }
      if (m && n < 100) {
        if (got.dirty_pages != want->dirty_pages)
          snprintf(why + n, sizeof why - (size_t)n, "memory: pages written %u in the original, %u here%s", want->dirty_pages, got.dirty_pages,
                   got.hmem == want->hmem ? "; contents equal" : "");
        else snprintf(why + n, sizeof why - (size_t)n, "memory contents");
      }
      differs = g || x || m;
    }
    if (differs && rt_env_reads != env0) { INC(S->env); continue; }     /* asked the processor for its identity or clock: not comparable */
    if (differs && want->at_ret && got.outcome == D_OK) { INC(S->smashed); continue; }      /* see diff_common.h: return address overwritten */
    INC(S->cases); tested = 1;
    INC(S->pair[want->outcome][got.outcome]);
    if (want->outcome == D_OK) returned = 1;
    if (!differs) { if (want->outcome == D_OK) INC(S->same); else INC(S->stop_agree); continue; }
    if (want->outcome != D_OK) { INC(S->stop_differ); INC(S->d_outcome); }
    else {
      INC(S->differ);
      if (got.outcome != D_OK) INC(S->d_outcome);
      if (g) INC(S->d_gpr);
      if (x) INC(S->d_xmm);
      if (m) INC(S->d_mem);
    }
    bad = 1;
    uint32_t d = __atomic_fetch_add(&S->ndetail, 1, __ATOMIC_RELAXED);
    if (d < 400) snprintf(S->detail[d], sizeof S->detail[d], "%#llx state %u: %s", (unsigned long long)addr, want->seed, why);
  }
  if (tested) { INC(S->fn_tested); if (bad) INC(S->fn_differ); else INC(S->fn_same); if (returned) INC(S->fn_returned); }
}
static void lost(uint64_t i) { __atomic_fetch_add(&S->skipped, g_h.seeds, __ATOMIC_RELAXED); (void)i; }

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: %s program.exe record.vec [details.txt]\n", argv[0]); return 64; }
  size_t size, vsize;
  unsigned char *pe = d_read_file(argv[1], &size);
  unsigned char *vec = d_read_file(argv[2], &vsize);
  memcpy(&g_h, vec, sizeof g_h);
  if (vsize < sizeof g_h || memcmp(g_h.magic, D_MAGIC, 8) || vsize < sizeof g_h + g_h.nrecords * sizeof(DRecord)) { fprintf(stderr, "not a record file\n"); return 65; }
  if (g_h.image_digest != d_hash(size, pe, size & ~7ull)) { fprintf(stderr, "the record was made from another executable\n"); return 65; }
  g_recs = (DRecord *)(vec + sizeof g_h);
  d_setup(pe, size, 0, 0);
  d_signals();
  static sigjmp_buf *jp = &g_jmp;
  rt_trap_jmp = jp;
  rt_extra_call = bad_call;
  g_limit_ms = 4000;
  if (d_why_mode()) return 0;
  if (d_dump_mode()) return 0;
  S = d_shared(sizeof *S);
  if (!freopen("/dev/null", "w", stderr)) return 70;   /* the runtime reports every stopped function there */
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  uint64_t losses = d_run_jobs(g_h.nfuncs, 64, d_procs(), job, lost);
  clock_gettime(CLOCK_MONOTONIC, &t1);

#if defined(__aarch64__)
  const char *cpu = "ARM64";
#elif defined(__x86_64__)
  const char *cpu = "x86-64";
#else
  const char *cpu = "this";
#endif
  printf("recompiled code on this %s processor against the record of the original: %u functions, %u starting states each, %.1f s\n", cpu, g_h.nfuncs, g_h.seeds,
         (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
  printf("calls compared: %llu\n", (unsigned long long)S->cases);
  printf("  original returned, recompiled returned, every compared bit equal:   %llu\n", (unsigned long long)S->same);
  printf("  original returned, recompiled DIFFERENT:                            %llu\n", (unsigned long long)S->differ);
  printf("  original did not return, recompiled did not return either:          %llu\n", (unsigned long long)S->stop_agree);
  printf("  original did not return, recompiled RETURNED:                       %llu\n", (unsigned long long)S->stop_differ);
  printf("calls left out: %llu (time limit in the original, or the test process died) and %llu that differed after an instruction with no single right answer across processors (cpuid, rdtsc, rcpps/rsqrtps, partial fprem)\n",
         (unsigned long long)S->skipped, (unsigned long long)S->env);
  printf("calls where the function overwrote its own return address: the original died at its `ret`, the recompiled code returned (inherent, see diff_common.h): %llu\n", (unsigned long long)S->smashed);
  printf("functions the recompiler does not list: %llu; test processes lost: %llu\n", (unsigned long long)S->not_function, (unsigned long long)losses);
  printf("functions: %llu tested, %llu returned from at least one state, %llu with every call in agreement, %llu with a difference\n", (unsigned long long)S->fn_tested,
         (unsigned long long)S->fn_returned, (unsigned long long)S->fn_same, (unsigned long long)S->fn_differ);
  if (S->differ + S->stop_differ)
    printf("differences by kind (a call can count in several): outcome %llu, general registers %llu, XMM registers %llu, memory %llu\n", (unsigned long long)S->d_outcome,
           (unsigned long long)S->d_gpr, (unsigned long long)S->d_xmm, (unsigned long long)S->d_mem);
  printf("outcomes, original -> recompiled:\n");
  for (int a = 0; a < D_NKINDS; a++)
    for (int b = 0; b < D_NKINDS; b++)
      if (S->pair[a][b]) printf("  %-38s -> %-38s %llu\n", d_kind_name[a], d_kind_name[b], (unsigned long long)S->pair[a][b]);
  uint32_t nd = S->ndetail < 400 ? S->ndetail : 400;
  FILE *df = argc > 3 ? fopen(argv[3], "w") : 0;
  for (uint32_t i = 0; i < nd; i++) {
    if (df) fprintf(df, "%s\n", S->detail[i]);
    else if (i < 20) printf("  %s\n", S->detail[i]);
  }
  if (df) fclose(df);
  printf("RESULT same=%llu differ=%llu stop_agree=%llu stop_differ=%llu smashed=%llu env=%llu skipped=%llu\n", (unsigned long long)S->same, (unsigned long long)S->differ, (unsigned long long)S->stop_agree,
         (unsigned long long)S->stop_differ, (unsigned long long)S->smashed, (unsigned long long)S->env, (unsigned long long)S->skipped);
  return S->differ + S->stop_differ ? 1 : 0;
}
