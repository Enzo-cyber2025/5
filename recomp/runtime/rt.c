/* Core runtime for recompiled Windows x86-64 programs: PE mapping, dispatch, traps, threads. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "rt_host.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

__thread sigjmp_buf *rt_trap_jmp;
__thread int rt_trap_kind;
__thread uint64_t rt_trap_addr;

static rt_out_fn g_out;
static void *g_out_ctx;
static const char *g_cmdline = "program.exe";
static uint64_t g_map_base, g_map_size;
static const unsigned char *g_pe;
static jmp_buf g_exit_jmp;
static pthread_t g_main_thread;
static volatile uint32_t g_exit_code;
static uint64_t g_tls_start, g_tls_end, g_tls_index_va;

static uint16_t rd16(const unsigned char *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const unsigned char *p) { uint64_t v; memcpy(&v, p, 8); return v; }

void rt_api_tail(void);
void rt_guest_backtrace(void) __attribute__((weak));   /* rt_diag.c, optional */
void rt_guest_state(void) __attribute__((weak));
void rt_diag_thread(void) __attribute__((weak));
void rt_fatal(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n < 0) n = 0;
  if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
  fprintf(stderr, "[recomp] fatal: %s\n", buf);
  if (rt_guest_backtrace) rt_guest_backtrace();
  if (rt_guest_state) rt_guest_state();
  rt_api_tail();
  if (g_out) {
    static const char pfx[] = "\n[recomp] fatal: ";
    g_out(g_out_ctx, pfx, sizeof pfx - 1);
    g_out(g_out_ctx, buf, (size_t)n);
    g_out(g_out_ctx, "\n", 1);
  }
  if (rt_trap_jmp) { rt_trap_kind = 99; siglongjmp(*rt_trap_jmp, 1); }
  if (pthread_equal(pthread_self(), g_main_thread)) { g_exit_code = 0xC0000005u; longjmp(g_exit_jmp, 1); }
  _exit(70);
}

void rt_output(const void *data, size_t n) {
  if (g_out) g_out(g_out_ctx, data, n);
  else fwrite(data, 1, n, stdout);
}
const char *rt_cmdline(void) { return g_cmdline; }

void rt_exit_process(uint32_t code) {
  g_exit_code = code;
  if (pthread_equal(pthread_self(), g_main_thread)) longjmp(g_exit_jmp, 1);
  rt_fatal("ExitProcess called from a secondary thread (not supported yet)");
}

void rt_trap(CPU *c, uint64_t addr, int kind) {
  (void)c;
  if (rt_trap_jmp) { rt_trap_kind = kind; rt_trap_addr = addr; siglongjmp(*rt_trap_jmp, 1); }
  static const char *names[] = {"?", "divide error", "int3", "ud2", "hlt", "int"};
  rt_fatal("trap at %#llx: %s", (unsigned long long)addr, names[kind >= 0 && kind < 6 ? kind : 0]);
}
void rt_unsupported(CPU *c, uint64_t addr, const char *what) {
  (void)c;
  if (rt_trap_jmp) { rt_trap_kind = 98; rt_trap_addr = addr; siglongjmp(*rt_trap_jmp, 1); }
  rt_fatal("instruction not translated yet at %#llx: %s", (unsigned long long)addr, what);
}
void rt_bad_jump(CPU *c, uint64_t addr, uint64_t target) {
  (void)c;
  if (rt_trap_jmp) { rt_trap_kind = 97; rt_trap_addr = addr; siglongjmp(*rt_trap_jmp, 1); }
  rt_fatal("jump from %#llx to unknown target %#llx", (unsigned long long)addr, (unsigned long long)target);
}

/* How often the program asked the processor who it is or what time it is: answers that differ from machine
 * to machine by nature (the comparison with the original code leaves such calls out). */
unsigned long rt_env_reads;
void rt_cpuid(CPU *c) {
  rt_env_reads++;
  uint32_t leaf = (uint32_t)c->r[RAX];
  uint32_t a = 0, b = 0, cx = 0, d = 0;
  if (leaf == 0) { a = 1; b = 0x756E6547; d = 0x49656E69; cx = 0x6C65746E; }           /* GenuineIntel */
  else if (leaf == 1) {
    a = 0x000306A9;
    b = 0x00010800;
    d = (1u << 0) | (1u << 4) | (1u << 8) | (1u << 15) | (1u << 19) | (1u << 24) | (1u << 25) | (1u << 26);  /* fpu tsc cx8 cmov clfsh fxsr sse sse2 */
    cx = 0;                                                                              /* no sse3+/avx: only what is translated */
  } else if (leaf == 0x80000000u) { a = 0x80000001u; }
  else if (leaf == 0x80000001u) { d = (1u << 29) | (1u << 20) | (1u << 11); cx = 1; }    /* lm nx syscall lahf */
  c->r[RAX] = a; c->r[RBX] = b; c->r[RCX] = cx; c->r[RDX] = d;
}
uint64_t rt_rdtsc(void) {
  rt_env_reads++;
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 3000000000ull + (uint64_t)ts.tv_nsec * 3;
}

/* ---- libraries recompiled next to the program ---- */
static const RtModule *g_mod[RT_MAX_MODS];        /* by module number; 0 is the program itself and stays empty */
static rt_fn *g_bound[RT_MAX_MODS];               /* per module: imports that a recompiled library provides */
static struct { uint64_t map, map_size, tls_start, tls_end; } g_modmap[RT_MAX_MODS];
static void mods_init(void) {
  static int done;
  if (done) return;
  done = 1;
  if (!rt_extra_modules) return;
  const char *off = getenv("RECOMP_NO_LIBS");               /* 1: run without the recompiled libraries (their functions then answer "not there") */
  if (off && *off && strcmp(off, "0")) { fprintf(stderr, "[recomp] recompiled libraries are linked in but switched off (RECOMP_NO_LIBS)\n"); return; }
  for (unsigned i = 0; rt_extra_modules[i]; i++) {
    const RtModule *M = rt_extra_modules[i];
    if (M->index && M->index < RT_MAX_MODS) g_mod[M->index] = M;
  }
}
static rt_fn mod_fn(const RtModule *M, uint64_t addr) {
  unsigned lo = 0, hi = M->nfuncs;
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    if (M->funcs[mid].addr < addr) lo = mid + 1; else hi = mid;
  }
  return lo < M->nfuncs && M->funcs[lo].addr == addr ? M->funcs[lo].fn : 0;
}
static rt_fn mod_find(uint64_t addr) {
  for (unsigned m = 1; m < RT_MAX_MODS; m++)
    if (g_mod[m] && addr - g_mod[m]->base < g_mod[m]->size) return mod_fn(g_mod[m], addr);
  return 0;
}
static int same_dll(const char *a, const char *b) {         /* "FMOD.dll" and "fmod" name the same library */
  for (;; a++, b++) {
    int x = *a | 0x20, y = *b | 0x20;
    int ea = !*a || !strcasecmp(a, ".dll"), eb = !*b || !strcasecmp(b, ".dll");
    if (ea || eb) return ea && eb;
    if (x != y) return 0;
  }
}
static const RtModule *mod_named(const char *dll) {
  mods_init();
  for (unsigned m = 1; m < RT_MAX_MODS; m++) if (g_mod[m] && same_dll(g_mod[m]->name, dll)) return g_mod[m];
  return 0;
}
uint64_t rt_module_export(const char *dll, const char *name) {
  const RtModule *M = mod_named(dll);
  if (!M) return 0;
  for (unsigned i = 0; i < M->nexports; i++) if (!strcmp(M->exports[i].name, name)) return M->exports[i].addr;
  return 0;
}
uint64_t rt_module_base(const char *dll) { const RtModule *M = mod_named(dll); return M ? M->base : 0; }
uint64_t rt_module_export_at(uint64_t base, const char *name) {   /* GetProcAddress on the handle of a recompiled library */
  mods_init();
  for (unsigned m = 1; m < RT_MAX_MODS; m++) {
    if (!g_mod[m] || g_mod[m]->base != base) continue;
    for (unsigned i = 0; i < g_mod[m]->nexports; i++) if (!strcmp(g_mod[m]->exports[i].name, name)) return g_mod[m]->exports[i].addr;
  }
  return 0;
}
static const RtImport *imp_at(unsigned idx) {
  unsigned m = idx >> 16, i = idx & 0xFFFF;
  if (!m) return i < rt_nimports ? &rt_imports[i] : 0;
  return m < RT_MAX_MODS && g_mod[m] && i < g_mod[m]->nimports ? &g_mod[m]->imports[i] : 0;
}
/* Which imports, of the program and of each library, are functions of a recompiled library? Those calls go
 * straight to the recompiled function. */
static void mods_bind(void) {
  unsigned bound = 0, unbound = 0;
  for (unsigned m = 0; m < RT_MAX_MODS; m++) {
    if (m && !g_mod[m]) continue;
    const RtImport *imps = m ? g_mod[m]->imports : rt_imports;
    unsigned n = m ? g_mod[m]->nimports : rt_nimports;
    free(g_bound[m]);
    g_bound[m] = calloc(n + 1, sizeof(rt_fn));
    for (unsigned i = 0; i < n; i++) {
      const RtModule *T = mod_named(imps[i].dll);
      if (!T) continue;
      uint64_t a = rt_module_export(imps[i].dll, imps[i].name);
      rt_fn fn = a ? mod_fn(T, a) : 0;
      if (fn) { g_bound[m][i] = fn; bound++; }
      else { unbound++; fprintf(stderr, "[recomp] %s does not export %s (asked by %s)\n", T->name, imps[i].name, m ? g_mod[m]->name : "the program"); }
    }
  }
  if (bound || unbound) fprintf(stderr, "[recomp] calls into recompiled libraries: %u functions bound, %u not found\n", bound, unbound);
}

/* ---- function lookup ----
 * Indirect calls come here from every thread of the program. The cache holds one word per slot (a pointer to a whole
 * table entry), read and written with a single load or store. An earlier version kept the address and the function
 * in two separate fields: a thread could then see the address written by one thread next to the function written by
 * another, and call the wrong function. */
#define FCACHE 65536                 /* slots; the game has about 100,000 functions, a few thousand of them reached through pointers */
static const RtFunc *g_fcache[FCACHE];
static const RtFunc *func_entry(const RtFunc *tab, unsigned n, uint64_t addr) {
  unsigned lo = 0, hi = n;
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    if (tab[mid].addr < addr) lo = mid + 1; else hi = mid;
  }
  return lo < n && tab[lo].addr == addr ? &tab[lo] : 0;
}
rt_fn rt_find(uint64_t addr) {
  unsigned h = (unsigned)((addr * 0x9E3779B97F4A7C15ull) >> 40) & (FCACHE - 1);
  const RtFunc *e = __atomic_load_n(&g_fcache[h], __ATOMIC_ACQUIRE);
  if (e && e->addr == addr) return e->fn;
  e = func_entry(rt_funcs, rt_nfuncs, addr);
  for (unsigned m = 1; !e && m < RT_MAX_MODS; m++)
    if (g_mod[m] && addr - g_mod[m]->base < g_mod[m]->size) e = func_entry(g_mod[m]->funcs, g_mod[m]->nfuncs, addr);
  if (!e || !e->fn) return 0;
  __atomic_store_n(&g_fcache[h], e, __ATOMIC_RELEASE);
  return e->fn;
}

void *rt_host_window;
const char *rt_host_file_dir = ".";

/* ---- Windows API dispatch ---- */
static int g_trace = -1, g_tolerant = -1;
#define API_RING 256
static unsigned g_ring[API_RING];
static unsigned long long g_api_calls;
static unsigned char *g_missing_seen[RT_MAX_MODS];
uint64_t (*rt_missing_ret)(const char *dll, const char *name);   /* optional: what a missing function answers in tolerant mode */
int (*rt_extra_call)(CPU *c, uint64_t target);   /* optional: addresses handed out by GetProcAddress */
void (*rt_gl_note)(CPU *c, const char *name, uint64_t return_address);   /* optional: told about every OpenGL function the program calls, and from where (win32_ext.c, RECOMP_GL_MAP) */

void rt_api_tail(void) {
  if (!g_api_calls) return;
  unsigned long long n = g_api_calls, k = n < API_RING ? n : API_RING;
  fprintf(stderr, "[recomp] Windows API calls so far: %llu. Last %llu:\n", n, k);
  for (unsigned long long i = n - k; i < n; i++) {
    unsigned idx = g_ring[i % API_RING];
    const RtImport *im = imp_at(idx);
    if (im) fprintf(stderr, "[tail] %s!%s\n", im->dll, im->name);
  }
}

/* Where the time of a thread goes (RECOMP_PROFILE=1): [0] inside the graphics functions (opengl32, gdi32: the
 * OpenGL driver and everything under it), [1] inside the other Windows functions (waiting included), measured
 * around each call the program makes out of its own code. What is left of the wall time is the program's own
 * translated code. Read and cleared by the frame report in gl_host.c. */
int rt_prof_on = -1;
__thread uint64_t rt_prof_ns[2];
__thread unsigned long rt_prof_calls[2];
static __thread int t_prof_depth;
static void prof_call(CPU *c, const RtImport *im, rt_fn fn) {
  int cls = !(strncasecmp(im->dll, "opengl32", 8) == 0 || strncasecmp(im->dll, "gdi32", 5) == 0);
  struct timespec a, b;
  if (t_prof_depth++) { fn(c); t_prof_depth--; return; }          /* a call made from inside another one is already counted */
  clock_gettime(CLOCK_MONOTONIC, &a);
  fn(c);
  clock_gettime(CLOCK_MONOTONIC, &b);
  t_prof_depth--;
  rt_prof_ns[cls] += (uint64_t)((int64_t)(b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec));
  rt_prof_calls[cls]++;
}

void rt_import_call(CPU *c, unsigned idx) {
  unsigned m = idx >> 16, i = idx & 0xFFFF;
  if (g_bound[m] && g_bound[m][i]) { g_bound[m][i](c); return; }      /* a function of a recompiled library */
  const RtImport *im = imp_at(idx);
  if (!im) rt_fatal("call to an import that does not exist: module %u, number %u", m, i);
  rt_fn fn = im->fn;
  g_ring[g_api_calls++ % API_RING] = idx;       /* racy across threads, only a diagnostic */
  if (g_trace) {                                   /* RECOMP_TRACE_IMPORTS=N logs the first N API calls */
    if (g_trace < 0) { const char *e = getenv("RECOMP_TRACE_IMPORTS"); g_trace = e ? atoi(e) : 0; }
    if (g_trace > 0) { g_trace--; fprintf(stderr, "[api] %s!%s%s\n", im->dll, im->name, fn ? "" : "  <- not implemented"); }
  }
  if (!fn) {
    if (g_tolerant < 0) g_tolerant = getenv("RECOMP_TOLERANT") != 0;
    if (!g_tolerant) rt_fatal("Windows API not implemented yet: %s!%s", im->dll, im->name);
    /* discovery mode: report each missing function once, answer 0 and keep going */
    if (!g_missing_seen[m]) g_missing_seen[m] = calloc((m ? g_mod[m]->nimports : rt_nimports) + 1, 1);
    if (!g_missing_seen[m][i]) {
      g_missing_seen[m][i] = 1;
      fprintf(stderr, "[missing] %s!%s (called from %#llx%s%s)\n", im->dll, im->name, (unsigned long long)LD64(c->r[RSP]), m ? ", in " : "", m ? g_mod[m]->name : "");
    }
    c->r[RAX] = rt_missing_ret ? rt_missing_ret(im->dll, im->name) : 0;
    c->r[RSP] += 8;
    return;
  }
  if (rt_gl_note && (im->dll[0] | 32) == 'o' && !strncasecmp(im->dll, "opengl32", 8)) rt_gl_note(c, im->name, LD64(c->r[RSP]));
  if (rt_prof_on) {
    if (rt_prof_on < 0) rt_prof_on = getenv("RECOMP_PROFILE") != 0;
    if (rt_prof_on) { prof_call(c, im, fn); return; }
  }
  fn(c);
}

_Static_assert(sizeof(struct RtFuncEnt) == sizeof(RtFunc) && __builtin_offsetof(struct RtFuncEnt, fn) == __builtin_offsetof(RtFunc, fn), "RtFuncEnt is RtFunc");
static const RtFunc *find_entry(uint64_t addr) {
  const RtFunc *e = func_entry(rt_funcs, rt_nfuncs, addr);
  for (unsigned m = 1; !e && m < RT_MAX_MODS; m++)
    if (g_mod[m] && addr - g_mod[m]->base < g_mod[m]->size) e = func_entry(g_mod[m]->funcs, g_mod[m]->nfuncs, addr);
  return e && e->fn ? e : 0;
}
void rt_call_miss(CPU *c, uint64_t target, const struct RtFuncEnt **site) {
  uint64_t k = target - RT_IMPORT_BASE;
  if (!(k < ((uint64_t)RT_MAX_MODS << 16) * RT_IMPORT_STEP && imp_at((unsigned)(k / RT_IMPORT_STEP)))) {
    unsigned h = (unsigned)((target * 0x9E3779B97F4A7C15ull) >> 40) & (FCACHE - 1);
    const RtFunc *e = __atomic_load_n(&g_fcache[h], __ATOMIC_ACQUIRE);
    if (!e || e->addr != target) {
      e = find_entry(target);
      if (e) __atomic_store_n(&g_fcache[h], e, __ATOMIC_RELEASE);
    }
    if (e) { __atomic_store_n(site, (const struct RtFuncEnt *)e, __ATOMIC_RELEASE); e->fn(c); return; }
  }
  rt_call(c, target);
}

void rt_local_check(CPU *c, uint64_t fn, int same) {
  (void)c;
  if (!same) rt_fatal("register check: in function %#llx a register kept in a local variable was changed and not written back", (unsigned long long)fn);
}

void rt_call(CPU *c, uint64_t target) {
  uint64_t k = target - RT_IMPORT_BASE;
  if (k < ((uint64_t)RT_MAX_MODS << 16) * RT_IMPORT_STEP && imp_at((unsigned)(k / RT_IMPORT_STEP))) { rt_import_call(c, (unsigned)(k / RT_IMPORT_STEP)); return; }
  rt_fn fn = rt_find(target);
  if (!fn) {
    if (rt_extra_call && rt_extra_call(c, target)) return;
    rt_fatal("indirect call to an address that is not a known function: %#llx (return address %#llx)", (unsigned long long)target, (unsigned long long)LD64(c->r[RSP]));
  }
  fn(c);
}

uint64_t rt_import_address(const char *name) {
  for (unsigned i = 0; i < rt_nimports; i++)
    if (rt_imports[i].fn && !strcmp(rt_imports[i].name, name)) return RT_IMPORT_BASE + (uint64_t)i * RT_IMPORT_STEP;
  return 0;
}

/* ---- PE image ---- */
static uint64_t default_import_addr(unsigned idx, const char *dll, const char *name) {
  (void)dll; (void)name;
  return RT_IMPORT_BASE + (uint64_t)idx * RT_IMPORT_STEP;
}

/* The recompiled libraries: each image goes to its own address, like the program's. Their import slots get the
 * same kind of routed address, with the module number in it. */
static int mods_map(void) {
  mods_init();
  for (unsigned m = 1; m < RT_MAX_MODS; m++) {
    const RtModule *M = g_mod[m];
    if (!M) continue;
    const unsigned char *pe = M->blob;
    size_t size = (size_t)(M->blob_end - M->blob);
    const unsigned char *nt = pe + rd32(pe + 0x3C);
    unsigned nsec = rd16(nt + 6), optsz = rd16(nt + 20);
    const unsigned char *opt = nt + 24;
    uint64_t base = rd64(opt + 24);
    uint32_t image_size = rd32(opt + 56), hdr_size = rd32(opt + 60);
    uint64_t map_size = (image_size + 0xFFFFull) & ~0xFFFFull;
    if (base != M->base) { fprintf(stderr, "[recomp] %s: the embedded image is not the one that was recompiled\n", M->name); return -1; }
    void *mm = mmap((void *)base, map_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mm == MAP_FAILED || (uint64_t)mm != base) {
      if (mm != MAP_FAILED) munmap(mm, map_size);
      fprintf(stderr, "[recomp] cannot map %s at %#llx (%s)\n", M->name, (unsigned long long)base, strerror(errno));
      return -1;
    }
    g_modmap[m].map = base; g_modmap[m].map_size = map_size;
    memcpy((void *)base, pe, hdr_size);
    const unsigned char *sec = opt + optsz;
    for (unsigned i = 0; i < nsec; i++, sec += 40) {
      uint32_t vsize = rd32(sec + 8), va = rd32(sec + 12), rawsz = rd32(sec + 16), raw = rd32(sec + 20);
      uint32_t n = rawsz;
      if (vsize && vsize < n) n = vsize;
      if (raw + (size_t)n > size) n = raw < size ? (uint32_t)(size - raw) : 0;
      if (n) memcpy((void *)(base + va), pe + raw, n);
    }
    for (unsigned i = 0; i < M->nimports; i++) {
      uint64_t v = RT_IMPORT_BASE + (uint64_t)((m << 16) | i) * RT_IMPORT_STEP;
      memcpy((void *)M->imports[i].iat, &v, 8);
    }
    uint32_t tls = rd32(opt + 112 + 8 * 9);
    g_modmap[m].tls_start = g_modmap[m].tls_end = 0;
    if (tls) {
      const unsigned char *t = (const unsigned char *)(base + tls);
      g_modmap[m].tls_start = rd64(t); g_modmap[m].tls_end = rd64(t + 8);
      uint64_t index_va = rd64(t + 16);
      if (index_va) { uint32_t z = m; memcpy((void *)index_va, &z, 4); }      /* its slot in every thread's TLS array */
    }
    fprintf(stderr, "[recomp] library %s: recompiled, %u functions, image at %#llx\n", M->name, M->nfuncs, (unsigned long long)base);
  }
  mods_bind();
  return 0;
}

int rt_map_image(const unsigned char *pe, size_t size, int exec, uint64_t (*import_addr)(unsigned, const char *, const char *)) {
  if (size < 0x200 || pe[0] != 'M' || pe[1] != 'Z') return -1;
  const unsigned char *nt = pe + rd32(pe + 0x3C);
  if (rd32(nt) != 0x4550 || rd16(nt + 4) != 0x8664) return -1;
  unsigned nsec = rd16(nt + 6), optsz = rd16(nt + 20);
  const unsigned char *opt = nt + 24;
  uint64_t base = rd64(opt + 24);
  uint32_t image_size = rd32(opt + 56), hdr_size = rd32(opt + 60);
  uint64_t map_size = (image_size + 0xFFFFull) & ~0xFFFFull;
  void *m = mmap((void *)base, map_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  if (m == MAP_FAILED || (uint64_t)m != base) {
    if (m != MAP_FAILED) munmap(m, map_size);
    fprintf(stderr, "[recomp] cannot map image at %#llx (%s)\n", (unsigned long long)base, strerror(errno));
    return -2;
  }
  g_map_base = base; g_map_size = map_size; g_pe = pe;
  memcpy((void *)base, pe, hdr_size);
  const unsigned char *sec = opt + optsz;
  for (unsigned i = 0; i < nsec; i++, sec += 40) {
    uint32_t vsize = rd32(sec + 8), va = rd32(sec + 12), rawsz = rd32(sec + 16), raw = rd32(sec + 20);
    uint32_t n = rawsz;
    if (vsize && vsize < n) n = vsize;
    if (raw + (size_t)n > size) n = raw < size ? (uint32_t)(size - raw) : 0;
    if (n) memcpy((void *)(base + va), pe + raw, n);
  }
  /* imports */
  if (!import_addr) import_addr = default_import_addr;
  uint32_t imp = rd32(opt + 112 + 8 * 1);
  unsigned idx = 0;
  if (imp) {
    const unsigned char *d = (const unsigned char *)(base + imp);
    for (; rd32(d + 12) || rd32(d + 16); d += 20) {
      uint32_t ilt = rd32(d), iat = rd32(d + 16);
      const char *dll = (const char *)(base + rd32(d + 12));
      const unsigned char *look = (const unsigned char *)(base + (ilt ? ilt : iat));
      static char ordname[16];
      for (unsigned i = 0;; i++) {
        uint64_t ent = rd64(look + 8 * i);
        if (!ent) break;
        const char *name;
        if (ent >> 63) { snprintf(ordname, sizeof ordname, "ord%u", (unsigned)(ent & 0xFFFF)); name = ordname; }
        else name = (const char *)(base + (ent & 0x7FFFFFFF) + 2);
        uint64_t v = import_addr(idx++, dll, name);
        memcpy((void *)(base + iat + 8 * i), &v, 8);
      }
    }
  }
  /* static TLS template */
  uint32_t tls = rd32(opt + 112 + 8 * 9);
  g_tls_start = g_tls_end = g_tls_index_va = 0;
  if (tls) {
    const unsigned char *t = (const unsigned char *)(base + tls);
    g_tls_start = rd64(t); g_tls_end = rd64(t + 8); g_tls_index_va = rd64(t + 16);
    if (g_tls_index_va) { uint32_t z = 0; memcpy((void *)g_tls_index_va, &z, 4); }
  }
  if (exec) rt_protect_image_readonly(-1);
  else if (mods_map()) return -3;
  return 0;
}

/* exec: 1 = code r-x and everything else read-only; 0 = everything read-only;
 * -1 = normal run protections (code r-x, rest rw) for executing original code */
void rt_protect_image_readonly(int exec) {
  const unsigned char *pe = g_pe;
  const unsigned char *nt = pe + rd32(pe + 0x3C);
  unsigned nsec = rd16(nt + 6), optsz = rd16(nt + 20);
  const unsigned char *sec = nt + 24 + optsz;
  long pg = sysconf(_SC_PAGESIZE);
  if (exec >= 0) mprotect((void *)g_map_base, g_map_size, PROT_READ);
  if (exec == 0) return;
  for (unsigned i = 0; i < nsec; i++, sec += 40) {
    uint32_t vsize = rd32(sec + 8), va = rd32(sec + 12), rawsz = rd32(sec + 16), fl = rd32(sec + 36);
    if (!(fl & 0x20000000)) continue;
    uint64_t a = (g_map_base + va) & ~(uint64_t)(pg - 1);
    uint64_t e = (g_map_base + va + (vsize > rawsz ? vsize : rawsz) + pg - 1) & ~(uint64_t)(pg - 1);
#if defined(__x86_64__)
    mprotect((void *)a, e - a, PROT_READ | PROT_EXEC);     /* comparison tools only: they run the original code on an x86 machine */
#else
    rt_fatal("this build cannot make memory executable");
#endif
  }
}

/* ---- no executable memory ----
 * A program that translated code while running would have to ask the system for memory it can execute. The
 * Android build links this library with --wrap for mmap, mmap64 and mprotect (RT_WRAP_EXEC): every such call
 * made by any code in the library, the game's translated code and the Windows functions included, comes through
 * here. A request for executable memory is refused and counted; the count is written to the log with the frame
 * reports. */
unsigned long rt_exec_requests;
#ifdef RT_WRAP_EXEC
int rt_exec_guard = 1;
void *__real_mmap(void *, size_t, int, int, int, off_t);
void *__real_mmap64(void *, size_t, int, int, int, off_t);
int __real_mprotect(void *, size_t, int);
static int exec_refused(int prot) {
  if (!(prot & PROT_EXEC)) return 0;
  __atomic_add_fetch(&rt_exec_requests, 1, __ATOMIC_RELAXED);
  errno = EACCES;
  return 1;
}
__attribute__((visibility("default"))) void *__wrap_mmap(void *a, size_t n, int prot, int fl, int fd, off_t off) { return exec_refused(prot) ? MAP_FAILED : __real_mmap(a, n, prot, fl, fd, off); }
__attribute__((visibility("default"))) void *__wrap_mmap64(void *a, size_t n, int prot, int fl, int fd, off_t off) { return exec_refused(prot) ? MAP_FAILED : __real_mmap64(a, n, prot, fl, fd, off); }
__attribute__((visibility("default"))) int __wrap_mprotect(void *a, size_t n, int prot) { return exec_refused(prot) ? -1 : __real_mprotect(a, n, prot); }
#else
int rt_exec_guard = 0;
#endif

void rt_unmap_image(void) {
  if (g_map_size) munmap((void *)g_map_base, g_map_size);
  for (unsigned m = 1; m < RT_MAX_MODS; m++) if (g_modmap[m].map_size) { munmap((void *)g_modmap[m].map, g_modmap[m].map_size); g_modmap[m].map_size = 0; }
  g_map_base = g_map_size = 0;
  memset(g_fcache, 0, sizeof g_fcache);
}

/* ---- threads: every host thread that runs guest code owns a CPU, a guest stack and a TEB ---- */
#define GUEST_STACK (8u << 20)
typedef struct ThreadState { CPU cpu; void *stack; void *teb; } ThreadState;
static __thread ThreadState *t_state;

void *rt_teb_new(uint64_t stack_base, uint64_t stack_limit) {
  unsigned char *teb = calloc(1, 0x4000);
  uint64_t self = (uint64_t)teb, peb = (uint64_t)(teb + 0x2000), tlsarr = (uint64_t)(teb + 0x3000);
  memcpy(teb + 0x08, &stack_base, 8);
  memcpy(teb + 0x10, &stack_limit, 8);
  memcpy(teb + 0x30, &self, 8);
  uint64_t pid = (uint64_t)getpid(), tid = (uint64_t)(uintptr_t)pthread_self() & 0xFFFFFFF;
  memcpy(teb + 0x40, &pid, 8);
  memcpy(teb + 0x48, &tid, 8);
  memcpy(teb + 0x58, &tlsarr, 8);
  memcpy(teb + 0x60, &peb, 8);
  memcpy(teb + 0x2000 + 0x10, &g_map_base, 8);
  {                                              /* PEB fields that C runtimes and engines read directly */
    unsigned char *pb = teb + 0x2000;
    uint64_t params = (uint64_t)(teb + 0x2800), heap = 0x200;   /* ProcessParameters: zeroed (Flags = 0); the process heap handle */
    uint32_t ncpu = (uint32_t)sysconf(_SC_NPROCESSORS_ONLN), major = 10, minor = 0, platform = 2;
    uint16_t build = 19045;
    memcpy(pb + 0x20, &params, 8);
    memcpy(pb + 0x30, &heap, 8);
    memcpy(pb + 0xB8, &ncpu, 4);
    memcpy(pb + 0x118, &major, 4);
    memcpy(pb + 0x11C, &minor, 4);
    memcpy(pb + 0x120, &build, 2);
    memcpy(pb + 0x124, &platform, 4);
  }
  if (g_tls_end > g_tls_start) {
    size_t n = (size_t)(g_tls_end - g_tls_start);
    unsigned char *blk = calloc(1, n + 256);
    memcpy(blk, (void *)g_tls_start, n);
    uint64_t b = (uint64_t)blk;
    memcpy(teb + 0x3000, &b, 8);
  }
  for (unsigned m = 1; m < RT_MAX_MODS; m++) if (g_modmap[m].tls_end > g_modmap[m].tls_start) {   /* thread-local data of the libraries */
    size_t n = (size_t)(g_modmap[m].tls_end - g_modmap[m].tls_start);
    unsigned char *blk = calloc(1, n + 256);
    memcpy(blk, (void *)g_modmap[m].tls_start, n);
    uint64_t b = (uint64_t)blk;
    memcpy(teb + 0x3000 + 8 * m, &b, 8);
  }
  return teb;
}

CPU *rt_thread_cpu_peek(void) { return t_state ? &t_state->cpu : 0; }   /* diagnostic: no allocation */
CPU *rt_thread_cpu(void) {
  if (!t_state) {
    ThreadState *t = calloc(1, sizeof *t);
    t->stack = mmap(0, GUEST_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (t->stack == MAP_FAILED) rt_fatal("cannot allocate a guest stack");
    uint64_t top = (uint64_t)t->stack + GUEST_STACK;
    t->teb = rt_teb_new(top, (uint64_t)t->stack);
    t->cpu.gs_base = (uint64_t)t->teb;
    t->cpu.r[RSP] = top - 0x100;
    t->cpu.mxcsr = 0x1F80;
    t->cpu.fcw = 0x027F;                       /* x87 as 64-bit Windows sets it: 53-bit precision, exceptions masked */
    t_state = t;
  }
  return &t_state->cpu;
}

void rt_thread_release(void) {
  if (!t_state) return;
  munmap(t_state->stack, GUEST_STACK);
  unsigned char *teb = t_state->teb;
  for (unsigned m = 0; m < RT_MAX_MODS; m++) {
    uint64_t blk;
    memcpy(&blk, teb + 0x3000 + 8 * m, 8);
    free((void *)blk);
  }
  free(teb);
  free(t_state);
  t_state = 0;
}

/* call a guest function from host code using the Windows x64 convention */
uint64_t rt_guest_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
  CPU *c = rt_thread_cpu();
  uint64_t sp = c->r[RSP];
  c->r[RSP] = ((sp - 0x80) & ~15ull) - 0x20;       /* aligned, with shadow space */
  c->r[RCX] = a0; c->r[RDX] = a1; c->r[R8] = a2; c->r[R9] = a3;
  c->r[RSP] -= 8;
  ST64(c->r[RSP], 0xDEAD0000DEAD0000ull);           /* return address is never jumped to */
  rt_call(c, fn);
  c->r[RSP] = sp;
  return c->r[RAX];
}

/* ---- program run ---- */
static void *main_thread(void *arg) {
  (void)arg;
  g_main_thread = pthread_self();
  if (rt_diag_thread) rt_diag_thread();
  if (setjmp(g_exit_jmp) == 0) {
    for (unsigned m = 1; m < RT_MAX_MODS; m++) if (g_mod[m]) {       /* the libraries start first: DllMain(base, DLL_PROCESS_ATTACH) */
      for (unsigned i = 0; g_mod[m]->tls_callbacks[i]; i++) rt_guest_call(g_mod[m]->tls_callbacks[i], g_mod[m]->base, 1, 0, 0);
      if (g_mod[m]->entry) {
        uint64_t ok = rt_guest_call(g_mod[m]->entry, g_mod[m]->base, 1, 0, 0);
        fprintf(stderr, "[recomp] library %s: start routine answered %u\n", g_mod[m]->name, (unsigned)ok);
      }
    }
    for (unsigned i = 0; rt_tls_callbacks[i]; i++) rt_guest_call(rt_tls_callbacks[i], rt_image_base, 1, 0, 0);
    uint64_t r = rt_guest_call(rt_entry, 0, 0, 0, 0);
    g_exit_code = (uint32_t)r;                       /* entry returned instead of calling ExitProcess */
  }
  rt_thread_release();
  return 0;
}

int rt_run(const unsigned char *pe, size_t size, rt_out_fn out, void *ctx, const char *cmdline) {
  g_out = out; g_out_ctx = ctx;
  if (cmdline) g_cmdline = cmdline;
  g_exit_code = 0;
  int rc = rt_map_image(pe, size, 0, 0);
  if (rc) return 0x7F000000 | (rc & 0xFF);
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 256u << 20);        /* guest call depth maps to host call depth */
  pthread_t th;
  if (pthread_create(&th, &at, main_thread, 0) != 0) {
    pthread_attr_setstacksize(&at, 32u << 20);
    if (pthread_create(&th, &at, main_thread, 0) != 0) { rt_unmap_image(); return 0x7F0000FE; }
  }
  pthread_join(th, 0);
  pthread_attr_destroy(&at);
  rt_unmap_image();
  return (int)g_exit_code;
}
