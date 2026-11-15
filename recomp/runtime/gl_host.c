/* OpenGL for the recompiled program. The program talks to opengl32.dll: WGL functions to
 * create contexts and the gl* functions themselves. Here the WGL part is rebuilt on the
 * host's EGL with an off-screen surface, and gl* calls go to the host OpenGL library
 * through the generated thunks in gl_thunks.c. Frames can be saved for inspection:
 * RECOMP_FRAME_DIR=<dir> writes frame_NNNNN.ppm files. */
#include "win32_ext.h"
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
static struct {
  int tried, ok, w, h;
  void *lib_egl, *lib_gl;
  EGLDisplay (*GetDisplay)(void *);
  EGLDisplay (*GetPlatformDisplay)(unsigned, void *, const intptr_t *);
  unsigned (*Initialize)(EGLDisplay, int *, int *);
  unsigned (*BindAPI)(unsigned);
  unsigned (*ChooseConfig)(EGLDisplay, const int *, EGLConfig *, int, int *);
  EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const int *);
  EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const int *);
  unsigned (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
  unsigned (*DestroyContext)(EGLDisplay, EGLContext);
  unsigned (*SwapBuffers)(EGLDisplay, EGLSurface);
  void *(*GetProcAddress)(const char *);
  int (*GetError)(void);
  EGLDisplay dpy; EGLConfig cfg;
} E;

#define GMAGIC 0x474C4358u
typedef struct GCtx { uint32_t magic; EGLContext ctx; EGLSurface surf; int announced; } GCtx;
static __thread GCtx *t_cur;
static __thread uint64_t t_dc;

static void glog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void glog(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  fprintf(stderr, "[gl] "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
  va_end(ap);
}

static int egl_init(void) {
  if (E.tried) return E.ok;
  E.tried = 1;
  E.w = getenv("RECOMP_WIDTH") ? atoi(getenv("RECOMP_WIDTH")) : 1280;
  E.h = getenv("RECOMP_HEIGHT") ? atoi(getenv("RECOMP_HEIGHT")) : 720;
  const char *names[] = {"libEGL.so.1", "libEGL.so", 0};
  for (int i = 0; names[i] && !E.lib_egl; i++) E.lib_egl = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
  if (!E.lib_egl) { glog("no EGL library on this machine: %s", dlerror()); return 0; }
  const char *gls[] = {"libGL.so.1", "libOpenGL.so.0", "libGL.so", 0};
  for (int i = 0; gls[i] && !E.lib_gl; i++) E.lib_gl = dlopen(gls[i], RTLD_NOW | RTLD_GLOBAL);
#define S(n) E.n = dlsym(E.lib_egl, "egl" #n)
  S(GetDisplay); S(GetPlatformDisplay); S(Initialize); S(BindAPI); S(ChooseConfig); S(CreatePbufferSurface);
  S(CreateContext); S(MakeCurrent); S(DestroyContext); S(SwapBuffers); S(GetProcAddress); S(GetError);
#undef S
  if (E.GetPlatformDisplay && !getenv("RECOMP_EGL_DEFAULT")) E.dpy = E.GetPlatformDisplay(0x31DD, 0, 0);   /* EGL_PLATFORM_SURFACELESS_MESA */
  if (!E.dpy) E.dpy = E.GetDisplay(0);
  int major = 0, minor = 0;
  if (!E.dpy || !E.Initialize(E.dpy, &major, &minor)) { glog("EGL did not initialize (error %#x)", E.GetError()); return 0; }
  if (!E.BindAPI(0x30A2)) { glog("this EGL has no desktop OpenGL (error %#x)", E.GetError()); return 0; }          /* EGL_OPENGL_API */
  const int want[] = {0x3033, 1, 0x3040, 8, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 24, 0x3026, 8, 0x3038};
  int n = 0;
  if (!E.ChooseConfig(E.dpy, want, &E.cfg, 1, &n) || n < 1) { glog("no usable EGL config (error %#x)", E.GetError()); return 0; }
  glog("EGL %d.%d ready, off-screen surface %dx%d", major, minor, E.w, E.h);
  E.ok = 1;
  return 1;
}

void *gl_sym(const char *name) {
  void *p = 0;
  if (!egl_init()) return 0;
  if (E.lib_gl) p = dlsym(E.lib_gl, name);
  if (!p && E.GetProcAddress) p = E.GetProcAddress(name);
  return p;
}

static GCtx *ctx_new(GCtx *share, const int *attrs) {
  if (!egl_init()) return 0;
  GCtx *g = calloc(1, sizeof *g);
  g->magic = GMAGIC;
  g->ctx = E.CreateContext(E.dpy, E.cfg, share ? share->ctx : 0, attrs);
  if (!g->ctx) { glog("context creation failed (EGL error %#x)", E.GetError()); free(g); return 0; }
  const int sa[] = {0x3057, E.w, 0x3056, E.h, 0x3038};
  g->surf = E.CreatePbufferSurface(E.dpy, E.cfg, sa);
  if (!g->surf) { glog("off-screen surface creation failed (EGL error %#x)", E.GetError()); free(g); return 0; }
  return g;
}
static GCtx *ctx_of(uint64_t h) { GCtx *g = P(h); return h > 0x10000 && !(h & 7) && g->magic == GMAGIC ? g : 0; }

API(OPENGL32, wglCreateContext) {
  GCtx *g = ctx_new(0, 0);
  if (!g) { const int core[] = {0x3098, 3, 0x30FB, 3, 0x30FD, 1, 0x3038}; g = ctx_new(0, core); }
  glog("wglCreateContext -> %s", g ? "ok" : "failed");
  RET(g);
}
API(OPENGL32, wglCreateContextAttribsARB) {
  int major = 1, minor = 0, profile = 0, flags = 0;
  for (const int32_t *a = P(A2); a && a[0]; a += 2) {
    if (a[0] == 0x2091) major = a[1]; else if (a[0] == 0x2092) minor = a[1];
    else if (a[0] == 0x9126) profile = a[1]; else if (a[0] == 0x2094) flags = a[1];
  }
  int attrs[12], n = 0;
  attrs[n++] = 0x3098; attrs[n++] = major; attrs[n++] = 0x30FB; attrs[n++] = minor;
  if (major > 3 || (major == 3 && minor >= 2)) { attrs[n++] = 0x30FD; attrs[n++] = (profile & 2) ? 2 : 1; }
  if (flags & 2) { attrs[n++] = 0x31B1; attrs[n++] = 1; }
  attrs[n] = 0x3038;
  GCtx *g = ctx_new(ctx_of(A1), attrs);
  glog("wglCreateContextAttribsARB %d.%d profile %#x flags %#x -> %s", major, minor, profile, flags, g ? "ok" : "failed");
  RET(g);
}
API(OPENGL32, wglMakeCurrent) {
  GCtx *g = ctx_of(A1);
  if (!E.ok) RET(g == 0);
  if (!g) { E.MakeCurrent(E.dpy, 0, 0, 0); t_cur = 0; t_dc = 0; RET(1); }
  if (!E.MakeCurrent(E.dpy, g->surf, g->surf, g->ctx)) { glog("wglMakeCurrent failed (EGL error %#x)", E.GetError()); RET(0); }
  t_cur = g; t_dc = A0;
  if (!g->announced) {
    g->announced = 1;
    const char *(*gs)(unsigned) = gl_sym("glGetString");
    if (gs) glog("OpenGL on the host: %s | %s | %s", gs(0x1F02), gs(0x1F01), gs(0x1F00));   /* version, renderer, vendor */
  }
  RET(1);
}
API(OPENGL32, wglDeleteContext) {
  GCtx *g = ctx_of(A0);
  if (!g) RET(0);
  if (t_cur == g) { E.MakeCurrent(E.dpy, 0, 0, 0); t_cur = 0; }
  E.DestroyContext(E.dpy, g->ctx);
  g->magic = 0;
  RET(1);
}
API(OPENGL32, wglGetCurrentContext) { RET(t_cur); }
API(OPENGL32, wglGetCurrentDC) { RET(t_dc); }
API(OPENGL32, wglShareLists) { RET(1); }
API(OPENGL32, wglGetProcAddress) {
  const char *name = P(A0);
  uint64_t r = 0;
  if (!strncmp(name, "wgl", 3) || gl_sym(name)) r = x_proc_address(name);
  if (!r) glog("wglGetProcAddress: %s is not available", name);
  RET(r);
}
static const char g_wgl_ext[] = "WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_ARB_create_context WGL_ARB_create_context_profile WGL_ARB_pixel_format WGL_EXT_swap_control";
API(OPENGL32, wglGetExtensionsStringARB) { RET(g_wgl_ext); }
API(OPENGL32, wglGetExtensionsStringEXT) { RET(g_wgl_ext); }
API(OPENGL32, wglSwapIntervalEXT) { RET(1); }
API(OPENGL32, wglGetSwapIntervalEXT) { RET(0); }
API(OPENGL32, wglChoosePixelFormatARB) { if (A3 && A4) *(u32u *)P(A4) = 1; if (A5) *(u32u *)P(A5) = 1; RET(1); }
static int pf_attr(int a) {
  switch (a) {
    case 0x2000: return 1; case 0x2001: return 1; case 0x2003: return 0x2027; case 0x2010: return 1; case 0x2011: return 1;
    case 0x2013: return 0x202B; case 0x2014: return 32; case 0x2015: case 0x2017: case 0x2019: case 0x201B: return 8;
    case 0x2022: return 24; case 0x2023: return 8;
  }
  return 0;
}
API(OPENGL32, wglGetPixelFormatAttribivARB) { const int32_t *a = P(AN(4)); int32_t *v = P(AN(5)); for (unsigned i = 0; i < (uint32_t)A3; i++) v[i] = pf_attr(a[i]); RET(1); }
/* a callback into the program cannot be handed to the host library as it is; debug output is left off */
API(OPENGL32, glDebugMessageCallback) { RET(0); }
API(OPENGL32, glDebugMessageCallbackARB) { RET(0); }
API(OPENGL32, glDebugMessageCallbackKHR) { RET(0); }
API(OPENGL32, glDebugMessageCallbackAMD) { RET(0); }

/* ---- pixel formats (gdi32) ---- */
static void fill_pfd(uint64_t p, uint64_t size) {
  unsigned char d[40]; memset(d, 0, sizeof d);
  d[0] = 40; d[2] = 1; d[4] = 0x25;                         /* double buffer, draw to window, OpenGL */
  d[9] = 32; d[10] = 8; d[11] = 16; d[12] = 8; d[13] = 8; d[14] = 8; d[15] = 0; d[16] = 8; d[17] = 24; d[23] = 24; d[24] = 8;
  if (p) memcpy(P(p), d, size < 40 ? size : 40);
}
API(GDI32, ChoosePixelFormat) { RET(1); }
API(GDI32, DescribePixelFormat) { fill_pfd(A3, A2); RET(1); }
API(GDI32, SetPixelFormat) { RET(1); }
API(GDI32, GetPixelFormat) { RET(1); }

static unsigned long g_frames;
extern unsigned long rt_frames_presented; extern unsigned rt_present_tid;   /* read by the message loop (win32_ext4.c) */
static void save_frame(void) {
  const char *dir = getenv("RECOMP_FRAME_DIR");
  const char *latest = getenv("RECOMP_FRAME_LATEST");   /* one file, replaced each time (live sessions) */
  unsigned long n = g_frames;
  static time_t last;                           /* the first frames, then one every few seconds */
  static int period;
  if (!period) { const char *e = getenv("RECOMP_FRAME_PERIOD"); period = e && atoi(e) > 0 ? atoi(e) : 8; }
  time_t now = time(0);
  if ((!dir && !latest) || !(n < 2 || now - last >= period)) return;
  last = now;
  void (*GetIntegerv)(unsigned, int *) = gl_sym("glGetIntegerv");
  void (*BindFramebuffer)(unsigned, unsigned) = gl_sym("glBindFramebuffer");
  void (*BindBuffer)(unsigned, unsigned) = gl_sym("glBindBuffer");
  void (*PixelStorei)(unsigned, int) = gl_sym("glPixelStorei");
  void (*ReadBuffer)(unsigned) = gl_sym("glReadBuffer");
  void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *) = gl_sym("glReadPixels");
  if (!GetIntegerv || !BindFramebuffer || !BindBuffer || !PixelStorei || !ReadPixels || !ReadBuffer) return;
  int rfb = 0, pbo = 0, align = 4, rowlen = 0, skipr = 0, skipp = 0;
  GetIntegerv(0x8CAA, &rfb); GetIntegerv(0x88ED, &pbo); GetIntegerv(0x0D05, &align); GetIntegerv(0x0D02, &rowlen); GetIntegerv(0x0D03, &skipr); GetIntegerv(0x0D04, &skipp);
  BindFramebuffer(0x8CA8, 0); BindBuffer(0x88EB, 0); PixelStorei(0x0D05, 1); PixelStorei(0x0D02, 0); PixelStorei(0x0D03, 0); PixelStorei(0x0D04, 0);
  ReadBuffer(0x0405);
  unsigned char *px = malloc((size_t)E.w * (size_t)E.h * 4);
  ReadPixels(0, 0, E.w, E.h, 0x1908, 0x1401, px);
  BindFramebuffer(0x8CA8, (unsigned)rfb); BindBuffer(0x88EB, (unsigned)pbo); PixelStorei(0x0D05, align); PixelStorei(0x0D02, rowlen); PixelStorei(0x0D03, skipr); PixelStorei(0x0D04, skipp);
  char path[700], tmp[720];
  if (latest) snprintf(path, sizeof path, "%s", latest); else snprintf(path, sizeof path, "%s/frame_%05lu.ppm", dir, n);
  snprintf(tmp, sizeof tmp, "%s.part", path);
  FILE *f = fopen(tmp, "wb");
  if (f) {
    unsigned char *row = malloc((size_t)E.w * 3);
    fprintf(f, "P6\n%d %d\n255\n", E.w, E.h);
    for (int y = E.h - 1; y >= 0; y--) {
      for (int x = 0; x < E.w; x++) memcpy(row + (size_t)x * 3, px + ((size_t)y * (size_t)E.w + (size_t)x) * 4, 3);
      fwrite(row, 3, (size_t)E.w, f);
    }
    free(row);
    fclose(f);
    rename(tmp, path);                           /* readers never see a half-written frame */
  }
  free(px);
}
API(GDI32, SwapBuffers) {
  if (!t_cur) RET(1);
  save_frame();
  g_frames++;
  rt_frames_presented = g_frames; rt_present_tid = (unsigned)w32_GetCurrentThreadId();
  double rate = rt_guest_clock_frame();
  if (g_frames == 1 || g_frames % 100 == 0) {
    static struct timespec prev;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double dt = (double)(now.tv_sec - prev.tv_sec) + (double)(now.tv_nsec - prev.tv_nsec) / 1e9;
    if (g_frames == 1 || dt <= 0) glog("frames presented: %lu", g_frames);
    else glog("frames presented: %lu (%.1f per second over the last 100; the program's clock runs at %.2f of real time)", g_frames, 100.0 / dt, rate);
    prev = now;
  }
  E.SwapBuffers(E.dpy, t_cur->surf);
  RET(1);
}
API(OPENGL32, wglSwapBuffers) { imp_GDI32_SwapBuffers(c); }
API(OPENGL32, wglSwapLayerBuffers) { imp_GDI32_SwapBuffers(c); }
