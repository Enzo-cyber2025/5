/* Checks of runtime/gl_es.h (OpenGL 3.3 on top of OpenGL ES) without a graphics processor: this program is its own
 * "OpenGL ES library". The functions below record what the layer hands over; the checks compare that with what
 * OpenGL ES accepts. Run: tests/gles/run.sh <work dir>. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { void *lib_gl; void *(*GetProcAddress)(const char *); } E;
static char g_log[8000]; static int g_logn;
static void glog(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  if (g_logn < (int)sizeof g_log - 600) { g_logn += vsnprintf(g_log + g_logn, 500, fmt, ap); g_log[g_logn++] = '\n'; g_log[g_logn] = 0; }
  va_end(ap);
}
#include "gl_es.h"

/* ---- the stand-in library ---- */
static struct {
  int unpack[6], pbo, pbo_off; unsigned char pbuf[256];
  int calls; unsigned target, ifmt, fmt, type; int w, h, d, level, compressed, size; unsigned char data[256]; int have_data;
  int at_call_unpack[6], at_call_pbo;
  unsigned tex_ifmt; unsigned cap, cap2; int caps;
  unsigned db[16]; int ndb; unsigned map_access; long map_len;
  unsigned swz[4]; float depth;
  char shader[6000];
} F = {.unpack = {0, 0, 0, 4, 0, 0}};
static const unsigned upn[6] = {0x0CF2, 0x0CF3, 0x0CF4, 0x0CF5, 0x806E, 0x806D};
void glGetIntegerv(unsigned pname, int *v) {
  for (int i = 0; i < 6; i++) if (pname == upn[i]) { *v = F.unpack[i]; return; }
  if (pname == 0x88EF) *v = F.pbo;
  else if (pname == 0x821B) *v = 3; else if (pname == 0x821C) *v = 2; else if (pname == 0x821D) *v = 0;
  else if (pname == 0x8825) *v = 0x0405;
  else *v = 7;
}
void glPixelStorei(unsigned pname, int v) { for (int i = 0; i < 6; i++) if (pname == upn[i]) F.unpack[i] = v; }
void glBindBuffer(unsigned t, unsigned b) { if (t == 0x88EC) F.pbo = (int)b; }
void *glMapBufferRange(unsigned t, intptr_t off, intptr_t len, unsigned access) { F.map_access = access; F.map_len = (long)len; return t == 0x88EC ? F.pbuf + off : F.pbuf; }
unsigned char glUnmapBuffer(unsigned t) { (void)t; return 1; }
void glGetBufferParameteriv(unsigned t, unsigned p, int *v) { (void)t; (void)p; *v = 100; }
void glGetTexLevelParameteriv(unsigned t, int l, unsigned p, int *v) { (void)t; (void)l; (void)p; *v = (int)F.tex_ifmt; }
static void record(unsigned target, int level, unsigned ifmt, int w, int h, int d, unsigned fmt, unsigned type, const void *data, size_t bytes) {
  F.calls++; F.target = target; F.level = level; F.ifmt = ifmt; F.w = w; F.h = h; F.d = d; F.fmt = fmt; F.type = type;
  F.have_data = data != 0; memset(F.data, 0xEE, sizeof F.data);
  memcpy(F.at_call_unpack, F.unpack, sizeof F.unpack); F.at_call_pbo = F.pbo;
  if (data && !F.pbo) memcpy(F.data, data, bytes < sizeof F.data ? bytes : sizeof F.data);
}
static size_t bytes_of(int w, int h, int d, unsigned fmt, unsigned type) {
  int c = fmt == 0x1908 ? 4 : fmt == 0x1907 ? 3 : fmt == 0x8227 ? 2 : 1;
  return (size_t)w * (size_t)h * (size_t)(d < 1 ? 1 : d) * (size_t)(type == 0x1401 ? c : 2);
}
void glTexImage2D(unsigned t, int l, int i, int w, int h, int b, unsigned f, unsigned ty, const void *p) { (void)b; F.compressed = 0; record(t, l, (unsigned)i, w, h, 1, f, ty, p, bytes_of(w, h, 1, f, ty)); }
void glTexSubImage2D(unsigned t, int l, int x, int y, int w, int h, unsigned f, unsigned ty, const void *p) { (void)x; (void)y; F.compressed = 0; record(t, l, 0, w, h, 1, f, ty, p, bytes_of(w, h, 1, f, ty)); }
void glTexImage3D(unsigned t, int l, int i, int w, int h, int d, int b, unsigned f, unsigned ty, const void *p) { (void)b; F.compressed = 0; record(t, l, (unsigned)i, w, h, d, f, ty, p, bytes_of(w, h, d, f, ty)); }
void glCompressedTexImage2D(unsigned t, int l, unsigned i, int w, int h, int b, int size, const void *p) { (void)b; F.compressed = 1; F.size = size; record(t, l, i, w, h, 1, 0, 0, p, (size_t)size); }
void glTexParameteri(unsigned t, unsigned p, int v) { (void)t; if (p >= 0x8E42 && p <= 0x8E45) F.swz[p - 0x8E42] = (unsigned)v; F.cap = p; F.cap2 = (unsigned)v; F.caps++; }
void glEnable(unsigned c) { F.cap = c; F.caps++; }
void glDisable(unsigned c) { F.cap = c; F.caps++; }
unsigned char glIsEnabled(unsigned c) { F.cap = c; return 1; }
void glDrawBuffers(int n, const unsigned *b) { F.ndb = n; memcpy(F.db, b, (size_t)n * 4); }
void glReadBuffer(unsigned b) { F.db[0] = b; }
void glClearDepthf(float d) { F.depth = d; }
void glShaderSource(unsigned s, int n, const char *const *strs, const int *lens) { (void)s; (void)n; (void)lens; snprintf(F.shader, sizeof F.shader, "%s", strs[0]); }
const unsigned char *glGetString(unsigned n) { return (const unsigned char *)(n == 0x1F02 ? "OpenGL ES 3.2 stand-in" : n == 0x1F01 ? "Stand-in renderer" : "Stand-in"); }
const unsigned char *glGetStringi(unsigned n, unsigned i) { (void)n; (void)i; return 0; }
unsigned glCheckFramebufferStatus(unsigned t) { (void)t; return 0x8CD5; }

static int g_bad, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_bad++; printf("WRONG line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define BYTES(...) (const unsigned char[]){__VA_ARGS__}
#define SAME(n, ...) (memcmp(F.data, BYTES(__VA_ARGS__), n) == 0)
static int unpack_default(void) { static const int d[6] = {0, 0, 0, 4, 0, 0}; return !memcmp(F.unpack, d, sizeof d); }
#define CALL(name, ret, args) ((ret (*) args)es_sym(name))

int main(void) {
  E.lib_gl = dlopen(0, RTLD_NOW);
  G.ready = 1; G.ver = 32; G.border = 1; G.s3tc = G.s3tc_srgb = G.rgtc = 1;

  /* ---- shader text ---- */
  { const char *a = "#version 330 core\nin vec2 pos;\nvoid main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";
    char *t = es_shader_text(1, &a, 0, 32, "GL_EXT_clip_cull_distance ");
    CHECK(!strncmp(t, "#version 320 es\n#extension GL_EXT_clip_cull_distance : enable\nprecision highp float;", 82), "header: %.100s", t);
    CHECK(strstr(t, "\n#line 1\n\nin vec2 pos;\nvoid main()") != 0, "body after the header: %s", t);
    CHECK(!strstr(t, "330"), "the old version line is still there");
    CHECK(strstr(t, "precision highp sampler2DShadow;") && strstr(t, "precision highp samplerBuffer;"), "sampler precisions");
    free(t);
    t = es_shader_text(1, &a, 0, 30, "");
    CHECK(!strncmp(t, "#version 300 es\nprecision", 25) && !strstr(t, "samplerBuffer") && !strstr(t, "sampler2DMS"), "ES 3.0 header: %.80s", t);
    free(t);
    t = es_shader_text(1, &a, 0, 31, "");
    CHECK(!strncmp(t, "#version 310 es\n", 16) && strstr(t, "sampler2DMS") && !strstr(t, "samplerBuffer"), "ES 3.1 header");
    free(t);
    t = es_shader_text(1, &a, 0, 31, "GL_EXT_shader_io_blocks GL_EXT_texture_buffer ");
    CHECK(!strncmp(t, "#version 310 es\n#extension GL_EXT_shader_io_blocks : enable\n#extension GL_EXT_texture_buffer : enable\nprecision", 111) && strstr(t, "precision highp samplerBuffer;") && !strstr(t, "samplerCubeArray"),
          "ES 3.1 with extensions: %.130s", t);
    free(t);
    const char *b = "// made by a tool\n/* #version 110 in a comment */\n  #version 330\n#extension GL_ARB_explicit_attrib_location : enable\n#extension GL_EXT_other : require\nfloat x;\n";
    t = es_shader_text(1, &b, 0, 32, "");
    CHECK(!strncmp(t, "#version 320 es\n#extension GL_EXT_other : require\nprecision", 57), "the version is on the first line, the program's extension line moved up: %.80s", t);
    CHECK(strstr(t, "\n#line 1\n// made by a tool\n/* #version 110 in a comment */\n\n\n\nfloat x;\n") != 0 && !strstr(t, "GL_ARB_"),
          "text before the version line follows the header; extension lines blanked, ARB ones dropped, line numbers kept: %s", strstr(t, "#line"));
    free(t);
    const char *b2 = "\n\n#version 330\nfloat x;\n";                    /* blank lines first, as the game's shader files have */
    t = es_shader_text(1, &b2, 0, 32, "");
    CHECK(!strncmp(t, "#version 320 es\nprecision", 25) && strstr(t, "\n#line 1\n\n\n\nfloat x;\n") && !strstr(t, "330"), "blank lines before the version line: %s", strstr(t, "#line"));
    free(t);
    const char *parts[3] = {"#version 330 core\nuniform ", "float xyzzy_NOT_THIS;", "\nvoid main() {}\n"}; int lens[3] = {-1, 5, -1};
    t = es_shader_text(3, parts, lens, 32, "");
    CHECK(strstr(t, "#line 1\n\nuniform float\nvoid main() {}\n") != 0, "several strings with lengths: %s", strstr(t, "#line"));
    free(t);
    { const char *f2 = "#version 330\nuniform sampler2D t;\nin vec2 uv;\nout vec4 cg_FragData1;\n  out vec4 cg_FragColor;\nout vec4 other [2] ;\nvoid f(out vec4 a, out vec4 b);\nvoid g(\n  out vec4 c);\nvoid main() { cg_FragColor = texture(t, uv); }\n";
      t = es_shader_text(1, &f2, 0, 32, "");
      CHECK(strstr(t, "\nlayout(location = 1) out vec4 cg_FragData1;\n  layout(location = 0) out vec4 cg_FragColor;\nlayout(location = 2) out vec4 other [2] ;\nvoid f(out vec4 a, out vec4 b);\nvoid g(\n  out vec4 c);\n") != 0,
            "several fragment outputs get their numbers: %s", strstr(t, "#line"));
      free(t);
      const char *f1 = "#version 330\nin vec2 uv;\nout vec4 cg_FragColor;\nvoid main() { cg_FragColor = vec4(uv, 0, 1); }\n";
      t = es_shader_text(1, &f1, 0, 32, "");
      CHECK(strstr(t, "\nout vec4 cg_FragColor;\n") && !strstr(t, "layout"), "a single fragment output stays as it is");
      free(t);
      const char *v2 = "#version 330\nin vec2 pos;\nout vec4 a;\nout vec4 b;\nvoid main() { gl_Position = vec4(pos, 0, 1); a = b = gl_Position; }\n";
      t = es_shader_text(1, &v2, 0, 32, "");
      CHECK(!strstr(t, "layout"), "outputs of a vertex shader stay as they are");
      free(t);
      t = es_shader_text_kind(1, &v2, 0, 32, "", 1);
      CHECK(strstr(t, "layout(location = 0) out vec4 a;\nlayout(location = 1) out vec4 b;") != 0, "other names: numbered in the order of declaration");
      free(t); }
    const char *c = "void main() {}\n";
    t = es_shader_text(1, &c, 0, 32, "");
    CHECK(!strncmp(t, "#version 320 es\n", 16) && strstr(t, "#line 1\nvoid main() {}\n"), "no version line at all");
    free(t);
    snprintf(G.shader_ext, sizeof G.shader_ext, "GL_EXT_shader_implicit_conversions ");
    CALL("glShaderSource", void, (unsigned, int, const char *const *, const int *))(1, 1, &a, 0);
    CHECK(strstr(F.shader, "#extension GL_EXT_shader_implicit_conversions : enable\n") && G.shaders == 1, "glShaderSource hands over the rewritten text");
  }

  /* ---- compressed blocks decoded by the processor ---- */
  { unsigned char o[64];
    static const unsigned char red[8] = {0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0};
    es_bc_decode(2, red, 4, 4, o);
    CHECK(o[0] == 255 && o[1] == 0 && o[2] == 0 && o[3] == 255 && o[60] == 255 && o[63] == 255, "DXT1 red block: %d %d %d %d", o[0], o[1], o[2], o[3]);
    static const unsigned char blue5[16] = {255, 255, 0, 0, 0, 0, 0, 0, 0x1F, 0x00, 0x1F, 0x00, 0, 0, 0, 0};
    es_bc_decode(4, blue5, 4, 4, o);
    CHECK(o[0] == 0 && o[1] == 0 && o[2] == 255 && o[3] == 255, "DXT5 blue block: %d %d %d %d", o[0], o[1], o[2], o[3]);
    /* DXT1: white and black, c0 > c1: four colours; indices 0,1,2,3 in the first row */
    static const unsigned char grad[8] = {0xFF, 0xFF, 0x00, 0x00, 0xE4, 0, 0, 0};
    es_bc_decode(1, grad, 4, 4, o);
    CHECK(o[0] == 255 && o[4] == 0 && o[8] == 170 && o[12] == 85, "DXT1 four colours: %d %d %d %d", o[0], o[4], o[8], o[12]);
    /* DXT1 with c0 <= c1: index 3 is transparent black (with alpha), black (without); index 2 is the middle */
    static const unsigned char punch[8] = {0x00, 0x00, 0xFF, 0xFF, 0x0E, 0, 0, 0};
    es_bc_decode(2, punch, 4, 4, o);
    CHECK(o[0] == 127 && o[3] == 255 && o[4] == 0 && o[7] == 0 && o[8] == 0 && o[11] == 255, "DXT1 three colours + transparent: %d/%d %d/%d %d/%d", o[0], o[3], o[4], o[7], o[8], o[11]);
    es_bc_decode(1, punch, 4, 4, o);
    CHECK(o[4] == 0 && o[7] == 255, "DXT1 without alpha: index 3 is opaque black");
    /* DXT3: alpha nibbles 0x0, 0xF, 0x8 ... ; colour green */
    static const unsigned char d3[16] = {0xF0, 0x08, 0, 0, 0, 0, 0, 0, 0xE0, 0x07, 0xE0, 0x07, 0, 0, 0, 0};
    es_bc_decode(3, d3, 4, 4, o);
    CHECK(o[1] == 255 && o[0] == 0 && o[3] == 0 && o[7] == 255 && o[11] == 136, "DXT3: alpha %d %d %d, green %d", o[3], o[7], o[11], o[1]);
    /* DXT5 alpha: a0 = 200 > a1 = 100: index 2 = (6*200 + 100) / 7 = 185; a0 <= a1: index 6 = 0, index 7 = 255 */
    static const unsigned char d5a[16] = {200, 100, 0x88, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};      /* indices: 0, 1, 2, 0... */
    es_bc_decode(4, d5a, 4, 4, o);
    CHECK(o[3] == 200 && o[7] == 100 && o[11] == 185 && o[0] == 255, "DXT5 alpha steps: %d %d %d", o[3], o[7], o[11]);
    static const unsigned char d5b[16] = {100, 200, 0x3E, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};      /* indices: 6, 7, 0 */
    es_bc_decode(4, d5b, 4, 4, o);
    CHECK(o[3] == 0 && o[7] == 255 && o[11] == 100, "DXT5 alpha, four steps + 0 + 255: %d %d %d", o[3], o[7], o[11]);
    static const unsigned char r1[8] = {50, 50, 0, 0, 0, 0, 0, 0};
    es_bc_decode(9, r1, 4, 4, o);
    CHECK(o[0] == 50 && o[15] == 50, "RGTC1: %d", o[0]);
    static const unsigned char r2[16] = {50, 50, 0, 0, 0, 0, 0, 0, 90, 90, 0, 0, 0, 0, 0, 0};
    es_bc_decode(10, r2, 4, 4, o);
    CHECK(o[0] == 50 && o[1] == 90 && o[30] == 50 && o[31] == 90, "RGTC2: %d %d", o[0], o[1]);
    memset(o, 7, sizeof o);
    es_bc_decode(2, red, 2, 1, o);                                      /* a small mip level: only 2x1 pixels are written */
    CHECK(o[0] == 255 && o[4] == 255 && o[7] == 255 && o[8] == 7, "block larger than the level");
    CHECK(es_bc_size(1, 4, 4) == 8 && es_bc_size(4, 4, 4) == 16 && es_bc_size(2, 1, 1) == 8 && es_bc_size(4, 9, 5) == 96, "block sizes");
  }

  /* ---- uploads ---- */
  void (*TexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *) = es_sym("glTexImage2D");
  void (*TexSubImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *) = es_sym("glTexSubImage2D");
  void (*TexImage3D)(unsigned, int, int, int, int, int, int, unsigned, unsigned, const void *) = es_sym("glTexImage3D");
  void (*CTexImage2D)(unsigned, int, unsigned, int, int, int, int, const void *) = es_sym("glCompressedTexImage2D");
  static const unsigned char p4[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401, p4);
  CHECK(F.ifmt == 0x8058 && F.fmt == 0x1908 && F.type == 0x1401 && SAME(16, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16), "RGBA bytes pass as they are");
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x80E1, 0x1401, p4);
  CHECK(F.fmt == 0x1908 && SAME(16, 3, 2, 1, 4, 7, 6, 5, 8, 11, 10, 9, 12, 15, 14, 13, 16), "BGRA -> RGBA: fmt %#x %d %d %d %d", F.fmt, F.data[0], F.data[1], F.data[2], F.data[3]);
  CHECK(F.at_call_unpack[3] == 1 && unpack_default(), "unpack settings: tight for the call (%d), put back after (%d)", F.at_call_unpack[3], F.unpack[3]);
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x80E1, 0x8367, p4);
  CHECK(F.fmt == 0x1908 && F.type == 0x1401 && SAME(4, 3, 2, 1, 4), "BGRA + UNSIGNED_INT_8_8_8_8_REV");
  TexImage2D(0x0DE1, 0, 0x8051, 2, 2, 0, 0x80E1, 0x1401, p4);
  CHECK(F.ifmt == 0x8051 && F.fmt == 0x1907 && SAME(12, 3, 2, 1, 7, 6, 5, 11, 10, 9, 15, 14, 13), "BGRA into an RGB8 texture: 3 channels, fmt %#x", F.fmt);
  TexImage2D(0x0DE1, 0, 0x1907, 2, 2, 0, 0x1908, 0x1401, p4);
  CHECK(F.ifmt == 0x8051 && F.fmt == 0x1907 && SAME(6, 1, 2, 3, 5, 6, 7), "RGBA into an unsized RGB texture: ifmt %#x fmt %#x", F.ifmt, F.fmt);
  { static const unsigned char p3[24] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 0, 0, 11, 12, 13, 14, 15, 16, 17, 18, 19, 0, 0, 0};    /* 3 pixels a row, rows padded to 4 bytes */
    TexImage2D(0x0DE1, 0, 0x8058, 3, 2, 0, 0x80E0, 0x1401, p3);
    CHECK(F.fmt == 0x1908 && SAME(24, 3, 2, 1, 255, 6, 5, 4, 255, 9, 8, 7, 255, 13, 12, 11, 255, 16, 15, 14, 255, 19, 18, 17, 255), "BGR rows with padding into RGBA8: %d %d %d %d ...", F.data[0], F.data[1], F.data[2], F.data[3]);
    F.unpack[0] = 4; F.unpack[1] = 1; F.unpack[2] = 1; F.unpack[3] = 1;         /* row length 4, skip 1 row and 1 pixel, alignment 1 */
    TexImage2D(0x0DE1, 0, 0x8051, 2, 1, 0, 0x1907, 0x1401, p3);
    CHECK(F.have_data && SAME(6, 1, 2, 3, 4, 5, 6) && F.at_call_unpack[0] == 4, "RGB into RGB8 is not touched, the program's unpack settings stay");
    TexImage2D(0x0DE1, 0, 0x8051, 2, 1, 0, 0x80E0, 0x1401, p3);
    CHECK(SAME(6, 16, 15, 14, 19, 18, 17) && F.at_call_unpack[0] == 0 && F.unpack[0] == 4 && F.unpack[1] == 1 && F.unpack[2] == 1, "row length and skips are followed: %d %d %d %d %d %d", F.data[0], F.data[1], F.data[2], F.data[3], F.data[4], F.data[5]);
    F.unpack[0] = F.unpack[1] = F.unpack[2] = 0; F.unpack[3] = 4;
  }
  { static const unsigned char w4[4] = {0x21, 0x43, 0xFF, 0x0F};                 /* 0x4321: A=4 R=3 G=2 B=1 (BGRA, 4_4_4_4_REV); 0x0FFF: A=0, white */
    TexImage2D(0x0DE1, 0, 0x8058, 2, 1, 0, 0x80E1, 0x8365, w4);
    CHECK(F.fmt == 0x1908 && F.type == 0x1401 && SAME(8, 0x33, 0x22, 0x11, 0x44, 255, 255, 255, 0), "A4R4G4B4: %x %x %x %x", F.data[0], F.data[1], F.data[2], F.data[3]);
    static const unsigned char w5[4] = {0x00, 0xFC, 0x1F, 0x00};                 /* 0xFC00: A=1 R=31 G=0 B=0 (BGRA, 1_5_5_5_REV); 0x001F: blue, A=0 */
    TexImage2D(0x0DE1, 0, 0x8057, 2, 1, 0, 0x80E1, 0x8366, w5);
    CHECK(F.ifmt == 0x8057 && F.fmt == 0x1908 && SAME(8, 255, 0, 0, 255, 0, 0, 255, 0), "A1R5G5B5: %d %d %d %d", F.data[0], F.data[1], F.data[2], F.data[3]);
    static const unsigned char w6[2] = {0xE0, 0x07};                             /* RGB 5_6_5: green */
    TexImage2D(0x0DE1, 0, 0x8051, 1, 1, 0, 0x1907, 0x8363, w6);
    CHECK(F.fmt == 0x1907 && F.type == 0x1401 && SAME(3, 0, 255, 0), "R5G6B5 into RGB8: %d %d %d", F.data[0], F.data[1], F.data[2]);
  }
  TexImage2D(0x0DE1, 0, 0x81A6, 8, 8, 0, 0x1902, 0x1406, 0);
  CHECK(F.ifmt == 0x81A6 && F.fmt == 0x1902 && F.type == 0x1405 && !F.have_data, "empty DEPTH_COMPONENT24: type %#x", F.type);
  TexImage2D(0x0DE1, 0, 0x8058, 8, 8, 0, 0x80E1, 0x1401, 0);
  CHECK(F.ifmt == 0x8058 && F.fmt == 0x1908 && F.type == 0x1401, "empty RGBA8 asked with BGRA");
  TexImage2D(0x0DE1, 0, 0x1908, 8, 8, 0, 0x1908, 0x1406, 0);
  CHECK(F.ifmt == 0x8058 && F.fmt == 0x1908 && F.type == 0x1401, "empty unsized RGBA: ifmt %#x type %#x", F.ifmt, F.type);
  TexImage2D(0x0DE1, 0, 0x881A, 8, 8, 0, 0x1908, 0x1401, 0);
  CHECK(F.ifmt == 0x881A && F.type == 0x140B, "empty RGBA16F: type %#x", F.type);
  TexImage2D(0x0DE1, 0, 0x84F9, 8, 8, 0, 0x84F9, 0x84FA, 0);
  CHECK(F.ifmt == 0x88F0 && F.fmt == 0x84F9 && F.type == 0x84FA, "empty DEPTH_STENCIL: ifmt %#x", F.ifmt);
  F.tex_ifmt = 0x8051;
  TexSubImage2D(0x0DE1, 0, 0, 0, 2, 2, 0x80E1, 0x1401, p4);
  CHECK(F.fmt == 0x1907 && SAME(6, 3, 2, 1, 7, 6, 5), "glTexSubImage2D, BGRA into an RGB8 texture");
  F.tex_ifmt = 0x8058;
  TexSubImage2D(0x0DE1, 0, 0, 0, 2, 2, 0x80E1, 0x1401, p4);
  CHECK(F.fmt == 0x1908 && SAME(8, 3, 2, 1, 4, 7, 6, 5, 8), "glTexSubImage2D, BGRA into an RGBA8 texture");
  TexImage3D(0x8C1A, 0, 0x8058, 1, 1, 2, 0, 0x80E1, 0x1401, p4);
  CHECK(F.d == 2 && F.fmt == 0x1908 && SAME(8, 3, 2, 1, 4, 7, 6, 5, 8), "two layers, BGRA");
  /* from a buffer object: the bytes are read from the buffer, the copy is handed over with no buffer bound */
  memcpy(F.pbuf + 8, p4, 16); F.pbo = 5;
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x80E1, 0x1401, (void *)8);
  CHECK(F.at_call_pbo == 0 && F.pbo == 5 && F.fmt == 0x1908 && F.map_access == 1 && F.map_len == 16, "buffer object: unbound for the call (%d), bound again (%d), mapped %ld bytes for reading", F.at_call_pbo, F.pbo, F.map_len);
  TexImage2D(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401, (void *)8);
  CHECK(F.at_call_pbo == 5 && F.fmt == 0x1908, "buffer object, a layout ES takes: left alone");
  F.pbo = 0;
  /* a float texture in BGRA order: not reordered here, red and blue swapped when read */
  TexImage2D(0x0DE1, 0, 0x8814, 1, 1, 0, 0x80E1, 0x1406, p4);
  CHECK(F.fmt == 0x1908 && F.type == 0x1406 && F.swz[0] == 0x1905 && F.swz[2] == 0x1903, "BGRA floats: swizzle %#x %#x", F.swz[0], F.swz[2]);

  { static const unsigned char red[8] = {0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0};
    CTexImage2D(0x0DE1, 0, 0x83F1, 4, 4, 0, 8, red);
    CHECK(F.compressed && F.ifmt == 0x83F1 && F.size == 8, "S3TC handed over as it is when the device takes it");
    G.s3tc = 0;
    CTexImage2D(0x0DE1, 0, 0x83F1, 4, 4, 0, 8, red);
    CHECK(!F.compressed && F.ifmt == 0x8058 && F.fmt == 0x1908 && F.type == 0x1401 && SAME(8, 255, 0, 0, 255, 255, 0, 0, 255), "S3TC decoded when the device does not take it: ifmt %#x", F.ifmt);
    G.s3tc_srgb = 0;
    CTexImage2D(0x0DE1, 0, 0x8C4D, 4, 4, 0, 8, red);
    CHECK(!F.compressed && F.ifmt == 0x8C43, "sRGB S3TC decoded into SRGB8_ALPHA8: %#x", F.ifmt);
    CHECK(es_ifmt(0x83F3, 0) == 0x8058 && es_ifmt(0x8C4F, 0) == 0x8C43, "storage for decoded textures");
    G.s3tc = G.s3tc_srgb = 1;
    CHECK(es_ifmt(0x83F3, 0) == 0x83F3, "storage for S3TC the device takes");
    CHECK(es_ifmt(0x8C41, 0) == 0x8C43 && es_ifmt(0x8C40, 0x1401) == 0x8C43 && es_ifmt_comps(es_ifmt(0x8C41, 0x1401)) == 4, "SRGB8 becomes SRGB8_ALPHA8 (OpenGL ES cannot draw into SRGB8)");
  }

  /* ---- states and small differences ---- */
  F.caps = 0; CALL("glEnable", void, (unsigned))(0x809D);
  CHECK(F.caps == 0, "GL_MULTISAMPLE is not passed on");
  CALL("glEnable", void, (unsigned))(0x8F9D);
  CHECK(F.cap == 0x8D69, "PRIMITIVE_RESTART -> PRIMITIVE_RESTART_FIXED_INDEX: %#x", F.cap);
  CALL("glEnable", void, (unsigned))(0x0B71);
  CHECK(F.cap == 0x0B71, "DEPTH_TEST passes");
  CHECK(CALL("glIsEnabled", unsigned char, (unsigned))(0x884F) == 1 && CALL("glIsEnabled", unsigned char, (unsigned))(0x0B20) == 0, "glIsEnabled of states ES does not have");
  CALL("glClearDepth", void, (double))(0.25);
  CHECK(F.depth == 0.25f, "glClearDepth -> glClearDepthf");
  CALL("glDrawBuffer", void, (unsigned))(0x8CE1);
  CHECK(F.ndb == 2 && F.db[0] == 0 && F.db[1] == 0x8CE1, "glDrawBuffer(COLOR_ATTACHMENT1): %d %#x %#x", F.ndb, F.db[0], F.db[1]);
  CALL("glDrawBuffer", void, (unsigned))(0x0404);
  CHECK(F.ndb == 1 && F.db[0] == 0x0405, "glDrawBuffer(FRONT) -> BACK");
  CALL("glDrawBuffer", void, (unsigned))(0);
  CHECK(F.ndb == 1 && F.db[0] == 0, "glDrawBuffer(NONE)");
  CALL("glMapBuffer", void *, (unsigned, unsigned))(0x8892, 0x88B9);
  CHECK(F.map_access == 2 && F.map_len == 100, "glMapBuffer(WRITE_ONLY) -> glMapBufferRange: access %#x length %ld", F.map_access, F.map_len);
  CALL("glMapBuffer", void *, (unsigned, unsigned))(0x8892, 0x88BA);
  CHECK(F.map_access == 3, "glMapBuffer(READ_WRITE)");
  CALL("glTexParameteri", void, (unsigned, unsigned, int))(0x0DE1, 0x2802, 0x2900);
  CHECK(F.cap2 == 0x812F, "GL_CLAMP -> CLAMP_TO_EDGE");
  F.caps = 0; CALL("glTexParameterf", void, (unsigned, unsigned, float))(0x0DE1, 0x8501, -0.5f);
  CHECK(F.caps == 0, "TEXTURE_LOD_BIAS is not passed on");
  { int v[4] = {0x1903, 0x1903, 0x1903, 1};
    CALL("glTexParameteriv", void, (unsigned, unsigned, const int *))(0x0DE1, 0x8E46, v);
    CHECK(F.swz[0] == 0x1903 && F.swz[1] == 0x1903 && F.swz[2] == 0x1903 && F.swz[3] == 1, "TEXTURE_SWIZZLE_RGBA, one by one");
  }
  { int v = 0;
    void (*gi)(unsigned, int *) = es_sym("glGetIntegerv");
    gi(0x821B, &v); CHECK(v == 3, "MAJOR_VERSION %d", v);
    gi(0x821C, &v); CHECK(v == 3, "MINOR_VERSION %d", v);
    gi(0x9126, &v); CHECK(v == 1, "core profile");
    gi(0x0C01, &v); CHECK(v == 0x0405, "DRAW_BUFFER %#x", v);
    gi(0x0D33, &v); CHECK(v == 7, "other values come from the library");
    snprintf(G.version, sizeof G.version, "3.3.0 (Core Profile) on stand-in");
    const unsigned char *(*gs)(unsigned) = es_sym("glGetString");
    CHECK(!strncmp((const char *)gs(0x1F02), "3.3.0", 5) && !strcmp((const char *)gs(0x8B8C), "3.30") && !strcmp((const char *)gs(0x1F01), "Stand-in renderer"), "glGetString");
  }
  CHECK(es_sym("glPrimitiveRestartIndex") == 0 && es_sym("glClearDepthf") != 0, "functions ES has and has not");
  CHECK(es_vendor_name("glMultiTexCoord2fARB") && es_vendor_name("glFooEXT") && !es_vendor_name("glTexImage2D") && !es_vendor_name("glUniform1i") && !es_vendor_name("glGetStringi"), "extension names");
  CHECK(es_has("GL_A GL_EXT_texture_compression_s3tc GL_B ", "GL_EXT_texture_compression_s3tc") && !es_has("GL_EXT_texture_compression_s3tc_srgb ", "GL_EXT_texture_compression_s3tc"), "whole extension names only");
  CHECK(unpack_default(), "unpack settings as at the start");

  printf("OpenGL 3.3 on OpenGL ES layer: %d checks, %d wrong\n", g_checks, g_bad);
  if (g_bad && g_logn) printf("--- the layer's log\n%s", g_log);
  return g_bad != 0;
}
