/* The OpenGL 3.3 -> OpenGL ES layer (runtime/gl_es.h) against a REAL OpenGL ES library: the one of this machine
 * (on the test machines: Mesa's, drawing by software). Everything below is written the way an OpenGL 3.3 program
 * writes it ("#version 330 core" shaders, BGRA data, glMapBuffer, glClearDepth, ...) and goes through the layer.
 * Each step draws and reads one pixel back. Usage: real_es   (RECOMP_ES_NO_BC=1: compressed textures decoded by the layer) */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { void *lib_gl; void *(*GetProcAddress)(const char *); } E;
static void glog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("[layer] "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
#include "gl_es.h"

static int g_bad, g_checks;
static void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *);
static void (*Finish)(void);
static void show(const char *what, int er, int eg, int eb) {
  unsigned char px[4] = {0, 0, 0, 0};
  Finish(); ReadPixels(32, 32, 1, 1, 0x1908, 0x1401, px);
  int ok = abs(px[0] - er) < 6 && abs(px[1] - eg) < 6 && abs(px[2] - eb) < 6;
  g_checks++; g_bad += !ok;
  printf("%-58s %s (%d,%d,%d wanted %d,%d,%d)\n", what, ok ? "ok" : "WRONG", px[0], px[1], px[2], er, eg, eb);
}
static void check(const char *what, int ok) { g_checks++; g_bad += !ok; printf("%-58s %s\n", what, ok ? "ok" : "WRONG"); }

int main(void) {
  setvbuf(stdout, 0, _IOLBF, 0);
  void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL), *gl = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_GLOBAL);
  if (!egl) egl = dlopen("libEGL.so", RTLD_NOW | RTLD_GLOBAL);
  if (!gl) gl = dlopen("libGLESv3.so", RTLD_NOW | RTLD_GLOBAL);
  if (!egl || !gl) { printf("NOT RUN: no EGL / OpenGL ES library on this machine (%s)\n", dlerror()); return 2; }
  void *(*GetPlatformDisplay)(unsigned, void *, const intptr_t *) = dlsym(egl, "eglGetPlatformDisplay");
  void *(*GetDisplay)(void *) = dlsym(egl, "eglGetDisplay");
  unsigned (*Initialize)(void *, int *, int *) = dlsym(egl, "eglInitialize");
  unsigned (*BindAPI)(unsigned) = dlsym(egl, "eglBindAPI");
  unsigned (*ChooseConfig)(void *, const int *, void **, int, int *) = dlsym(egl, "eglChooseConfig");
  void *(*CreatePbufferSurface)(void *, void *, const int *) = dlsym(egl, "eglCreatePbufferSurface");
  void *(*CreateContext)(void *, void *, void *, const int *) = dlsym(egl, "eglCreateContext");
  unsigned (*MakeCurrent)(void *, void *, void *, void *) = dlsym(egl, "eglMakeCurrent");
  int (*EglError)(void) = dlsym(egl, "eglGetError");
  void *dpy = GetPlatformDisplay ? GetPlatformDisplay(0x31DD, 0, 0) : 0;
  if (!dpy) dpy = GetDisplay(0);
  int major = 0, minor = 0, n = 0; void *cfg = 0;
  if (!dpy || !Initialize(dpy, &major, &minor)) { printf("NOT RUN: EGL did not initialize (%#x)\n", EglError()); return 2; }
  const int want[] = {0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 24, 0x3038};
  if (!BindAPI(0x30A0) || !ChooseConfig(dpy, want, &cfg, 1, &n) || n < 1) { printf("NOT RUN: no EGL config for OpenGL ES 3 (%#x)\n", EglError()); return 2; }
  void *ctx = 0;
  for (int m = 2; m >= 0 && !ctx; m--) { const int at[] = {0x3098, 3, 0x30FB, m, 0x3038}; ctx = CreateContext(dpy, cfg, 0, at); }
  const int sa[] = {0x3057, 64, 0x3056, 64, 0x3038};
  void *surf = CreatePbufferSurface(dpy, cfg, sa);
  if (!ctx || !surf || !MakeCurrent(dpy, surf, surf, ctx)) { printf("NOT RUN: no OpenGL ES 3 context (%#x)\n", EglError()); return 2; }
  E.lib_gl = gl; E.GetProcAddress = dlsym(egl, "eglGetProcAddress");
  es_setup();

  #define F(ret, name, args) ret (*name) args = (ret (*) args)es_sym("gl" #name); if (!name) { printf("WRONG: gl" #name " has no counterpart\n"); return 1; }
  F(void, ClearColor, (float, float, float, float)) F(void, Clear, (unsigned)) F(void, ClearDepth, (double))
  F(unsigned, CreateShader, (unsigned)) F(void, ShaderSource, (unsigned, int, const char **, const int *)) F(void, CompileShader, (unsigned))
  F(void, GetShaderiv, (unsigned, unsigned, int *)) F(unsigned, CreateProgram, (void)) F(void, AttachShader, (unsigned, unsigned)) F(void, LinkProgram, (unsigned))
  F(void, GetProgramiv, (unsigned, unsigned, int *)) F(void, UseProgram, (unsigned)) F(int, GetUniformLocation, (unsigned, const char *)) F(void, Uniform1i, (int, int))
  F(void, Uniform4f, (int, float, float, float, float)) F(void, Uniform1f, (int, float)) F(void, GenVertexArrays, (int, unsigned *)) F(void, BindVertexArray, (unsigned))
  F(void, GenBuffers, (int, unsigned *)) F(void, BindBuffer, (unsigned, unsigned)) F(void, BufferData, (unsigned, intptr_t, const void *, unsigned))
  F(void *, MapBuffer, (unsigned, unsigned)) F(unsigned char, UnmapBuffer, (unsigned)) F(void, GetBufferSubData, (unsigned, intptr_t, intptr_t, void *))
  F(void, VertexAttribPointer, (unsigned, int, unsigned, unsigned char, int, const void *)) F(void, EnableVertexAttribArray, (unsigned)) F(void, BindAttribLocation, (unsigned, unsigned, const char *))
  F(void, DrawArrays, (unsigned, int, int)) F(void, DrawElementsBaseVertex, (unsigned, int, unsigned, const void *, int)) F(void, MultiDrawArrays, (unsigned, const int *, const int *, int))
  F(void, GenTextures, (int, unsigned *)) F(void, BindTexture, (unsigned, unsigned)) F(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *))
  F(void, TexSubImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *)) F(void, CompressedTexImage2D, (unsigned, int, unsigned, int, int, int, int, const void *))
  F(void, TexParameteri, (unsigned, unsigned, int)) F(void, TexParameteriv, (unsigned, unsigned, const int *)) F(void, TexParameterf, (unsigned, unsigned, float))
  F(void, GenFramebuffers, (int, unsigned *)) F(void, BindFramebuffer, (unsigned, unsigned)) F(void, FramebufferTexture2D, (unsigned, unsigned, unsigned, unsigned, int))
  F(unsigned, CheckFramebufferStatus, (unsigned)) F(void, BlitFramebuffer, (int, int, int, int, int, int, int, int, unsigned, unsigned)) F(void, DrawBuffer, (unsigned)) F(void, ReadBuffer, (unsigned))
  F(void, Viewport, (int, int, int, int)) F(unsigned, GetError, (void)) F(void, Enable, (unsigned)) F(void, Disable, (unsigned)) F(void, DepthFunc, (unsigned)) F(void, DepthRange, (double, double))
  F(void, GetIntegerv, (unsigned, int *)) F(const char *, GetString, (unsigned)) F(const char *, GetStringi, (unsigned, unsigned)) F(void, PolygonMode, (unsigned, unsigned))
  F(void, PixelStorei, (unsigned, int)) F(void, BlendFunc, (unsigned, unsigned)) F(void, GenQueries, (int, unsigned *)) F(void, BeginQuery, (unsigned, unsigned)) F(void, EndQuery, (unsigned))
  F(void, GetQueryObjectuiv, (unsigned, unsigned, unsigned *))
  #undef F
  ReadPixels = (void (*)(int, int, int, int, unsigned, unsigned, void *))es_sym("glReadPixels"); Finish = (void (*)(void))es_sym("glFinish");

  printf("what the program is told: version \"%s\", shading language \"%s\", renderer \"%s\"\n", GetString(0x1F02), GetString(0x8B8C), GetString(0x1F01));
  int v = 0, ne = 0, s3tc = 0;
  GetIntegerv(0x821B, &v); check("the program sees OpenGL 3", v == 3 && !strncmp(GetString(0x1F02), "3.3", 3));
  GetIntegerv(0x821D, &ne);
  for (int i = 0; i < ne; i++) s3tc |= !strcmp(GetStringi(0x1F03, (unsigned)i), "GL_EXT_texture_compression_s3tc");
  check("S3TC textures are offered to the program", s3tc);
  printf("compressed textures on this machine: S3TC %s, RGTC %s\n", G.s3tc ? "taken by the library" : "decoded by the layer", G.rgtc ? "taken by the library" : "decoded by the layer");
  while (GetError()) {}

  Viewport(0, 0, 64, 64);
  ClearColor(0.2f, 0.4f, 0.6f, 1.0f); ClearDepth(1.0); Clear(0x4100);
  show("window cleared (glClearDepth)", 51, 102, 153);
  /* shaders exactly as an OpenGL 3.3 program has them */
  static const char *vs = "\n// blank line and comment first, as in the game's shader files\n#version 330 core\n#extension GL_ARB_explicit_attrib_location : enable\nin vec2 pos; out vec2 uv; uniform float depth;\n"
                          "void main() { uv = pos * 0.5 + 0.5; gl_Position = vec4(pos, depth, 1.0); }\n";
  static const char *fs = "#version 330 core\nuniform int mode; uniform vec4 col; uniform sampler2D tex; in vec2 uv; out vec4 o;\n"
                          "void main() { o = mode == 0 ? col : texture(tex, uv) * col; }\n";
  unsigned vsh = CreateShader(0x8B31), fsh = CreateShader(0x8B30), p = CreateProgram();
  int okv = 0, okf = 0, okp = 0;
  ShaderSource(vsh, 1, &vs, 0); CompileShader(vsh); GetShaderiv(vsh, 0x8B81, &okv);
  ShaderSource(fsh, 1, &fs, 0); CompileShader(fsh); GetShaderiv(fsh, 0x8B81, &okf);
  AttachShader(p, vsh); AttachShader(p, fsh); BindAttribLocation(p, 0, "pos"); LinkProgram(p); GetProgramiv(p, 0x8B82, &okp);
  check("\"#version 330 core\" vertex shader compiles", okv); check("\"#version 330 core\" fragment shader compiles", okf); check("program links", okp);
  if (!okv || !okf || !okp) { printf("OpenGL 3.3 on a real OpenGL ES library: %d checks, %d wrong\n", g_checks, g_bad); return 1; }
  static const float verts[] = {9, 9, -1, -1, 3, -1, -1, 3};
  static const unsigned short idx[] = {0, 1, 2};
  unsigned vao = 0, vbo[2] = {0, 0}, ibo = 0, tex[10], fbo = 0;
  GenVertexArrays(1, &vao); BindVertexArray(vao);
  GenBuffers(2, vbo); GenBuffers(1, &ibo);
  BindBuffer(0x8893, ibo); BufferData(0x8893, sizeof idx, idx, 0x88E4);
  /* vertex data written through glMapBuffer, as OpenGL 3.3 programs do */
  BindBuffer(0x8892, vbo[0]); BufferData(0x8892, sizeof verts, 0, 0x88E8);
  float *m = MapBuffer(0x8892, 0x88B9);
  check("glMapBuffer(WRITE_ONLY) gives memory", m != 0);
  if (m) { memcpy(m, verts, sizeof verts); UnmapBuffer(0x8892); }
  { float back[8] = {0}; GetBufferSubData(0x8892, 0, sizeof back, back); check("glGetBufferSubData reads it back", !memcmp(back, verts, sizeof verts)); }
  VertexAttribPointer(0, 2, 0x1406, 0, 8, (void *)0); EnableVertexAttribArray(0);
  UseProgram(p);
  int umode = GetUniformLocation(p, "mode"), ucol = GetUniformLocation(p, "col"), udepth = GetUniformLocation(p, "depth");
  Uniform1i(GetUniformLocation(p, "tex"), 0); Uniform1f(udepth, 0.0f);
  Enable(0x809D); Enable(0x884F); PolygonMode(0x0408, 0x1B02);         /* MULTISAMPLE, seamless cube maps, filled polygons: not switches in ES */
  check("states that OpenGL ES does not have raise no error", GetError() == 0);
  Uniform1i(umode, 0); Uniform4f(ucol, 1.0f, 0.5f, 0.0f, 1.0f);
  DrawArrays(4, 1, 3);
  show("plain colour, vertices from glMapBuffer", 255, 128, 0);
  Uniform4f(ucol, 0.0f, 1.0f, 0.5f, 1.0f);
  DrawElementsBaseVertex(4, 3, 0x1403, (void *)0, 1);
  show("glDrawElementsBaseVertex", 0, 255, 128);
  { int first[2] = {0, 1}, count[2] = {0, 3}; Uniform4f(ucol, 0.5f, 0.0f, 1.0f, 1.0f); MultiDrawArrays(4, first, count, 2); }
  show("glMultiDrawArrays", 128, 0, 255);

  GenTextures(10, tex);
  Uniform1i(umode, 1); Uniform4f(ucol, 1.0f, 1.0f, 1.0f, 1.0f);
  #define TEX(i) BindTexture(0x0DE1, tex[i]); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600); TexParameteri(0x0DE1, 0x2802, 0x2900); TexParameterf(0x0DE1, 0x8501, -0.5f);
  static const unsigned char bgra[16] = {50, 100, 200, 255, 50, 100, 200, 255, 50, 100, 200, 255, 50, 100, 200, 255};
  TEX(0) TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401, bgra); DrawArrays(4, 1, 3);
  show("texture, RGBA bytes", 50, 100, 200);
  TEX(1) TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x80E1, 0x1401, bgra); DrawArrays(4, 1, 3);
  show("texture, BGRA bytes (Windows order)", 200, 100, 50);
  TEX(2) TexImage2D(0x0DE1, 0, 0x8051, 2, 2, 0, 0x80E1, 0x8367, bgra); DrawArrays(4, 1, 3);
  show("BGRA into a texture without alpha (RGB8)", 200, 100, 50);
  TEX(3) TexImage2D(0x0DE1, 0, 0x1908, 2, 2, 0, 0x80E1, 0x1401, 0);
  TexSubImage2D(0x0DE1, 0, 0, 0, 2, 2, 0x80E1, 0x1401, bgra); DrawArrays(4, 1, 3);
  show("empty texture filled later with glTexSubImage2D, BGRA", 200, 100, 50);
  { static const unsigned char w4[8] = {0x84, 0xFC, 0x84, 0xFC, 0x84, 0xFC, 0x84, 0xFC};          /* 0xFC84: A=15 R=12 G=8 B=4 */
    TEX(4) TexImage2D(0x0DE1, 0, 0x8056, 2, 2, 0, 0x80E1, 0x8365, w4); DrawArrays(4, 1, 3);
    show("16-bit texture A4R4G4B4", 204, 136, 68); }
  { static const unsigned char rgb3[16] = {10, 20, 30, 10, 20, 30, 0, 0, 10, 20, 30, 10, 20, 30, 0, 0};   /* two pixels a row, rows padded to 4 bytes */
    TEX(5) TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x80E0, 0x1401, rgb3); DrawArrays(4, 1, 3);
    show("BGR rows with padding into RGBA8", 30, 20, 10); }
  { int sw[4] = {0x1903, 0x1903, 0x1903, 1};                                                       /* one channel shown as grey */
    static const unsigned char r1[4] = {90, 90, 90, 90};
    PixelStorei(0x0CF5, 1);
    TEX(6) TexImage2D(0x0DE1, 0, 0x1903, 2, 2, 0, 0x1903, 0x1401, r1); TexParameteriv(0x0DE1, 0x8E46, sw); DrawArrays(4, 1, 3);
    PixelStorei(0x0CF5, 4);
    show("one-channel texture with TEXTURE_SWIZZLE_RGBA", 90, 90, 90); }
  static const unsigned char dxt1[8] = {0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0};                          /* one red block */
  static const unsigned char dxt5[16] = {255, 255, 0, 0, 0, 0, 0, 0, 0x1F, 0x00, 0x1F, 0x00, 0, 0, 0, 0};   /* one blue block */
  static const unsigned char dxt3s[16] = {255, 255, 255, 255, 255, 255, 255, 255, 0xE0, 0x07, 0xE0, 0x07, 0, 0, 0, 0};   /* one green block, sRGB */
  TEX(7) CompressedTexImage2D(0x0DE1, 0, 0x83F1, 4, 4, 0, 8, dxt1); DrawArrays(4, 1, 3);
  show("DXT1 texture", 255, 0, 0);
  TEX(8) CompressedTexImage2D(0x0DE1, 0, 0x83F3, 4, 4, 0, 16, dxt5); DrawArrays(4, 1, 3);
  show("DXT5 texture", 0, 0, 255);
  TEX(9) CompressedTexImage2D(0x0DE1, 0, 0x8C4E, 4, 4, 0, 16, dxt3s); DrawArrays(4, 1, 3);
  show("DXT3 sRGB texture", 0, 255, 0);
  unsigned e1 = GetError();
  check("no OpenGL ES error so far", e1 == 0);
  if (e1) printf("  error %#x\n", e1);

  /* a framebuffer as an OpenGL 3.3 program makes it: colour texture + depth texture asked with FLOAT data, glDrawBuffer */
  unsigned ct = 0, dt = 0;
  GenTextures(1, &ct); BindTexture(0x0DE1, ct); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  TexImage2D(0x0DE1, 0, 0x8058, 64, 64, 0, 0x80E1, 0x1401, 0);
  GenTextures(1, &dt); BindTexture(0x0DE1, dt); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
  TexImage2D(0x0DE1, 0, 0x81A6, 64, 64, 0, 0x1902, 0x1406, 0);
  GenFramebuffers(1, &fbo); BindFramebuffer(0x8D40, fbo);
  FramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, ct, 0); FramebufferTexture2D(0x8D40, 0x8D00, 0x0DE1, dt, 0);
  DrawBuffer(0x8CE0); ReadBuffer(0x8CE0);
  check("framebuffer with a depth texture is complete", CheckFramebufferStatus(0x8D40) == 0x8CD5);
  ClearColor(0, 0, 0, 0); ClearDepth(0.5); Clear(0x4100);
  Enable(0x0B71); DepthFunc(0x0201); DepthRange(0.0, 1.0);
  BindTexture(0x0DE1, tex[0]);
  Uniform1i(umode, 0);
  Uniform4f(ucol, 1.0f, 0.0f, 0.0f, 1.0f); Uniform1f(udepth, 0.5f); DrawArrays(4, 1, 3);      /* behind the cleared depth (0.75 > 0.5): not drawn */
  show("depth test: a triangle behind glClearDepth(0.5) is hidden", 0, 0, 0);
  Uniform4f(ucol, 0.0f, 1.0f, 0.0f, 1.0f); Uniform1f(udepth, -0.5f); DrawArrays(4, 1, 3);     /* in front (0.25 < 0.5): drawn */
  show("depth test: a triangle in front is drawn", 0, 255, 0);
  Disable(0x0B71);
  { unsigned q = 0, any = 0; GenQueries(1, &q); BeginQuery(0x8914, q); DrawArrays(4, 1, 3); EndQuery(0x8914); Finish(); GetQueryObjectuiv(q, 0x8866, &any);
    check("occlusion query (SAMPLES_PASSED) says something was drawn", any != 0); }
  Enable(0x0BE2); BlendFunc(0x0302, 0x0303);
  Uniform1i(umode, 1); Uniform4f(ucol, 1.0f, 1.0f, 1.0f, 0.5f); Uniform1f(udepth, 0.0f);
  ClearColor(0, 0, 0, 0); Clear(0x4000); DrawArrays(4, 1, 3);                                  /* (50,100,200) at half strength over black */
  Disable(0x0BE2);
  show("blended draw into a texture", 25, 50, 100);
  BindFramebuffer(0x8CA9, 0); ClearColor(0, 0, 0, 1); Clear(0x4000);
  BlitFramebuffer(0, 0, 64, 64, 0, 0, 64, 64, 0x4000, 0x2600);
  BindFramebuffer(0x8D40, 0); DrawBuffer(0x0405); ReadBuffer(0x0405);
  show("copied to the window (glBlitFramebuffer)", 25, 50, 100);
  { unsigned char px[4] = {0, 0, 0, 0}; ReadPixels(32, 32, 1, 1, 0x80E1, 0x1401, px);
    check("glReadPixels in BGRA order", abs(px[0] - 100) < 6 && abs(px[1] - 50) < 6 && abs(px[2] - 25) < 6); }
  /* the game draws into SRGB8 textures (three channels), which OpenGL ES cannot draw into */
  { unsigned st = 0, sf = 0; static const unsigned char rgb[12] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    GenTextures(1, &st); BindTexture(0x0DE1, st); TexParameteri(0x0DE1, 0x2801, 0x2600); TexParameteri(0x0DE1, 0x2800, 0x2600);
    TexImage2D(0x0DE1, 0, 0x8C41, 64, 64, 0, 0x1907, 0x1401, 0);
    PixelStorei(0x0CF5, 1); TexSubImage2D(0x0DE1, 0, 0, 0, 2, 2, 0x80E0, 0x1401, rgb); PixelStorei(0x0CF5, 4);
    GenFramebuffers(1, &sf); BindFramebuffer(0x8D40, sf); FramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, st, 0);
    check("framebuffer with an SRGB8 colour texture is complete", CheckFramebufferStatus(0x8D40) == 0x8CD5);
    BindFramebuffer(0x8D40, 0); }
  unsigned e2 = GetError();
  check("no OpenGL ES error at the end", e2 == 0);
  if (e2) printf("  error %#x\n", e2);
  printf("shaders given to the library's compiler: %lu, refused: %lu; OpenGL 3.3 functions with no counterpart called: %lu\n", G.shaders, G.shader_fail, G.ignored);
  printf("OpenGL 3.3 on a real OpenGL ES library: %d checks, %d wrong\n", g_checks, g_bad);
  return g_bad != 0;
}
