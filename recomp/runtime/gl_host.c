/* OpenGL for the recompiled program. The program talks to opengl32.dll: WGL functions to
 * create contexts and the gl* functions themselves. Here the WGL part is rebuilt on the
 * host's EGL with an off-screen surface, and gl* calls go to the host OpenGL library
 * through the generated thunks in gl_thunks.c. Frames can be saved for inspection:
 * RECOMP_FRAME_DIR=<dir> writes frame_NNNNN.ppm files. */
#include <sys/resource.h>
#include "win32_ext.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Two ways to get an OpenGL context from the host:
 *  - EGL with an off-screen surface (Linux: Mesa; which driver is underneath is the machine's choice,
 *    for example llvmpipe or zink = OpenGL on Vulkan);
 *  - OSMesa (Android): Mesa's zink driver built as libOSMesa.so turns the program's OpenGL into Vulkan
 *    calls for the device's Vulkan driver, and hands each finished frame back as pixels, which the
 *    application shows in its window (rt_present_hook). */
typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
static struct {
  int tried, ok, w, h, osmesa, gles, vkr;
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
  /* OSMesa */
  void *(*OsCreate)(const int *, void *);
  unsigned char (*OsMakeCurrent)(void *, void *, unsigned, int, int);
  void (*OsDestroy)(void *);
  void (*OsPixelStore)(int, int);
  void *(*OsGetProcAddress)(const char *);
  void (*Finish)(void);
  void (*DrawBuffer)(unsigned); void (*ReadBuffer)(unsigned); void (*DrawBuffers)(int, const unsigned *);
} E;
int rt_gl_selftest_wrong = -1;                                      /* the self-test below: -1 not run, else the number of checks that failed */
void (*rt_present_hook)(const unsigned char *rgba, int w, int h);   /* set by the application: shows a finished frame (rows top to bottom) */

#define GMAGIC 0x474C4358u
typedef struct GCtx { uint32_t magic; EGLContext ctx; EGLSurface surf; int announced, modern; unsigned char *px; } GCtx;
static int g_selftested;
static __thread GCtx *t_cur;
static __thread uint64_t t_dc;

extern int rt_prof_on, rt_exec_guard;
extern unsigned long rt_exec_requests;
extern __thread uint64_t rt_prof_ns[2];
extern __thread unsigned long rt_prof_calls[2];
static void glog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void glog(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  fprintf(stderr, "[gl] "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
  va_end(ap);
}

/* OSMesa's window has one colour buffer, the program asks for the back buffer of a double-buffered one. */
static unsigned os_buf(unsigned b) { return b == 0x0405 || b == 0x0402 ? 0x0404 : b; }       /* BACK, BACK_LEFT -> FRONT */
static void os_DrawBuffer(unsigned b) { E.DrawBuffer(os_buf(b)); }
static void os_ReadBuffer(unsigned b) { E.ReadBuffer(os_buf(b)); }
static void os_DrawBuffers(int n, const unsigned *b) {
  unsigned t[16];
  if (n < 0 || n > 16 || !b) { E.DrawBuffers(n, b); return; }
  for (int i = 0; i < n; i++) t[i] = os_buf(b[i]);
  E.DrawBuffers(n, t);
}

void *gl_sym(const char *name);
/* runtime/vkr.c: the renderer written on Vulkan (no OpenGL library under the program) */
int vkr_init(void *vulkan_library, int width, int height);
void *vkr_sym(const char *name);
void vkr_pack_set(const void *data, size_t size);
int vkr_present(uint8_t *rgba_top_down);
int vkr_device(char *name, int cap, unsigned *vendor);
void vkr_report(const char *when);
int vkr_direct(void);
int vkr_device_type(unsigned *loader_version, unsigned *device_version);
#include "gl_es.h"
#include "vk_version.h"

static void (*g_vk_report)(const char *);
static int (*g_vk_device)(char *, int, unsigned *);
/* The device that draws: its name, and its type (1 integrated GPU, 2 discrete, 3 virtual, 4 CPU); -1 unknown.
 * With Mesa it is the Vulkan device behind OpenGL; with the device's own OpenGL ES it is what that library calls itself. */
int rt_gl_device(char *name, int cap, unsigned *vendor) {
  if (E.vkr) {
    if (vkr_device(name, cap, vendor)) return -1;
    int type = vkr_device_type(0, 0);                    /* as Vulkan gives it; what draws on the main processor is told by its name too */
    return strstr(name, "SwiftShader") || strstr(name, "llvmpipe") || strstr(name, "lavapipe") ? 4 : type >= 1 && type <= 4 ? type : 1;
  }
  if (E.gles) {
    if (!G.ready) return -1;
    snprintf(name, (size_t)cap, "%s", G.renderer);
    if (vendor) *vendor = 0;
    return strstr(G.renderer, "SwiftShader") || strstr(G.renderer, "llvmpipe") || strstr(G.renderer, "softpipe") ? 4 : 1;
  }
  return g_vk_device ? g_vk_device(name, cap, vendor) : -1;
}
/* which of the two ways draws: 1 the device's own OpenGL ES, 0 Mesa (OpenGL on Vulkan, or desktop OpenGL) */
int rt_gl_is_es(void) { return E.gles; }
/* 1 when the renderer written on Vulkan draws (runtime/vkr.c): then there is no OpenGL library and no Mesa in use */
int rt_gl_is_vkr(void) { return E.vkr; }
/* shaders of the program the device's OpenGL ES compiler refused, and how many it was given */
unsigned long rt_gl_es_shaders(unsigned long *failed) { if (failed) *failed = G.shader_fail; return G.shaders; }
/* For the app: the Vulkan versions found (0 when not looked at), the lowest one accepted, and whether Mesa was left
 * out because the device's version is lower. Versions are major << 22 | minor << 12 | patch. */
int rt_gl_vulkan(unsigned *loader, unsigned *device, unsigned *min) {
  if (loader) *loader = g_vk_loader;
  if (device) *device = g_vk_dev;
  if (min) *min = g_vk_min;
  return !g_vk_probed ? -1 : g_vk_too_old ? 0 : 1;
}
static int osmesa_init(void) {
  const char *lib = getenv("RECOMP_OSMESA");
  if (!lib || !*lib) return 0;
  void *vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (!vk) vk = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!vk) { glog("no Vulkan library on this device: %s", dlerror()); return 0; }
  const char *how = getenv("RECOMP_GALLIUM");
  if ((!how || !*how || !strcmp(how, "zink")) && !vk_version_ok(vk)) return 0;   /* Mesa is going to draw through Vulkan: only with the wanted version */
  const char *pass = getenv("RECOMP_VKPASS");            /* vk_pass.c: sits between Mesa and the Vulkan library */
  if (pass && *pass && strcmp(pass, "0")) {
    void *h = dlopen(pass, RTLD_NOW | RTLD_LOCAL);
    int (*init)(void *) = h ? (int (*)(void *))dlsym(h, "vkpass_init") : 0;
    if (init && init(vk)) { vk = h; g_vk_report = (void (*)(const char *))dlsym(h, "vkpass_report"); g_vk_device = (int (*)(char *, int, unsigned *))dlsym(h, "vkpass_device"); }
    else glog("the Vulkan pass-through %s is not in use: %s", pass, h ? "it lacks its entry" : dlerror());
  }
  char hex[32];
  snprintf(hex, sizeof hex, "%lx", (unsigned long)(uintptr_t)vk);
  setenv("VULKAN_PTR", hex, 1);                         /* this build of Mesa takes the Vulkan library handle from here */
  const char *drv = getenv("RECOMP_GALLIUM");             /* "softpipe": Mesa's own slow drawing, no Vulkan; for checks */
  setenv("GALLIUM_DRIVER", drv && *drv ? drv : "zink", 1);
  E.lib_gl = dlopen(lib, RTLD_NOW | RTLD_GLOBAL);
  if (!E.lib_gl) { glog("cannot load %s: %s", lib, dlerror()); return 0; }
  E.OsCreate = dlsym(E.lib_gl, "OSMesaCreateContextAttribs");
  E.OsMakeCurrent = dlsym(E.lib_gl, "OSMesaMakeCurrent");
  E.OsDestroy = dlsym(E.lib_gl, "OSMesaDestroyContext");
  E.OsPixelStore = dlsym(E.lib_gl, "OSMesaPixelStore");
  E.OsGetProcAddress = dlsym(E.lib_gl, "OSMesaGetProcAddress");
  E.Finish = dlsym(E.lib_gl, "glFinish");
  E.DrawBuffer = dlsym(E.lib_gl, "glDrawBuffer"); E.ReadBuffer = dlsym(E.lib_gl, "glReadBuffer"); E.DrawBuffers = dlsym(E.lib_gl, "glDrawBuffers");
  if (!E.OsCreate || !E.OsMakeCurrent || !E.OsDestroy || !E.OsPixelStore || !E.Finish) { glog("%s lacks the OSMesa functions", lib); return 0; }
  E.osmesa = 1;
  glog("OSMesa ready (OpenGL on Vulkan, zink), frame %dx%d", E.w, E.h);
  return 1;
}

/* An OpenGL ES context: 3.2, else 3.1, else 3.0; with the library's messages about refused calls when it offers them. */
static EGLContext gles_ctx(EGLContext share) {
  static const int tries[][2] = {{2, 1}, {2, 0}, {1, 1}, {1, 0}, {0, 1}, {0, 0}, {-1, 0}};
  EGLContext c = 0;
  for (unsigned i = 0; i < sizeof tries / sizeof tries[0] && !c; i++) {
    int at[8], k = 0;
    at[k++] = 0x3098; at[k++] = 3;                                      /* EGL_CONTEXT_CLIENT_VERSION / major version */
    if (tries[i][0] >= 0) { at[k++] = 0x30FB; at[k++] = tries[i][0]; }  /* minor version */
    if (tries[i][1]) { at[k++] = 0x30FC; at[k++] = 1; }                 /* EGL_CONTEXT_FLAGS_KHR: debug */
    at[k] = 0x3038;
    c = E.CreateContext(E.dpy, E.cfg, share, at);
  }
  return c;
}
/* The device's own OpenGL ES 3 (gl_es.h): EGL with an off-screen surface, as below, but the ES library. */
static int gles_init(void) {
  const char *egls[] = {"libEGL.so", "libEGL.so.1", 0}, *gls[] = {"libGLESv3.so", "libGLESv2.so.2", "libGLESv2.so", 0};
  void *egl = 0, *gl = 0;
  for (int i = 0; egls[i] && !egl; i++) egl = dlopen(egls[i], RTLD_NOW | RTLD_GLOBAL);
  for (int i = 0; gls[i] && !gl; i++) gl = dlopen(gls[i], RTLD_NOW | RTLD_GLOBAL);
  if (!egl || !gl) { glog("OpenGL ES: no %s library on this device: %s", egl ? "OpenGL ES" : "EGL", dlerror()); return 0; }
  E.lib_egl = egl;
#define S(n) E.n = dlsym(E.lib_egl, "egl" #n)
  S(GetDisplay); S(GetPlatformDisplay); S(Initialize); S(BindAPI); S(ChooseConfig); S(CreatePbufferSurface);
  S(CreateContext); S(MakeCurrent); S(DestroyContext); S(SwapBuffers); S(GetProcAddress); S(GetError);
#undef S
#ifndef __ANDROID__
  if (E.GetPlatformDisplay && !getenv("RECOMP_EGL_DEFAULT")) E.dpy = E.GetPlatformDisplay(0x31DD, 0, 0);   /* a machine without a screen: EGL_PLATFORM_SURFACELESS_MESA */
#endif
  if (!E.dpy) E.dpy = E.GetDisplay(0);
  int major = 0, minor = 0;
  if (!E.dpy || !E.Initialize(E.dpy, &major, &minor)) { glog("OpenGL ES: EGL did not initialize (error %#x)", E.GetError()); return 0; }
  if (!E.BindAPI(0x30A0)) { glog("OpenGL ES: EGL refuses the ES interface (error %#x)", E.GetError()); return 0; }     /* EGL_OPENGL_ES_API */
  /* off-screen, OpenGL ES 3, RGBA8; depth 24 + stencil 8, else depth 16, else none (the program draws its 3D into its own framebuffers) */
  static const int depth[][2] = {{24, 8}, {24, 0}, {16, 0}, {0, 0}};
  int n = 0;
  for (unsigned i = 0; i < 4 && n < 1; i++) {
    const int want[] = {0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, depth[i][0], 0x3026, depth[i][1], 0x3038};
    if (!E.ChooseConfig(E.dpy, want, &E.cfg, 1, &n)) n = 0;
    if (n >= 1 && i) glog("OpenGL ES: the off-screen surface has depth %d, stencil %d bits", depth[i][0], depth[i][1]);
  }
  if (n < 1) { glog("OpenGL ES: no usable EGL config for OpenGL ES 3 (error %#x)", E.GetError()); return 0; }
  E.lib_gl = gl;
  E.Finish = dlsym(gl, "glFinish"); E.ReadBuffer = dlsym(gl, "glReadBuffer"); E.DrawBuffers = dlsym(gl, "glDrawBuffers");
  if (!E.Finish || !E.ReadBuffer) { glog("OpenGL ES: the library is older than OpenGL ES 3"); E.lib_gl = 0; return 0; }
  EGLContext probe = gles_ctx(0);                        /* can this device make an OpenGL ES 3 context at all? */
  if (!probe) { glog("OpenGL ES: no OpenGL ES 3 context on this device (EGL error %#x)", E.GetError()); E.lib_gl = 0; return 0; }
  E.DestroyContext(E.dpy, probe);
  E.gles = 1;
  glog("OpenGL ES ready (the device's own library, no Mesa), EGL %d.%d, frame %dx%d", major, minor, E.w, E.h);
  return 1;
}

/* The renderer written on Vulkan: needs Vulkan 1.3 and the game's shaders made ahead of time (RECOMP_VKPACK, a file
 * written by ci/shader_pack.py; inside the Android package it is read where it is). */
static int vkr_host_init(void) {
  const char *pack = getenv("RECOMP_VKPACK");
  if (!pack || !*pack) { glog("the Vulkan renderer needs the shaders made ahead of time (RECOMP_VKPACK): not set"); return 0; }
  struct stat st;
  if (stat(pack, &st)) { glog("the shader pack %s is not there", pack); return 0; }
  const XEmbed *e = x_embed_find((uint64_t)st.st_dev, (uint64_t)st.st_ino);
  size_t size = e ? (size_t)e->size : (size_t)st.st_size;
  uint8_t *data = malloc(size ? size : 1);
  int fd = open(e ? e->box : pack, O_RDONLY | O_CLOEXEC);
  int64_t got = -1;
  if (fd >= 0 && data) {
    if (e) got = x_embed_pread(e, fd, data, size, 0);
    else { got = 0; for (ssize_t k; (size_t)got < size && (k = read(fd, data + got, size - (size_t)got)) > 0;) got += k; }
  }
  if (fd >= 0) close(fd);
  if (got != (int64_t)size) { glog("the shader pack %s could not be read (%lld of %zu bytes)", pack, (long long)got, size); free(data); return 0; }
  const char *lib = getenv("RECOMP_VULKAN_LIB");
  void *vk = lib && *lib ? dlopen(lib, RTLD_NOW | RTLD_LOCAL) : 0;
  if (!vk) vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (!vk) vk = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!vk) { glog("no Vulkan library on this device: %s", dlerror()); free(data); return 0; }
  if (!vkr_init(vk, E.w, E.h)) { free(data); return 0; }
  vkr_pack_set(data, size);                               /* kept for as long as the program runs */
  E.vkr = 1;
  { unsigned lv = 0, dv = 0; vkr_device_type(&lv, &dv); g_vk_loader = lv; g_vk_dev = dv; g_vk_min = 1u << 22 | 3u << 12; g_vk_probed = 1; g_vk_too_old = 0; }   /* what rt_gl_vulkan answers */
  glog("drawing with the renderer written on Vulkan (runtime/vkr.c): no Mesa, no OpenGL library, shaders from %s (%zu bytes%s)", pack, size, e ? ", read inside the package" : "");
  return 1;
}
static int egl_init(void) {
  if (E.tried) return E.ok;
  E.tried = 1;
  E.w = getenv("RECOMP_WIDTH") ? atoi(getenv("RECOMP_WIDTH")) : 1280;
  E.h = getenv("RECOMP_HEIGHT") ? atoi(getenv("RECOMP_HEIGHT")) : 720;
  const char *gfx = getenv("RECOMP_GFX");                /* "gles": the device's own OpenGL ES; anything else: Mesa on Vulkan */
  int es_first = gfx && !strcmp(gfx, "gles");
  if (gfx && !strcmp(gfx, "vulkan")) {                   /* "vulkan": the renderer written on Vulkan */
    if (vkr_host_init()) { E.ok = 1; return 1; }
    glog("the renderer written on Vulkan is not usable here: going on with Mesa");
  }
  if (es_first) {
    if (gles_init()) { E.ok = 1; return 1; }
    glog("OpenGL ES is not usable here: going on with Mesa");
  }
  if (getenv("RECOMP_OSMESA")) {
    E.ok = osmesa_init();
    if (!E.ok && !es_first) {                              /* no Vulkan of the wanted version, or Mesa did not load */
      glog("Mesa on Vulkan is not usable here: going on with the device's own OpenGL ES");
      if (gles_init()) E.ok = 1;
    }
    return E.ok;
  }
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

/* does the library under the program have this function? (what wglGetProcAddress answers) */
static int gl_has(const char *name) {
  if (!egl_init()) return 0;
  if (E.vkr) return !strncmp(name, "gl", 2);                         /* every name gets an answer; what the renderer lacks says so when it is called */
  if (E.gles) return es_sym(name) != 0 || !es_vendor_name(name);     /* every OpenGL 3.3 name gets an answer; extension names only when the device has them */
  return gl_sym(name) != 0;
}
void *gl_sym(const char *name) {
  void *p = 0;
  if (!egl_init()) return 0;
  if (E.vkr) return vkr_sym(name);
  if (E.gles) {
    p = es_sym(name);
    if (!p) {
      G.ignored++;
      if (es_once(name)) glog("OpenGL ES: %s has no counterpart: calls to it do nothing", name);
      p = (void *)es_nop0;
    }
    return p;
  }
  if (E.osmesa) {
    if (!strcmp(name, "glDrawBuffer")) return (void *)os_DrawBuffer;
    if (!strcmp(name, "glReadBuffer")) return (void *)os_ReadBuffer;
    if (!strcmp(name, "glDrawBuffers") || !strcmp(name, "glDrawBuffersARB")) return (void *)os_DrawBuffers;
  }
  if (E.lib_gl) p = dlsym(E.lib_gl, name);
  if (!p && E.GetProcAddress) p = E.GetProcAddress(name);
  if (!p && E.OsGetProcAddress) p = E.OsGetProcAddress(name);
  return p;
}

/* A small scene of the runtime's own, drawn once in the program's first modern context before the program draws
   anything: it tells whether the OpenGL library under the program can draw at all on this device. */
static void gl_selftest(void) {
  #define F(ret, name, args) ret (*name) args = (ret (*) args)gl_sym("gl" #name); if (!name) { glog("self-test: gl" #name " is missing"); return; }
  F(void, ClearColor, (float, float, float, float)) F(void, Clear, (unsigned)) F(void, ReadPixels, (int, int, int, int, unsigned, unsigned, void *))
  F(unsigned, CreateShader, (unsigned)) F(void, ShaderSource, (unsigned, int, const char **, const int *)) F(void, CompileShader, (unsigned))
  F(void, GetShaderiv, (unsigned, unsigned, int *)) F(void, GetShaderInfoLog, (unsigned, int, int *, char *)) F(unsigned, CreateProgram, (void))
  F(void, AttachShader, (unsigned, unsigned)) F(void, LinkProgram, (unsigned)) F(void, GetProgramiv, (unsigned, unsigned, int *))
  F(void, UseProgram, (unsigned)) F(int, GetUniformLocation, (unsigned, const char *)) F(void, Uniform1i, (int, int)) F(void, Uniform4f, (int, float, float, float, float))
  F(void, GenVertexArrays, (int, unsigned *)) F(void, BindVertexArray, (unsigned)) F(void, DeleteVertexArrays, (int, const unsigned *))
  F(void, GenBuffers, (int, unsigned *)) F(void, BindBuffer, (unsigned, unsigned)) F(void, BufferData, (unsigned, intptr_t, const void *, unsigned)) F(void, DeleteBuffers, (int, const unsigned *))
  F(void, VertexAttribPointer, (unsigned, int, unsigned, unsigned char, int, const void *)) F(void, EnableVertexAttribArray, (unsigned)) F(void, BindAttribLocation, (unsigned, unsigned, const char *))
  F(void, DrawArrays, (unsigned, int, int)) F(void, DrawElements, (unsigned, int, unsigned, const void *)) F(void, DrawElementsBaseVertex, (unsigned, int, unsigned, const void *, int))
  F(void, GenTextures, (int, unsigned *)) F(void, BindTexture, (unsigned, unsigned)) F(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *))
  F(void, CompressedTexImage2D, (unsigned, int, unsigned, int, int, int, int, const void *)) F(void, TexParameteri, (unsigned, unsigned, int)) F(void, DeleteTextures, (int, const unsigned *))
  F(void, GenFramebuffers, (int, unsigned *)) F(void, BindFramebuffer, (unsigned, unsigned)) F(void, FramebufferTexture2D, (unsigned, unsigned, unsigned, unsigned, int))
  F(unsigned, CheckFramebufferStatus, (unsigned)) F(void, DeleteFramebuffers, (int, const unsigned *)) F(void, BlitFramebuffer, (int, int, int, int, int, int, int, int, unsigned, unsigned))
  F(void, Viewport, (int, int, int, int)) F(unsigned, GetError, (void)) F(void, DeleteProgram, (unsigned)) F(void, DeleteShader, (unsigned))
  F(void, Enable, (unsigned)) F(void, Disable, (unsigned)) F(void, BlendFunc, (unsigned, unsigned)) F(void, GetIntegerv, (unsigned, int *)) F(const char *, GetStringi, (unsigned, unsigned))
  #undef F
  int W = E.w, H = E.h;
  unsigned char px[4];
  char line[900]; int ln = 0;
  #define SHOW(what, er, eg, eb) do { memset(px, 0, 4); E.Finish(); ReadPixels(W / 2, H / 2, 1, 1, 0x1908, 0x1401, px); \
    ln += snprintf(line + ln, sizeof line - (size_t)ln, "%s %s (%d,%d,%d wanted %d,%d,%d); ", what, \
                   abs(px[0] - (er)) < 6 && abs(px[1] - (eg)) < 6 && abs(px[2] - (eb)) < 6 ? "ok" : "WRONG", px[0], px[1], px[2], er, eg, eb); } while (0)
  while (GetError()) {}
  int next = 0; GetIntegerv(0x821D, &next);
  { char row[300]; int rn = 0;                              /* the extension list, to compare devices */
    glog("extensions: %d", next);
    for (int i = 0; i < next; i++) {
      const char *e = GetStringi(0x1F03, (unsigned)i); if (!e) continue;
      if (!strncmp(e, "GL_", 3)) e += 3;
      if (rn + (int)strlen(e) + 2 > 270) { glog("ext: %s", row); rn = 0; }
      rn += snprintf(row + rn, sizeof row - (size_t)rn, "%s ", e);
    }
    if (rn) glog("ext: %s", row);
  }
  Viewport(0, 0, W, H);
  ClearColor(0.2f, 0.4f, 0.6f, 1.0f); Clear(0x4000);
  SHOW("window cleared", 51, 102, 153);
  static const char *vs = "#version 330 core\nin vec2 pos; out vec2 uv;\nvoid main() { uv = pos * 0.5 + 0.5; gl_Position = vec4(pos, 0.0, 1.0); }\n";
  static const char *fs = "#version 330 core\nuniform int mode; uniform vec4 col; uniform sampler2D tex; in vec2 uv; out vec4 o;\n"
                          "void main() { o = mode == 0 ? col : texture(tex, uv) * col; }\n";
  unsigned v = CreateShader(0x8B31), f = CreateShader(0x8B30), p = CreateProgram();
  int okv = 0, okf = 0, okp = 0;
  ShaderSource(v, 1, &vs, 0); CompileShader(v); GetShaderiv(v, 0x8B81, &okv);
  ShaderSource(f, 1, &fs, 0); CompileShader(f); GetShaderiv(f, 0x8B81, &okf);
  AttachShader(p, v); AttachShader(p, f); BindAttribLocation(p, 0, "pos"); LinkProgram(p); GetProgramiv(p, 0x8B82, &okp);
  if (!okv || !okf || !okp) {
    char info[300] = ""; GetShaderInfoLog(okv ? f : v, sizeof info, 0, info);
    glog("self-test: shaders: vertex %d fragment %d link %d: %.200s", okv, okf, okp, info);
  }
  static const float verts[] = {9, 9, -1, -1, 3, -1, -1, 3};            /* the first vertex is skipped by the draws below */
  static const unsigned short idx[] = {0, 1, 2};
  unsigned vao = 0, vbo = 0, ibo = 0, tex[4] = {0, 0, 0, 0}, fbo = 0;
  GenVertexArrays(1, &vao); BindVertexArray(vao);
  GenBuffers(1, &vbo); BindBuffer(0x8892, vbo); BufferData(0x8892, sizeof verts, verts, 0x88E4);
  GenBuffers(1, &ibo); BindBuffer(0x8893, ibo); BufferData(0x8893, sizeof idx, idx, 0x88E4);
  VertexAttribPointer(0, 2, 0x1406, 0, 8, (void *)0); EnableVertexAttribArray(0);
  UseProgram(p);
  int umode = GetUniformLocation(p, "mode"), ucol = GetUniformLocation(p, "col");
  Uniform1i(GetUniformLocation(p, "tex"), 0);
  Uniform1i(umode, 0); Uniform4f(ucol, 1.0f, 0.5f, 0.0f, 1.0f);
  DrawArrays(4, 1, 3);
  SHOW("plain colour, glDrawArrays", 255, 128, 0);
  Uniform4f(ucol, 0.0f, 1.0f, 0.5f, 1.0f);
  DrawElementsBaseVertex(4, 3, 0x1403, (void *)0, 1);
  SHOW("glDrawElementsBaseVertex", 0, 255, 128);
  GenTextures(4, tex);
  static const unsigned char rgba[16] = {200, 100, 50, 255, 200, 100, 50, 255, 200, 100, 50, 255, 200, 100, 50, 255};
  BindTexture(0x0DE1, tex[0]); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401, rgba);
  Uniform1i(umode, 1); Uniform4f(ucol, 1.0f, 1.0f, 1.0f, 1.0f);
  DrawArrays(4, 1, 3);
  SHOW("texture", 200, 100, 50);
  static const unsigned char dxt1[8] = {0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0};                          /* one red block */
  static const unsigned char dxt5[16] = {255, 255, 0, 0, 0, 0, 0, 0, 0x1F, 0x00, 0x1F, 0x00, 0, 0, 0, 0};   /* one blue block */
  BindTexture(0x0DE1, tex[1]); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  CompressedTexImage2D(0x0DE1, 0, 0x83F1, 4, 4, 0, 8, dxt1);
  DrawArrays(4, 1, 3);
  SHOW("DXT1 texture", 255, 0, 0);
  BindTexture(0x0DE1, tex[2]); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  CompressedTexImage2D(0x0DE1, 0, 0x83F3, 4, 4, 0, 16, dxt5);
  DrawArrays(4, 1, 3);
  SHOW("DXT5 texture", 0, 0, 255);
  unsigned e1 = GetError();
  /* a framebuffer of the program's kind: draw into a texture, then copy it to the window */
  BindTexture(0x0DE1, tex[3]); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  TexImage2D(0x0DE1, 0, 0x8058, W, H, 0, 0x1908, 0x1401, 0);
  GenFramebuffers(1, &fbo); BindFramebuffer(0x8D40, fbo); FramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, tex[3], 0);
  unsigned st = CheckFramebufferStatus(0x8D40);
  ClearColor(0, 0, 0, 0); Clear(0x4000);
  BindTexture(0x0DE1, tex[0]);
  Enable(0x0BE2); BlendFunc(0x0302, 0x0303);
  Uniform4f(ucol, 0.5f, 1.0f, 1.0f, 0.5f);
  DrawArrays(4, 1, 3);                                                   /* (100,100,50) at half strength over black */
  Disable(0x0BE2); BlendFunc(1, 0);
  SHOW(st == 0x8CD5 ? "blended draw into a texture" : "blended draw into a texture (framebuffer INCOMPLETE)", 50, 50, 25);
  BindFramebuffer(0x8CA9, 0); ClearColor(0, 0, 0, 1); Clear(0x4000);
  BlitFramebuffer(0, 0, W, H, 0, 0, W, H, 0x4000, 0x2600);
  BindFramebuffer(0x8D40, 0);
  SHOW("copied to the window", 50, 50, 25);
  unsigned e2 = GetError();
  UseProgram(0); BindVertexArray(0); BindBuffer(0x8892, 0); BindTexture(0x0DE1, 0);
  DeleteVertexArrays(1, &vao); DeleteBuffers(1, &vbo); DeleteBuffers(1, &ibo); DeleteTextures(4, tex); DeleteFramebuffers(1, &fbo);
  DeleteProgram(p); DeleteShader(v); DeleteShader(f);
  ClearColor(0, 0, 0, 0); Clear(0x4000);
  E.Finish();
  while (GetError()) {}
  glog("self-test: %sOpenGL errors %#x %#x", line, e1, e2);
  rt_gl_selftest_wrong = 0;
  for (const char *q = line; (q = strstr(q, "WRONG")); q += 5) rt_gl_selftest_wrong++;
  if (g_vk_report) g_vk_report("after the self-test");
  #undef SHOW
}

/* version 0.0: whatever the host gives by default */
static GCtx *ctx_new(GCtx *share, int major, int minor, int core, int debug) {
  if (!egl_init()) return 0;
  GCtx *g = calloc(1, sizeof *g);
  g->magic = GMAGIC;
  if (E.vkr) {                                           /* one renderer for the whole program: a context is only its picture buffer */
    (void)share; (void)major; (void)minor; (void)core; (void)debug;
    g->px = calloc((size_t)E.w * (size_t)E.h, 4);
    return g;
  }
  if (E.osmesa) {
    int at[20], n = 0;
    at[n++] = 0x22; at[n++] = 0x1908;                    /* OSMESA_FORMAT = RGBA */
    at[n++] = 0x30; at[n++] = 24; at[n++] = 0x31; at[n++] = 8; at[n++] = 0x32; at[n++] = 0;   /* depth, stencil, accumulation bits */
    if (major) {
      at[n++] = 0x33; at[n++] = core ? 0x34 : 0x35;      /* OSMESA_PROFILE: core / compatibility */
      at[n++] = 0x36; at[n++] = major; at[n++] = 0x37; at[n++] = minor;
    }
    at[n] = 0;
    g->ctx = E.OsCreate(at, share ? share->ctx : 0);
    if (!g->ctx) { glog("context creation failed (OSMesa, OpenGL %d.%d)", major, minor); free(g); return 0; }
    g->px = calloc((size_t)E.w * (size_t)E.h, 4);
    return g;
  }
  if (E.gles) {
    g->ctx = gles_ctx(share ? share->ctx : 0);
    if (!g->ctx) { glog("context creation failed (OpenGL ES 3, EGL error %#x)", E.GetError()); free(g); return 0; }
    const int sa[] = {0x3057, E.w, 0x3056, E.h, 0x3038};
    g->surf = E.CreatePbufferSurface(E.dpy, E.cfg, sa);
    if (!g->surf) { glog("off-screen surface creation failed (EGL error %#x)", E.GetError()); free(g); return 0; }
    g->px = calloc((size_t)E.w * (size_t)E.h, 4);
    return g;
  }
  int attrs[12], n = 0;
  if (major) {
    attrs[n++] = 0x3098; attrs[n++] = major; attrs[n++] = 0x30FB; attrs[n++] = minor;
    if (major > 3 || (major == 3 && minor >= 2)) { attrs[n++] = 0x30FD; attrs[n++] = core ? 1 : 2; }
    if (debug) { attrs[n++] = 0x31B1; attrs[n++] = 1; }
  }
  attrs[n] = 0x3038;
  g->ctx = E.CreateContext(E.dpy, E.cfg, share ? share->ctx : 0, attrs);
  if (!g->ctx) { glog("context creation failed (EGL error %#x)", E.GetError()); free(g); return 0; }
  const int sa[] = {0x3057, E.w, 0x3056, E.h, 0x3038};
  g->surf = E.CreatePbufferSurface(E.dpy, E.cfg, sa);
  if (!g->surf) { glog("off-screen surface creation failed (EGL error %#x)", E.GetError()); free(g); return 0; }
  return g;
}
static int ctx_bind(GCtx *g) {
  if (E.vkr) return 1;
  if (E.osmesa) {
    if (!g) return 1;                                    /* OSMesa cannot unbind; the next bind replaces it */
    if (!E.OsMakeCurrent(g->ctx, g->px, 0x1401, E.w, E.h)) return 0;
    E.OsPixelStore(0x11, 0);                             /* OSMESA_Y_UP off: rows top to bottom, as a window buffer wants them */
    return 1;
  }
  return g ? (int)E.MakeCurrent(E.dpy, g->surf, g->surf, g->ctx) : (int)E.MakeCurrent(E.dpy, 0, 0, 0);
}
static void ctx_free(GCtx *g) {
  if (E.vkr) { free(g->px); g->px = 0; return; }
  if (E.osmesa) { E.OsDestroy(g->ctx); free(g->px); g->px = 0; }
  else E.DestroyContext(E.dpy, g->ctx);
}
static int host_err(void) { return E.osmesa || E.vkr || !E.GetError ? 0 : E.GetError(); }
static GCtx *ctx_of(uint64_t h) { GCtx *g = P(h); return h > 0x10000 && !(h & 7) && g->magic == GMAGIC ? g : 0; }

API(OPENGL32, wglCreateContext) {
  GCtx *g = ctx_new(0, 0, 0, 0, 0);
  if (!g) g = ctx_new(0, 3, 3, 1, 0);
  glog("wglCreateContext -> %s", g ? "ok" : "failed");
  RET(g);
}
API(OPENGL32, wglCreateContextAttribsARB) {
  int major = 1, minor = 0, profile = 0, flags = 0;
  for (const int32_t *a = P(A2); a && a[0]; a += 2) {
    if (a[0] == 0x2091) major = a[1]; else if (a[0] == 0x2092) minor = a[1];
    else if (a[0] == 0x9126) profile = a[1]; else if (a[0] == 0x2094) flags = a[1];
  }
  GCtx *g = ctx_new(ctx_of(A1), major, minor, !(profile & 2), flags & 2);
  if (g && major >= 3) g->modern = 1;
  glog("wglCreateContextAttribsARB %d.%d profile %#x flags %#x -> %s", major, minor, profile, flags, g ? "ok" : "failed");
  RET(g);
}
API(OPENGL32, wglMakeCurrent) {
  GCtx *g = ctx_of(A1);
  if (!E.ok) RET(g == 0);
  if (!g) { ctx_bind(0); t_cur = 0; t_dc = 0; RET(1); }
  if (!ctx_bind(g)) { glog("wglMakeCurrent failed (host error %#x)", host_err()); RET(0); }
  t_cur = g; t_dc = A0;
  if (!g->announced) {
    g->announced = 1;
    if (E.gles) es_setup();
    const char *(*gs)(unsigned) = gl_sym("glGetString");
    if (gs) glog("OpenGL on the host: %s | %s | %s", gs(0x1F02), gs(0x1F01), gs(0x1F00));   /* version, renderer, vendor */
    if (g->modern && !g_selftested && !E.vkr && !getenv("RECOMP_NO_SELFTEST")) { g_selftested = 1; gl_selftest(); }   /* the self-test hands GLSL text to a compiler; the Vulkan renderer has none (its own test: tests/vkr) */
  }
  RET(1);
}
API(OPENGL32, wglDeleteContext) {
  GCtx *g = ctx_of(A0);
  if (!g) RET(0);
  if (t_cur == g) { ctx_bind(0); t_cur = 0; }
  ctx_free(g);
  g->magic = 0;
  RET(1);
}
API(OPENGL32, wglGetCurrentContext) { RET(t_cur); }
API(OPENGL32, wglGetCurrentDC) { RET(t_dc); }
API(OPENGL32, wglShareLists) { RET(1); }
API(OPENGL32, wglGetProcAddress) {
  const char *name = P(A0);
  uint64_t r = 0;
  if (!strncmp(name, "wgl", 3) || gl_has(name)) r = x_proc_address(name);
  if (!r) glog("wglGetProcAddress: %s is not available", name);
  if (getenv("RECOMP_GL_MAP")) fprintf(stderr, "[glmap] proc %s %d\n", name, r != 0);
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
/* where the time of the call that presents a frame goes (RECOMP_PROFILE): [0] waiting for the graphics library to finish
 * drawing, [1] reading the finished image back, [2] handing it to the window, [3] saving a screenshot */
static double g_swap_s[4];
static time_t g_frame_saved;                  /* when save_frame last wrote a picture */
static double swap_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
extern unsigned long rt_frames_presented; extern unsigned rt_present_tid;   /* read by the message loop (win32_ext4.c) */
/* will save_frame write a picture file for this frame? (asked before the picture is fetched) */
static int frame_due(void) {
  static int have = -1, period;
  if (have < 0) { have = getenv("RECOMP_FRAME_DIR") || getenv("RECOMP_FRAME_LATEST"); const char *e = getenv("RECOMP_FRAME_PERIOD"); period = e && atoi(e) > 0 ? atoi(e) : 8; }
  if (!have) return 0;
  return g_frames < 2 || time(0) - g_frame_saved >= period;
}
static void save_frame(void) {
  const char *dir = getenv("RECOMP_FRAME_DIR");
  const char *latest = getenv("RECOMP_FRAME_LATEST");   /* one file, replaced each time (live sessions) */
  unsigned long n = g_frames;
  static time_t last;                           /* the first frames, then one every few seconds */
  static int period;
  if (!period) { const char *e = getenv("RECOMP_FRAME_PERIOD"); period = e && atoi(e) > 0 ? atoi(e) : 8; }
  time_t now = time(0);
  if ((!dir && !latest) || !(n < 2 || now - last >= period)) return;
  last = now; g_frame_saved = now;
  unsigned char *px = 0;
  int flip = 1;
  if (E.osmesa || E.gles || E.vkr) { px = t_cur->px; flip = 0; goto write; }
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
  px = malloc((size_t)E.w * (size_t)E.h * 4);
  ReadPixels(0, 0, E.w, E.h, 0x1908, 0x1401, px);
  BindFramebuffer(0x8CA8, (unsigned)rfb); BindBuffer(0x88EB, (unsigned)pbo); PixelStorei(0x0D05, align); PixelStorei(0x0D02, rowlen); PixelStorei(0x0D03, skipr); PixelStorei(0x0D04, skipp);
write:;
  char path[700], tmp[720];
  if (latest) snprintf(path, sizeof path, "%s", latest); else snprintf(path, sizeof path, "%s/frame_%05lu.ppm", dir, n);
  snprintf(tmp, sizeof tmp, "%s.part", path);
  FILE *f = fopen(tmp, "wb");
  if (f) {
    unsigned char *row = malloc((size_t)E.w * 3);
    fprintf(f, "P6\n%d %d\n255\n", E.w, E.h);
    for (int i = 0; i < E.h; i++) {
      int y = flip ? E.h - 1 - i : i;
      for (int x = 0; x < E.w; x++) memcpy(row + (size_t)x * 3, px + ((size_t)y * (size_t)E.w + (size_t)x) * 4, 3);
      fwrite(row, 3, (size_t)E.w, f);
    }
    free(row);
    fclose(f);
    rename(tmp, path);                           /* readers never see a half-written frame */
  }
  if (!E.osmesa && !E.gles && !E.vkr) free(px);
}
/* RECOMP_GL_MAP: what the library under the program answers where the program asked (numbers only), and the list of
 * its extensions; logged for the sessions that measure what a renderer of our own has to offer. */
static void gl_census_host(void) {
  static int done;
  if (!getenv("RECOMP_GL_MAP")) return;
  void (*gi)(unsigned, int *) = gl_sym("glGetIntegerv");
  void (*gf)(unsigned, float *) = gl_sym("glGetFloatv");
  const char *(*gs)(unsigned) = gl_sym("glGetString");
  const char *(*gsi)(unsigned, unsigned) = gl_sym("glGetStringi");
  unsigned (*ge)(void) = gl_sym("glGetError");
  uint32_t pn[96];
  if (!gi || !ge) return;
  while (ge()) { }
  int n = x_glmap_values("glGetIntegerv", pn, 96);
  for (int i = 0; i < n; i++) {
    int v[16]; for (int k = 0; k < 16; k++) v[k] = 0x7ffffff0;
    gi(pn[i], v);
    fprintf(stderr, "[glmap] int %#x %d %d %d %d%s\n", pn[i], v[0], v[1], v[2], v[3], ge() ? " (error)" : "");
    while (ge()) { }
  }
  n = gf ? x_glmap_values("glGetFloatv", pn, 96) : 0;
  for (int i = 0; i < n; i++) {
    float v[16]; for (int k = 0; k < 16; k++) v[k] = -12345.0f;
    gf(pn[i], v);
    fprintf(stderr, "[glmap] float %#x %g %g %g %g%s\n", pn[i], v[0], v[1], v[2], v[3], ge() ? " (error)" : "");
    while (ge()) { }
  }
  if (done) return;
  done = 1;
  n = gs ? x_glmap_values("glGetString", pn, 96) : 0;
  for (int i = 0; i < n; i++) { const char *t = gs(pn[i]); fprintf(stderr, "[glmap] string %#x %.300s\n", pn[i], t ? t : "(null)"); }
  while (ge()) { }
  int ne = 0; gi(0x821D, &ne);                             /* GL_NUM_EXTENSIONS */
  char line[900]; int o = 0;
  for (int i = 0; gsi && i < ne; i++) {
    const char *t = gsi(0x1F03, (unsigned)i);
    if (!t) continue;
    o += snprintf(line + o, sizeof line - (size_t)o, " %s", t);
    if (o > 760 || i == ne - 1) { fprintf(stderr, "[glmap] ext%s\n", line); o = 0; }
  }
  fprintf(stderr, "[glmap] ext-count %d\n", ne);
  while (ge()) { }
}
API(GDI32, SwapBuffers) {
  if (!t_cur) RET(1);
  const unsigned winbuf = E.gles ? 0x0405 : 0x0404;     /* the window's buffer to read: BACK with OpenGL ES, FRONT with OSMesa (it has one buffer) */
  if (E.vkr) {                                           /* the finished picture comes straight from the renderer, rows top to bottom */
    /* While the pictures go to the screen straight from the graphics processor (vkr_direct), the finished picture is read back to
       the main processor only when something here needs it: a screenshot, or the look every 500 frames. */
    int diag = g_frames < 3 || g_frames % 500 == 0;
    static unsigned long read_back;
    if (!vkr_direct() || diag || frame_due()) {
      double t0 = rt_prof_on > 0 ? swap_now() : 0;
      vkr_present(t_cur->px);
      read_back++;
      if (rt_prof_on > 0) g_swap_s[1] += swap_now() - t0;
    }
    if (diag) glog("frame %lu: pictures read back to the main processor so far: %lu%s", g_frames, read_back, vkr_direct() ? " (the others went to the screen straight from the graphics processor)" : " (every one: the main processor copies them to the window)");
    if (diag) {
      int lit = 0;
      for (int i = 0; i < 256; i++) { const unsigned char *q = t_cur->px + ((size_t)(E.h * (i / 16 * 2 + 1) / 32) * (size_t)E.w + (size_t)(E.w * (i % 16 * 2 + 1) / 32)) * 4; lit += q[0] > 8 || q[1] > 8 || q[2] > 8; }
      glog("frame %lu drawn by the Vulkan renderer: %d of 256 sampled points are not black", g_frames, lit);
      char when[40]; snprintf(when, sizeof when, "frame %lu", g_frames);
      vkr_report(when);
    }
  } else if (E.osmesa || E.gles) {
    /* The finished image is read back from the window's framebuffer into the context's pixel buffer
     * (rows top to bottom). The program's own bindings are put back afterwards. */
    static void (*GetIntegerv)(unsigned, int *); static void (*BindFramebuffer)(unsigned, unsigned); static void (*BindBuffer)(unsigned, unsigned);
    static void (*PixelStorei)(unsigned, int); static void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *); static unsigned (*GetError)(void);
    static unsigned char *tmp;
    if (!GetIntegerv) {
      GetIntegerv = gl_sym("glGetIntegerv"); BindFramebuffer = gl_sym("glBindFramebuffer"); BindBuffer = gl_sym("glBindBuffer");
      PixelStorei = gl_sym("glPixelStorei"); ReadPixels = gl_sym("glReadPixels"); GetError = gl_sym("glGetError");
      tmp = malloc((size_t)E.w * (size_t)E.h * 4);
    }
    int diag = g_frames < 3 || g_frames % 500 == 0;
    /* RECOMP_MESA_ASYNC=1 (Mesa only; the app's setting "Mesa rapido"): the finished picture is asked for into a buffer of the
     * graphics library and taken one picture later. Reading it at once (below) makes the main processor wait until the graphics
     * processor has drawn everything, every picture; this way the two work at the same time. The picture shown is one behind. */
    static int async = -1; static unsigned apbo[2]; static int ahave[2];
    static void (*GenBuffers)(int, unsigned *); static void (*BufferData)(unsigned, intptr_t, const void *, unsigned);
    static void *(*MapBufferRange)(unsigned, intptr_t, intptr_t, unsigned); static unsigned char (*UnmapBuffer)(unsigned);
    static void *(*FenceSync)(unsigned, unsigned); static unsigned (*ClientWaitSync)(void *, unsigned, uint64_t); static void (*DeleteSync)(void *);
    if (async < 0) {
      const char *e = getenv("RECOMP_MESA_ASYNC");
      async = 0;
      if (E.osmesa && e && atoi(e) > 0) {
        GenBuffers = gl_sym("glGenBuffers"); BufferData = gl_sym("glBufferData"); MapBufferRange = gl_sym("glMapBufferRange"); UnmapBuffer = gl_sym("glUnmapBuffer");
        FenceSync = gl_sym("glFenceSync"); ClientWaitSync = gl_sym("glClientWaitSync"); DeleteSync = gl_sym("glDeleteSync");
        if (GenBuffers && BufferData && MapBufferRange && UnmapBuffer && FenceSync && ClientWaitSync && DeleteSync) {
          int was = 0;
          GetIntegerv(0x88ED, &was);
          GenBuffers(2, apbo);
          for (int i = 0; i < 2; i++) { BindBuffer(0x88EB, apbo[i]); BufferData(0x88EB, (intptr_t)E.w * E.h * 4, 0, 0x88E1); }
          BindBuffer(0x88EB, (unsigned)was);
          async = 1;
        }
      }
      glog("the finished picture is read back %s", async ? "one picture behind, without waiting for the graphics processor (RECOMP_MESA_ASYNC)" : "at once (the main processor waits for the graphics processor every picture)");
    }
    int later = async && !diag;                          /* the pictures looked at (every 500th) are read at once, as before */
    unsigned errs[4] = {0, 0, 0, 0}; int nerr = 0;
    if (diag) for (unsigned e; nerr < 4 && (e = GetError()) != 0;) errs[nerr++] = e;     /* errors the program's own calls left behind */
    int dfb = 0, rfb = 0, pbo = 0, align = 4, rowlen = 0, skipr = 0, skipp = 0, rbuf = 0, dbuf = 0, dbl = -1;
    GetIntegerv(0x8CA6, &dfb); GetIntegerv(0x8CAA, &rfb); GetIntegerv(0x88ED, &pbo); GetIntegerv(0x0D05, &align); GetIntegerv(0x0D02, &rowlen); GetIntegerv(0x0D03, &skipr); GetIntegerv(0x0D04, &skipp);
    int lit_src = -1, src_buf = 0;
    if (diag && rfb) {                                   /* the framebuffer the program copied to the window from: does IT hold a picture? */
      GetIntegerv(0x0C02, &src_buf);
      if (pbo) BindBuffer(0x88EB, 0);
      PixelStorei(0x0D05, 1); PixelStorei(0x0D02, 0); PixelStorei(0x0D03, 0); PixelStorei(0x0D04, 0);
      memset(tmp, 0, (size_t)E.w * (size_t)E.h * 4);
      ReadPixels(0, 0, E.w, E.h, 0x1908, 0x1401, tmp);
      lit_src = 0;
      for (int i = 0; i < 256; i++) { const unsigned char *q = tmp + ((size_t)(E.h * (i / 16 * 2 + 1) / 32) * (size_t)E.w + (size_t)(E.w * (i % 16 * 2 + 1) / 32)) * 4; lit_src += q[0] > 8 || q[1] > 8 || q[2] > 8; }
      while (GetError()) {}
      if (pbo) BindBuffer(0x88EB, (unsigned)pbo);
    }
    if (dfb) BindFramebuffer(0x8CA9, 0);
    if (rfb) BindFramebuffer(0x8CA8, 0);
    GetIntegerv(0x0C02, &rbuf);
    if (diag) { GetIntegerv(0x0C01, &dbuf); GetIntegerv(0x0C32, &dbl); }
    double t0 = rt_prof_on > 0 ? swap_now() : 0;
    if (!later) E.Finish();
    if (rt_prof_on > 0) g_swap_s[0] += swap_now() - t0;
    int lit_os = 0, lit_rb = 0;
    #define SAMPLE(buf, lit) for (int i = 0; i < 256; i++) { const unsigned char *q = (buf) + ((size_t)(E.h * (i / 16 * 2 + 1) / 32) * (size_t)E.w + (size_t)(E.w * (i % 16 * 2 + 1) / 32)) * 4; lit += q[0] > 8 || q[1] > 8 || q[2] > 8; }
    if (diag) SAMPLE(t_cur->px, lit_os)
    if (pbo) BindBuffer(0x88EB, 0);
    PixelStorei(0x0D05, 1); PixelStorei(0x0D02, 0); PixelStorei(0x0D03, 0); PixelStorei(0x0D04, 0);
    if ((unsigned)rbuf != winbuf) E.ReadBuffer(winbuf);
    t0 = rt_prof_on > 0 ? swap_now() : 0;
    if (later) {
      int cur = (int)(g_frames & 1), prev = cur ^ 1;
      BindBuffer(0x88EB, apbo[cur]);
      ReadPixels(0, 0, E.w, E.h, 0x1908, 0x1401, (void *)0);          /* into the library's buffer: returns without waiting */
      ahave[cur] = 1;
      void *sy = FenceSync(0x9117, 0);                                /* hands the commands to the graphics processor now (a fence asked about with FLUSH_COMMANDS) */
      if (sy) { ClientWaitSync(sy, 1, 0); DeleteSync(sy); }
      if (ahave[prev]) {
        BindBuffer(0x88EB, apbo[prev]);
        const unsigned char *m = MapBufferRange(0x88EB, 0, (intptr_t)E.w * E.h * 4, 1);
        if (m) {
          for (int y = 0; y < E.h; y++) memcpy(t_cur->px + (size_t)y * (size_t)E.w * 4, m + (size_t)(E.h - 1 - y) * (size_t)E.w * 4, (size_t)E.w * 4);
          UnmapBuffer(0x88EB);
        }
      }
      BindBuffer(0x88EB, 0);
    } else {
      ReadPixels(0, 0, E.w, E.h, 0x1908, 0x1401, tmp);
      ahave[0] = ahave[1] = 0;
    }
    if (rt_prof_on > 0) g_swap_s[1] += swap_now() - t0;
    unsigned rerr = diag ? GetError() : 0;
    if ((unsigned)rbuf != winbuf && rbuf) E.ReadBuffer((unsigned)rbuf);
    PixelStorei(0x0D05, align); PixelStorei(0x0D02, rowlen); PixelStorei(0x0D03, skipr); PixelStorei(0x0D04, skipp);
    if (pbo) BindBuffer(0x88EB, (unsigned)pbo);
    if (rfb) BindFramebuffer(0x8CA8, (unsigned)rfb);
    if (dfb) BindFramebuffer(0x8CA9, (unsigned)dfb);
    if (diag) SAMPLE(tmp, lit_rb)
    #undef SAMPLE
    if (!later) for (int y = 0; y < E.h; y++) memcpy(t_cur->px + (size_t)y * (size_t)E.w * 4, tmp + (size_t)(E.h - 1 - y) * (size_t)E.w * 4, (size_t)E.w * 4);
    if (diag)
      glog("frame %lu: sampled pixels that are not black: %d of 256 in the frame shown before, %d of 256 read back; bound at the swap: draw framebuffer %d, read %d; "
           "window draw buffer %#x read buffer %#x double-buffered %d; OpenGL errors before the swap %#x %#x %#x, reading back %#x; "
           "framebuffer %d (read buffer %#x) holds %d of 256",
           g_frames, lit_os, lit_rb, dfb, rfb, dbuf, rbuf, dbl, errs[0], errs[1], errs[2], rerr, rfb, src_buf, lit_src);
    if (diag && g_vk_report) g_vk_report("so far");
    if (g_frames % 1500 == 0 || g_frames == 300) { gl_census_host(); x_glmap_dump(); }
  }
  { double t0 = rt_prof_on > 0 ? swap_now() : 0; save_frame(); if (rt_prof_on > 0) g_swap_s[3] += swap_now() - t0; }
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
    if (rt_prof_on > 0 && g_frames > 1 && dt > 0) {
      /* this thread, over those 100 frames. The call that presents the frame is still running: its time lands in the next report. */
      double gfx = (double)rt_prof_ns[0] / 1e9, win = (double)rt_prof_ns[1] / 1e9, own = dt - gfx - win;
      glog("time of the presenting thread over the last 100 frames (%.1f s): %.1f%% inside the graphics functions (%lu calls), "
           "%.1f%% inside other Windows functions, waiting included (%lu calls), %.1f%% in the program's own translated code",
           dt, 100.0 * gfx / dt, rt_prof_calls[0], 100.0 * win / dt, rt_prof_calls[1], 100.0 * (own > 0 ? own : 0) / dt);
      /* was the time spent computing or waiting? Processor time of this thread and of the whole process over the same
       * frames, and how often the process had to wait for the disk to bring a page of memory back. */
      static double p_thr, p_all; static long p_flt;
      struct timespec tt, ta; struct rusage ru;
      clock_gettime(CLOCK_THREAD_CPUTIME_ID, &tt); clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ta); getrusage(RUSAGE_SELF, &ru);
      double thr = (double)tt.tv_sec + (double)tt.tv_nsec / 1e9, all = (double)ta.tv_sec + (double)ta.tv_nsec / 1e9;
      if (p_all > 0)
        glog("processor time over the same 100 frames: this thread %.1f s of %.1f s (%.0f%%: the rest of the time it waited), all threads of the process %.1f s "
             "(%.2f processors busy on average); pages read back from the disk: %ld",
             thr - p_thr, dt, 100.0 * (thr - p_thr) / dt, all - p_all, (all - p_all) / dt, ru.ru_majflt - p_flt);
      p_thr = thr; p_all = all; p_flt = ru.ru_majflt;
      glog("inside the call that presents a frame, over the same 100 frames: %.1f s waiting for the graphics library to finish drawing, "
           "%.1f s reading the image back, %.1f s handing it to the window, %.1f s saving screenshots",
           g_swap_s[0], g_swap_s[1], g_swap_s[2], g_swap_s[3]);
      g_swap_s[0] = g_swap_s[1] = g_swap_s[2] = g_swap_s[3] = 0;
    }
    rt_prof_ns[0] = rt_prof_ns[1] = 0; rt_prof_calls[0] = rt_prof_calls[1] = 0;
    if (rt_exec_guard && (g_frames == 1 || g_frames % 500 == 0))
      glog("executable memory asked for by the game's library since the start: %lu requests (each one is refused)", rt_exec_requests);
    prev = now;
  }
  double t1 = rt_prof_on > 0 ? swap_now() : 0;
  if (E.osmesa || E.gles || E.vkr) { if (rt_present_hook) rt_present_hook(t_cur->px, E.w, E.h); }
  else E.SwapBuffers(E.dpy, t_cur->surf);
  if (rt_prof_on > 0) g_swap_s[2] += swap_now() - t1;
  RET(1);
}
API(OPENGL32, wglSwapBuffers) { imp_GDI32_SwapBuffers(c); }
API(OPENGL32, wglSwapLayerBuffers) { imp_GDI32_SwapBuffers(c); }
