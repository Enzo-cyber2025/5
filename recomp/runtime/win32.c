/* Win32 API implementations shared by the recompiled programs and the native reference runner. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "win32.h"

#define H_STDIN 0x101ull
#define H_STDOUT 0x102ull
#define H_STDERR 0x103ull
#define H_HEAP 0x200ull

static __thread uint32_t t_last_error;

uint64_t w32_GetStdHandle(uint64_t n) {
  switch ((int32_t)n) {
    case -10: return H_STDIN;
    case -11: return H_STDOUT;
    case -12: return H_STDERR;
  }
  return (uint64_t)-1;
}
/* files: only what the test programs need, creating a file for writing (basename only) */
#define FILE_MAGIC 0x46494C45u
typedef struct W32File { uint32_t magic; FILE *fp; } W32File;
uint64_t w32_CreateFileA(uint64_t name, uint64_t access, uint64_t share, uint64_t sa, uint64_t disp, uint64_t flags, uint64_t tmpl) {
  (void)access; (void)share; (void)sa; (void)disp; (void)flags; (void)tmpl;
  const char *n = (const char *)name, *base = n;
  for (const char *p = n; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
  char path[1024];
  snprintf(path, sizeof path, "%s/%s", w32_host_file_dir(), base);
  FILE *fp = fopen(path, "wb");
  if (!fp) { t_last_error = 5; return (uint64_t)-1; }
  W32File *f = calloc(1, sizeof *f);
  f->magic = FILE_MAGIC; f->fp = fp;
  return (uint64_t)f;
}
uint64_t w32_WriteFile(uint64_t h, uint64_t buf, uint64_t n, uint64_t written, uint64_t ovl) {
  (void)ovl;
  uint32_t len = (uint32_t)n;
  W32File *f = (W32File *)h;
  if (h >= 0x10000 && f->magic == FILE_MAGIC) {
    len = (uint32_t)fwrite((const void *)buf, 1, len, f->fp);
    if (written) memcpy((void *)written, &len, 4);
    return 1;
  }
  if (h != H_STDOUT && h != H_STDERR) { t_last_error = 6; return 0; }
  w32_host_output((const void *)buf, len);
  if (written) memcpy((void *)written, &len, 4);
  return 1;
}
uint64_t w32_ExitProcess(uint64_t code) { w32_host_exit((uint32_t)code); }
uint64_t w32_GetProcessHeap(void) { return H_HEAP; }
uint64_t w32_HeapAlloc(uint64_t heap, uint64_t flags, uint64_t size) {
  (void)heap;
  void *p = (flags & 8) ? calloc(1, size ? size : 1) : malloc(size ? size : 1);
  return (uint64_t)p;
}
uint64_t w32_HeapFree(uint64_t heap, uint64_t flags, uint64_t p) { (void)heap; (void)flags; free((void *)p); return 1; }
uint64_t w32_HeapReAlloc(uint64_t heap, uint64_t flags, uint64_t p, uint64_t size) {
  (void)heap; (void)flags;
  return (uint64_t)realloc((void *)p, size ? size : 1);
}

/* VirtualAlloc: remember sizes so that MEM_RELEASE can unmap */
static pthread_mutex_t g_va_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t addr, size; } g_va[1024];
uint64_t w32_VirtualAlloc(uint64_t addr, uint64_t size, uint64_t type, uint64_t prot) {
  (void)type; (void)prot;
  if (addr) {
    pthread_mutex_lock(&g_va_lock);
    for (int i = 0; i < 1024; i++)
      if (g_va[i].addr && addr >= g_va[i].addr && addr + size <= g_va[i].addr + g_va[i].size) { pthread_mutex_unlock(&g_va_lock); return addr; }
    pthread_mutex_unlock(&g_va_lock);
  }
  uint64_t n = (size + 0xFFFFull) & ~0xFFFFull;
  void *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) { t_last_error = 8; return 0; }
  pthread_mutex_lock(&g_va_lock);
  for (int i = 0; i < 1024; i++)
    if (!g_va[i].addr) { g_va[i].addr = (uint64_t)p; g_va[i].size = n; break; }
  pthread_mutex_unlock(&g_va_lock);
  return (uint64_t)p;
}
uint64_t w32_VirtualFree(uint64_t addr, uint64_t size, uint64_t type) {
  (void)size;
  if (!(type & 0x8000)) return 1;                     /* MEM_DECOMMIT: keep the mapping */
  pthread_mutex_lock(&g_va_lock);
  for (int i = 0; i < 1024; i++)
    if (g_va[i].addr == addr) { munmap((void *)addr, g_va[i].size); g_va[i].addr = 0; break; }
  pthread_mutex_unlock(&g_va_lock);
  return 1;
}
uint64_t w32_GetLastError(void) { return t_last_error; }
uint64_t w32_SetLastError(uint64_t e) { t_last_error = (uint32_t)e; return 0; }
static uint64_t host_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec; }
/* The clock the program sees. It normally is the host clock. Where drawing is far slower than the program was
 * made for (software OpenGL on a machine without a graphics processor), a program that limits the time step of
 * a frame falls behind real time and handles input later and later. RECOMP_MIN_FPS=N slows the program's clock
 * just enough that it sees at least N frames per second: it then runs in slow motion but stays in step.
 * RECOMP_TIME_SCALE=K sets a fixed rate instead. */
static pthread_mutex_t g_clock_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_clock_rate = 1.0, g_clock_target, g_clock_ema;
static uint64_t g_clock_real0, g_clock_virt0, g_clock_last_frame;
static int g_clock_init;
static void clock_init_locked(uint64_t r) {
  if (g_clock_init) return;
  g_clock_init = 1; g_clock_real0 = g_clock_virt0 = r;
  const char *e = getenv("RECOMP_TIME_SCALE");
  if (e && atof(e) > 0) g_clock_rate = atof(e);
  e = getenv("RECOMP_MIN_FPS");
  if (e && atof(e) > 0) g_clock_target = 1e9 / atof(e);
}
uint64_t rt_guest_ns(void) {
  uint64_t r = host_ns();
  pthread_mutex_lock(&g_clock_lock);
  clock_init_locked(r);
  uint64_t v = g_clock_virt0 + (uint64_t)((double)(r - g_clock_real0) * g_clock_rate);
  pthread_mutex_unlock(&g_clock_lock);
  return v;
}
static void clock_rate_locked(uint64_t r, double rate) {
  g_clock_virt0 += (uint64_t)((double)(r - g_clock_real0) * g_clock_rate);
  g_clock_real0 = r; g_clock_rate = rate;
}
void rt_guest_clock_rate(double rate, double min_fps) {      /* from the input script: "clock RATE" / "minfps N" */
  uint64_t r = host_ns();
  pthread_mutex_lock(&g_clock_lock);
  clock_init_locked(r);
  if (rate > 0) { g_clock_target = 0; clock_rate_locked(r, rate); }
  if (min_fps > 0) g_clock_target = 1e9 / min_fps;
  pthread_mutex_unlock(&g_clock_lock);
}
double rt_guest_clock_frame(void) {                          /* called for each presented frame; returns the rate */
  uint64_t r = host_ns();
  pthread_mutex_lock(&g_clock_lock);
  clock_init_locked(r);
  if (g_clock_target > 0 && g_clock_last_frame) {
    double dt = (double)(r - g_clock_last_frame);
    g_clock_ema = g_clock_ema > 0 ? 0.8 * g_clock_ema + 0.2 * dt : dt;
    double worst = dt > g_clock_ema ? dt : g_clock_ema, rate = worst > g_clock_target ? g_clock_target / worst : 1.0;
    if (rate < 0.01) rate = 0.01;
    clock_rate_locked(r, rate);
  }
  g_clock_last_frame = r;
  double rate = g_clock_rate;
  pthread_mutex_unlock(&g_clock_lock);
  return rate;
}
static uint64_t now_ns(void) { return rt_guest_ns(); }
uint64_t w32_GetTickCount(void) { return (uint32_t)(now_ns() / 1000000ull); }
uint64_t w32_Sleep(uint64_t ms) { usleep((useconds_t)((uint32_t)ms * 1000u)); return 0; }
uint64_t w32_GetCurrentThreadId(void) { return (uint64_t)(uintptr_t)pthread_self() & 0x7FFFFFF; }
uint64_t w32_GetCurrentProcessId(void) { return (uint64_t)getpid(); }
uint64_t w32_GetCommandLineA(void) { return (uint64_t)w32_host_cmdline(); }
uint64_t w32_GetModuleHandleA(uint64_t name) { return name ? 0 : w32_host_image_base(); }

/* threads */
typedef struct W32Thread { uint32_t magic; pthread_t th; uint64_t fn, arg; uint32_t code; int joined; } W32Thread;
#define THREAD_MAGIC 0x54485244u
static void *thread_main(void *p) {
  W32Thread *t = p;
  w32_host_thread_begin();
  t->code = (uint32_t)w32_host_call(t->fn, t->arg, 0, 0, 0);
  w32_host_thread_end();
  return 0;
}
uint64_t w32_CreateThread(uint64_t sa, uint64_t stack, uint64_t fn, uint64_t arg, uint64_t flags, uint64_t tid) {
  (void)sa; (void)stack; (void)flags;
  W32Thread *t = calloc(1, sizeof *t);
  t->magic = THREAD_MAGIC; t->fn = fn; t->arg = arg;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 16u << 20);
  int rc = pthread_create(&t->th, &at, thread_main, t);
  pthread_attr_destroy(&at);
  if (rc) { free(t); t_last_error = 8; return 0; }
  if (tid) { uint32_t v = (uint32_t)((uintptr_t)t->th & 0x7FFFFFF); memcpy((void *)tid, &v, 4); }
  return (uint64_t)t;
}
uint64_t w32_WaitForSingleObject(uint64_t h, uint64_t ms) {
  (void)ms;
  W32Thread *t = (W32Thread *)h;
  if (h < 0x10000 || t->magic != THREAD_MAGIC) return 0xFFFFFFFFu;
  if (!t->joined) { pthread_join(t->th, 0); t->joined = 1; }
  return 0;
}
uint64_t w32_CloseHandle(uint64_t h) {
  W32Thread *t = (W32Thread *)h;
  if (h >= 0x10000 && ((W32File *)h)->magic == FILE_MAGIC) {
    W32File *f = (W32File *)h;
    fclose(f->fp); f->magic = 0; free(f);
    return 1;
  }
  if (h >= 0x10000 && t->magic == THREAD_MAGIC) {
    if (!t->joined) pthread_detach(t->th);
    t->magic = 0;
    free(t);
  }
  return 1;
}
/* CRITICAL_SECTION is 40 bytes of guest memory; the first 8 hold a host mutex pointer */
uint64_t w32_InitializeCriticalSection(uint64_t cs) {
  pthread_mutex_t *m = malloc(sizeof *m);
  pthread_mutexattr_t at;
  pthread_mutexattr_init(&at);
  pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(m, &at);
  pthread_mutexattr_destroy(&at);
  memset((void *)cs, 0, 40);
  memcpy((void *)cs, &m, sizeof m);
  return 0;
}
static pthread_mutex_t *cs_mutex(uint64_t cs) { pthread_mutex_t *m; memcpy(&m, (void *)cs, sizeof m); return m; }
uint64_t w32_EnterCriticalSection(uint64_t cs) { pthread_mutex_lock(cs_mutex(cs)); return 0; }
uint64_t w32_LeaveCriticalSection(uint64_t cs) { pthread_mutex_unlock(cs_mutex(cs)); return 0; }
uint64_t w32_DeleteCriticalSection(uint64_t cs) { pthread_mutex_t *m = cs_mutex(cs); pthread_mutex_destroy(m); free(m); return 0; }

#define TLS_SLOTS 128
static pthread_mutex_t g_tls_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t g_tls_used[TLS_SLOTS];
static __thread uint64_t t_tls[TLS_SLOTS];
uint64_t w32_TlsAlloc(void) {
  uint64_t r = 0xFFFFFFFFu;
  pthread_mutex_lock(&g_tls_lock);
  for (int i = 0; i < TLS_SLOTS; i++) if (!g_tls_used[i]) { g_tls_used[i] = 1; r = i; break; }
  pthread_mutex_unlock(&g_tls_lock);
  return r;
}
uint64_t w32_TlsGetValue(uint64_t i) { t_last_error = 0; return i < TLS_SLOTS ? t_tls[i] : 0; }
uint64_t w32_TlsSetValue(uint64_t i, uint64_t v) { if (i >= TLS_SLOTS) return 0; t_tls[i] = v; return 1; }
uint64_t w32_TlsFree(uint64_t i) { if (i < TLS_SLOTS) g_tls_used[i] = 0; return 1; }
uint64_t w32_QueryPerformanceCounter(uint64_t p) { uint64_t v = now_ns() / 100; memcpy((void *)p, &v, 8); return 1; }
uint64_t w32_QueryPerformanceFrequency(uint64_t p) { uint64_t v = 10000000ull; memcpy((void *)p, &v, 8); return 1; }
uint64_t w32_IsDebuggerPresent(void) { return 0; }
uint64_t w32_IsProcessorFeaturePresent(uint64_t f) { return f == 10 || f == 6 || f == 8 || f == 12; }  /* sse2, sse, rdtsc, nx */
uint64_t w32_GetSystemTimeAsFileTime(uint64_t p) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  uint64_t v = ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + ts.tv_nsec / 100;
  memcpy((void *)p, &v, 8);
  return 0;
}

/* ---- user32: one window, mapped to whatever surface the host has (none on a console host) ---- */
#define HWND_MAIN 0x57494E31ull
uint64_t w32_RegisterClassExA(uint64_t wc) { (void)wc; return 0xC001; }
uint64_t w32_CreateWindowExA(uint64_t ex, uint64_t cls, uint64_t title, uint64_t style, uint64_t x, uint64_t y, uint64_t w, uint64_t h,
                             uint64_t parent, uint64_t menu, uint64_t inst, uint64_t param) {
  (void)ex; (void)cls; (void)title; (void)style; (void)x; (void)y; (void)w; (void)h; (void)parent; (void)menu; (void)inst; (void)param;
  return HWND_MAIN;
}
uint64_t w32_ShowWindow(uint64_t hwnd, uint64_t cmd) { (void)hwnd; (void)cmd; return 0; }
uint64_t w32_PeekMessageA(uint64_t msg, uint64_t hwnd, uint64_t lo, uint64_t hi, uint64_t remove) { (void)msg; (void)hwnd; (void)lo; (void)hi; (void)remove; return 0; }
uint64_t w32_TranslateMessage(uint64_t msg) { (void)msg; return 0; }
uint64_t w32_DispatchMessageA(uint64_t msg) { (void)msg; return 0; }
uint64_t w32_DefWindowProcA(uint64_t hwnd, uint64_t msg, uint64_t wp, uint64_t lp) { (void)hwnd; (void)msg; (void)wp; (void)lp; return 0; }
uint64_t w32_DestroyWindow(uint64_t hwnd) { (void)hwnd; return 1; }
