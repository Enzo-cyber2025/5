/* Test program for runtime/vkr.c (the renderer written on Vulkan). Not the game: a few drawings with known results,
 * asked for through the same OpenGL function names the game uses, and the picture checked pixel by pixel.
 *   test_vkr <vulkan library> <shader pack> <t.vert> <t.frag> [out.ppm] */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int vkr_init(void *vulkan_library, int width, int height);
void *vkr_sym(const char *name);
void vkr_pack_set(const void *data, size_t size);
int vkr_present(uint8_t *rgba_top_down);
void vkr_report(const char *when);
int vkr_window(void *native_window, int w, int h);
int vkr_show(const uint8_t *overlay, int changed, uint8_t *readback);
int vkr_direct(void);
int vkr_device_type(unsigned *loader_version, unsigned *device_version);
long vkr_stat(int which);

#define GL(ret, name, ...) ((ret (*)(__VA_ARGS__))need(#name))
static void *need(const char *n) { void *p = vkr_sym(n); if (!p) { printf("no function %s\n", n); exit(2); } return p; }
static char *slurp(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb"); if (!f) { printf("cannot read %s\n", path); exit(2); }
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  char *b = malloc((size_t)sz + 1); if (fread(b, 1, (size_t)sz, f) != (size_t)sz) exit(2);
  b[sz] = 0; fclose(f); if (n) *n = (size_t)sz; return b;
}
enum { W = 64, H = 64 };
static uint8_t px[W * H * 4];
static int checks, wrong;
/* x, y in OpenGL's sense: y = 0 is the bottom row */
static uint8_t shot[W * H * 4];
/* a picture as it went to the screen; x, y from the top left */
static void expect_shown(const char *what, int x, int y, int r, int g, int b) {
  const uint8_t *p = &shot[(y * W + x) * 4];
  checks++;
  if (abs(p[0] - r) > 2 || abs(p[1] - g) > 2 || abs(p[2] - b) > 2) { wrong++; printf("WRONG %s at (%d,%d from the top): %d %d %d, expected %d %d %d\n", what, x, y, p[0], p[1], p[2], r, g, b); }
}
static void expect_true(const char *what, int ok, long a, long b) { checks++; if (!ok) { wrong++; printf("WRONG %s (%ld, %ld)\n", what, a, b); } }
static void expect(const char *what, int x, int y, int r, int g, int b) {
  const uint8_t *p = &px[((H - 1 - y) * W + x) * 4];
  checks++;
  if (abs(p[0] - r) > 2 || abs(p[1] - g) > 2 || abs(p[2] - b) > 2) { wrong++; printf("WRONG %s at (%d,%d): %d %d %d, expected %d %d %d\n", what, x, y, p[0], p[1], p[2], r, g, b); }
}
typedef struct { float pos[3]; uint8_t col[4]; float uv[2]; } Vtx;
int main(int argc, char **argv) {
  if (argc < 5) { printf("usage: test_vkr <vulkan library> <pack> <vert> <frag> [out.ppm]\n"); return 2; }
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib || !vkr_init(lib, W, H)) { printf("RESULT vkr test: no Vulkan 1.3 here, nothing checked\n"); return 3; }
  size_t pn; char *pack = slurp(argv[2], &pn); vkr_pack_set(pack, pn);
  const char *vs_text = slurp(argv[3], 0), *fs_text = slurp(argv[4], 0);
  unsigned vs = GL(unsigned, glCreateShader, unsigned)(0x8B31), fs = GL(unsigned, glCreateShader, unsigned)(0x8B30);
  /* as the game does it: the text with one byte before it (and here in two pieces); the shader is still found */
  const char *vs_two[2] = {"\n", vs_text};
  GL(void, glShaderSource, unsigned, int, const char **, const int *)(vs, 2, vs_two, 0);
  GL(void, glShaderSource, unsigned, int, const char **, const int *)(fs, 1, &fs_text, 0);
  GL(void, glCompileShader, unsigned)(vs); GL(void, glCompileShader, unsigned)(fs);
  unsigned prog = GL(unsigned, glCreateProgram, void)();
  GL(void, glAttachShader, unsigned, unsigned)(prog, vs); GL(void, glAttachShader, unsigned, unsigned)(prog, fs);
  GL(void, glBindFragDataLocation, unsigned, unsigned, const char *)(prog, 0, "cg_FragColor");
  GL(void, glBindFragDataLocation, unsigned, unsigned, const char *)(prog, 1, "cg_FragData1");
  GL(void, glLinkProgram, unsigned)(prog);
  int ok = 0; GL(void, glGetProgramiv, unsigned, unsigned, int *)(prog, 0x8B82, &ok);
  checks++; if (!ok) { wrong++; printf("WRONG the program did not link\n"); printf("RESULT vkr test: %d checks, %d wrong\n", checks, wrong); return 1; }
  int (*uloc)(unsigned, const char *) = GL(int, glGetUniformLocation, unsigned, const char *);
  int l_mvp = uloc(prog, "_mvp"), l_off = uloc(prog, "_offset"), l_tint = uloc(prog, "_tint"), l_use = uloc(prog, "_use_tex"), l_tex = uloc(prog, "_tex0");
  checks++; if (l_mvp < 0 || l_off < 0 || l_tint < 0 || l_use < 0 || l_tex < 0 || uloc(prog, "_nothing") != -1) { wrong++; printf("WRONG uniform locations %d %d %d %d %d\n", l_mvp, l_off, l_tint, l_use, l_tex); }
  checks++; if (GL(int, glGetAttribLocation, unsigned, const char *)(prog, "ATTR8") != 8) { wrong++; printf("WRONG ATTR8 is not location 8\n"); }
  void (*u4)(int, int, const float *) = GL(void, glUniform4fv, int, int, const float *);
  void (*u1)(int, int, const float *) = GL(void, glUniform1fv, int, int, const float *);
  GL(void, glUseProgram, unsigned)(prog);
  float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, zero4[4] = {0, 0, 0, 0}, white[4] = {1, 1, 1, 1}, f0 = 0, f1 = 1;
  u4(l_mvp, 4, ident); u4(l_off, 1, zero4); u4(l_tint, 1, white); u1(l_use, 1, &f0);
  GL(void, glUniform1i, int, int)(l_tex, 3);
  /* a quad over the left half, counter-clockwise, at depth 0 (two triangles through an index buffer) */
  Vtx quad[4] = {{{-1, -1, 0}, {255, 255, 255, 255}, {0, 0}}, {{0, -1, 0}, {255, 255, 255, 255}, {1, 0}}, {{0, 1, 0}, {255, 255, 255, 255}, {1, 1}}, {{-1, 1, 0}, {255, 255, 255, 255}, {0, 1}}};
  uint16_t idx[12] = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};          /* the last six: the same quad the other way round */
  unsigned buf[3]; GL(void, glGenBuffers, int, unsigned *)(3, buf);
  void (*bindbuf)(unsigned, unsigned) = GL(void, glBindBuffer, unsigned, unsigned);
  bindbuf(0x8892, buf[0]); GL(void, glBufferStorage, unsigned, intptr_t, const void *, unsigned)(0x8892, sizeof quad, 0, 0x2 | 0x40 | 0x80);
  Vtx *mapped = GL(void *, glMapBufferRange, unsigned, intptr_t, intptr_t, unsigned)(0x8892, 0, sizeof quad, 0x2 | 0x40 | 0x80);
  memcpy(mapped, quad, sizeof quad);
  unsigned vao; GL(void, glGenVertexArrays, int, unsigned *)(1, &vao); GL(void, glBindVertexArray, unsigned)(vao);
  bindbuf(0x8893, buf[1]); GL(void, glBufferStorage, unsigned, intptr_t, const void *, unsigned)(0x8893, sizeof idx, idx, 0);
  float inst[2][4] = {{0, 0, 0, 0}, {1, 0, 0, 0}};
  bindbuf(0x8892, buf[2]); GL(void, glBufferStorage, unsigned, intptr_t, const void *, unsigned)(0x8892, sizeof inst, inst, 0);
  void (*fmt)(unsigned, int, unsigned, uint8_t, unsigned) = GL(void, glVertexAttribFormat, unsigned, int, unsigned, uint8_t, unsigned);
  void (*en)(unsigned) = GL(void, glEnableVertexAttribArray, unsigned);
  void (*ab)(unsigned, unsigned) = GL(void, glVertexAttribBinding, unsigned, unsigned);
  fmt(0, 3, 0x1406, 0, 0); ab(0, 0); en(0);
  fmt(3, 4, 0x1401, 1, 12); ab(3, 0); en(3);
  fmt(8, 2, 0x1406, 0, 16); ab(8, 0); en(8);
  intptr_t offs[1] = {0}; int strides[1] = {sizeof(Vtx)};
  GL(void, glBindVertexBuffers, unsigned, int, const unsigned *, const intptr_t *, const int *)(0, 1, &buf[0], offs, strides);
  /* ATTR12 has no array yet: it reads 0, 0, 0, 1 and w is not used */
  void (*clearcolor)(float, float, float, float) = GL(void, glClearColor, float, float, float, float);
  void (*clear)(unsigned) = GL(void, glClear, unsigned);
  void (*draw)(unsigned, int, unsigned, const void *, int) = GL(void, glDrawElementsBaseVertex, unsigned, int, unsigned, const void *, int);
  void (*enable)(unsigned) = GL(void, glEnable, unsigned), (*disable)(unsigned) = GL(void, glDisable, unsigned);
  GL(void, glViewport, int, int, int, int)(0, 0, W, H);

  /* 1: clear, then a red quad on the left half */
  clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100);
  float red[4] = {1, 0, 0, 1}; u4(l_tint, 1, red);
  draw(4, 6, 0x1403, 0, 0);
  vkr_present(px);
  expect("1 cleared part", 48, 32, 0, 0, 255); expect("1 quad", 16, 32, 255, 0, 0); expect("1 quad edge", 31, 2, 255, 0, 0); expect("1 beside the quad", 33, 2, 0, 0, 255);

  /* 2: a 2x2 texture, nearest: texel (0,0) is at the bottom left as in OpenGL */
  unsigned tex[2]; GL(void, glGenTextures, int, unsigned *)(2, tex);
  GL(void, glActiveTexture, unsigned)(0x84C0 + 3);
  GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, tex[0]);
  uint8_t texels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255};   /* row 0: red, green; row 1: blue, yellow */
  GL(void, glTexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401, texels);
  unsigned samp; GL(void, glGenSamplers, int, unsigned *)(1, &samp);
  void (*sp)(unsigned, unsigned, int) = GL(void, glSamplerParameteri, unsigned, unsigned, int);
  sp(samp, 0x2801, 0x2600); sp(samp, 0x2800, 0x2600); sp(samp, 0x2802, 0x812F); sp(samp, 0x2803, 0x812F);
  GL(void, glBindSampler, unsigned, unsigned)(3, samp);
  u4(l_tint, 1, white); u1(l_use, 1, &f1);
  clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px);
  expect("2 texel 0,0", 8, 16, 255, 0, 0); expect("2 texel 1,0", 24, 16, 0, 255, 0); expect("2 texel 0,1", 8, 48, 0, 0, 255); expect("2 texel 1,1", 24, 48, 255, 255, 0);

  /* 3: culling the back faces: the counter-clockwise quad stays, the clockwise one goes */
  u1(l_use, 1, &f0); enable(0x0B44);
  clear(0x4000 | 0x100); u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("3 front face kept", 16, 32, 255, 0, 0);
  clear(0x4000 | 0x100); draw(4, 6, 0x1403, (void *)(6 * 2), 0);
  vkr_present(px); expect("3 back face culled", 16, 32, 0, 0, 255);
  disable(0x0B44);

  /* 4: depth: a near green quad, then a far red one over the same place loses; z = -0.5 is nearer than z = 0.5 */
  enable(0x0B71);
  float green[4] = {0, 1, 0, 1}, nearer[4] = {0, 0, -0.5f, 0}, farther[4] = {0, 0, 0.5f, 0};
  clear(0x4000 | 0x100);
  u4(l_off, 1, nearer); u4(l_tint, 1, green); draw(4, 6, 0x1403, 0, 0);
  u4(l_off, 1, farther); u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("4 nearer wins", 16, 32, 0, 255, 0);
  float outside[4] = {0, 0, 1.5f, 0};                               /* beyond the far plane: clipped away */
  clear(0x4000 | 0x100); u4(l_off, 1, outside); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("4 beyond the far plane", 16, 32, 0, 0, 255);
  float at_near[4] = {0, 0, -0.999f, 0};                            /* just inside OpenGL's near plane at z = -1: must be drawn */
  clear(0x4000 | 0x100); u4(l_off, 1, at_near); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("4 just inside the near plane", 16, 32, 255, 0, 0);
  disable(0x0B71); u4(l_off, 1, zero4);

  /* 5: two instances through a per-instance offset (ATTR12): the second lands on the right half */
  fmt(12, 4, 0x1406, 0, 0); ab(12, 1); en(12);
  int istr[1] = {16};
  GL(void, glBindVertexBuffers, unsigned, int, const unsigned *, const intptr_t *, const int *)(1, 1, &buf[2], offs, istr);
  GL(void, glVertexBindingDivisor, unsigned, unsigned)(1, 1);
  clear(0x4000 | 0x100); u4(l_tint, 1, green);
  GL(void, glDrawElementsInstancedBaseVertex, unsigned, int, unsigned, const void *, int, int)(4, 6, 0x1403, 0, 2, 0);
  vkr_present(px); expect("5 first instance", 16, 32, 0, 255, 0); expect("5 second instance", 48, 32, 0, 255, 0);
  GL(void, glDisableVertexAttribArray, unsigned)(12);

  /* 6: into a texture with two colour outputs, then that texture onto the window; gl_FragCoord.y counts from the bottom */
  unsigned fbo; GL(void, glGenFramebuffers, int, unsigned *)(1, &fbo);
  unsigned rt[2]; GL(void, glGenTextures, int, unsigned *)(2, rt);
  GL(void, glActiveTexture, unsigned)(0x84C0);
  for (int i = 0; i < 2; i++) {
    GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, rt[i]);
    GL(void, glTexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)(0x0DE1, 0, 0x8058, W, H, 0, 0x1908, 0x1401, 0);
  }
  void (*bindfb)(unsigned, unsigned) = GL(void, glBindFramebuffer, unsigned, unsigned);
  bindfb(0x8D40, fbo);
  GL(void, glFramebufferTexture2D, unsigned, unsigned, unsigned, unsigned, int)(0x8D40, 0x8CE0, 0x0DE1, rt[0], 0);
  GL(void, glFramebufferTexture2D, unsigned, unsigned, unsigned, unsigned, int)(0x8D40, 0x8CE1, 0x0DE1, rt[1], 0);
  unsigned bufs[2] = {0x8CE0, 0x8CE1}; GL(void, glDrawBuffers, int, const unsigned *)(2, bufs);
  checks++; if (GL(unsigned, glCheckFramebufferStatus, unsigned)(0x8D40) != 0x8CD5) { wrong++; printf("WRONG the framebuffer is not complete\n"); }
  clearcolor(0, 0, 0, 1); clear(0x4000);
  u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
  bindfb(0x8D40, 0);
  clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100);
  bindfb(0x8CA8, fbo); GL(void, glReadBuffer, unsigned)(0x8CE1);
  GL(void, glBlitFramebuffer, int, int, int, int, int, int, int, int, unsigned, unsigned)(0, 0, W, H, 0, 0, W, H, 0x4000, 0x2600);
  vkr_present(px);
  expect("6 second output, low row", 16, 8, (int)(8.5 / 64 * 255 + 0.5), 64, 128); expect("6 second output, high row", 16, 56, (int)(56.5 / 64 * 255 + 0.5), 64, 128); expect("6 second output, not drawn", 48, 8, 0, 0, 0);
  /* the first output read as a texture by a quad on the window */
  GL(void, glActiveTexture, unsigned)(0x84C0 + 3); GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, rt[0]);
  u4(l_tint, 1, white); u1(l_use, 1, &f1);
  clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px);
  expect("6 first output as a texture, its left half", 8, 32, 255, 0, 0); expect("6 first output as a texture, its right half", 24, 32, 0, 0, 0);
  /* a copy turned upside down and made narrower: the top half of the second output into the bottom left quarter */
  GL(void, glBlitFramebuffer, int, int, int, int, int, int, int, int, unsigned, unsigned)(0, H, W, H / 2, 0, 0, W / 2, H / 2, 0x4000, 0x2600);
  vkr_present(px);
  expect("6 flipped copy, bottom", 8, 2, (int)(61.5 / 64 * 255 + 0.5), 64, 128); expect("6 flipped copy, top", 8, 29, (int)(34.5 / 64 * 255 + 0.5), 64, 128);

  /* 7: scissor and blending; glReadPixels gives rows from the bottom */
  u1(l_use, 1, &f0); bindfb(0x8CA8, 0);
  clearcolor(0, 0, 0, 1); clear(0x4000 | 0x100);
  enable(0x0C11); GL(void, glScissor, int, int, int, int)(0, 0, 16, 16);
  clearcolor(1, 1, 1, 1); clear(0x4000);
  disable(0x0C11);
  enable(0x0BE2); GL(void, glBlendFunc, unsigned, unsigned)(0x0302, 0x0303);
  float half_green[4] = {0, 1, 0, 0.5f}; u4(l_tint, 1, half_green);
  draw(4, 6, 0x1403, 0, 0);
  disable(0x0BE2);
  uint8_t rp[4 * 4 * 4];
  GL(void, glReadPixels, int, int, int, int, unsigned, unsigned, void *)(14, 14, 4, 4, 0x1908, 0x1401, rp);
  checks += 2;
  if (abs(rp[0] - 128) > 2 || abs(rp[1] - 255) > 2 || abs(rp[2] - 128) > 2) { wrong++; printf("WRONG 7 read back inside the scissor: %d %d %d\n", rp[0], rp[1], rp[2]); }
  if (abs(rp[(3 * 4 + 3) * 4] - 0) > 2 || abs(rp[(3 * 4 + 3) * 4 + 1] - 128) > 2) { wrong++; printf("WRONG 7 read back outside the scissor: %d %d %d\n", rp[(3 * 4 + 3) * 4], rp[(3 * 4 + 3) * 4 + 1], rp[(3 * 4 + 3) * 4 + 2]); }
  vkr_present(px);
  expect("7 blended over white", 4, 4, 128, 255, 128); expect("7 blended over black", 20, 40, 0, 128, 0);

  /* 8: a fence, then new vertex data through the mapping that stayed open */
  void *sync = GL(void *, glFenceSync, unsigned, unsigned)(0x9117, 0);
  unsigned wr = GL(unsigned, glClientWaitSync, void *, unsigned, uint64_t)(sync, 1, 1000000000ull);
  checks++; if (wr != 0x911A && wr != 0x911C) { wrong++; printf("WRONG 8 the fence was not reached: %#x\n", wr); }
  GL(void, glDeleteSync, void *)(sync);
  for (int i = 0; i < 4; i++) mapped[i].pos[0] += 1.0f;             /* the quad moves to the right half */
  clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100); u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("8 moved quad", 48, 32, 255, 0, 0); expect("8 where it was", 16, 32, 0, 0, 255);

  /* (the quad is on the right half from here on)
     9: an sRGB texture as the target: written as plain numbers while GL_FRAMEBUFFER_SRGB is off, converted while it is on;
        read as a texture it is always converted back */
  unsigned st; GL(void, glGenTextures, int, unsigned *)(1, &st);
  GL(void, glActiveTexture, unsigned)(0x84C0 + 3); GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, st);
  GL(void, glTexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)(0x0DE1, 0, 0x8C43, W, H, 0, 0x1908, 0x1401, 0);
  GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, tex[0]);
  unsigned fbo2; GL(void, glGenFramebuffers, int, unsigned *)(1, &fbo2);
  float grey[4] = {0.5f, 0.5f, 0.5f, 1};
  for (int srgb = 0; srgb < 2; srgb++) {
    bindfb(0x8D40, fbo2);
    GL(void, glFramebufferTexture2D, unsigned, unsigned, unsigned, unsigned, int)(0x8D40, 0x8CE0, 0x0DE1, st, 0);
    if (srgb) enable(0x8DB9); else disable(0x8DB9);
    clearcolor(0, 0, 0, 1); clear(0x4000);
    u4(l_tint, 1, grey); u1(l_use, 1, &f0); draw(4, 6, 0x1403, 0, 0);
    bindfb(0x8CA9, 0); bindfb(0x8CA8, fbo2); GL(void, glReadBuffer, unsigned)(0x8CE0);
    disable(0x8DB9);
    GL(void, glBlitFramebuffer, int, int, int, int, int, int, int, int, unsigned, unsigned)(0, 0, W, H, 0, 0, W, H, 0x4000, 0x2600);
    vkr_present(px);
    expect(srgb ? "9 sRGB target, conversion on: stored value" : "9 sRGB target, conversion off: stored value", 48, 32, srgb ? 188 : 128, srgb ? 188 : 128, srgb ? 188 : 128);
    bindfb(0x8D40, 0);
    GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, st);
    clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100); u4(l_tint, 1, white); u1(l_use, 1, &f1); draw(4, 6, 0x1403, 0, 0);
    GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, tex[0]);
    vkr_present(px);
    expect(srgb ? "9 sRGB target, conversion on: read as a texture" : "9 sRGB target, conversion off: read as a texture", 56, 32, srgb ? 128 : 55, srgb ? 128 : 55, srgb ? 128 : 55);
  }

  /* 9b: the window itself takes the conversion while GL_FRAMEBUFFER_SRGB is on (as desktop OpenGL windows do), and not while it is off */
  bindfb(0x8D40, 0);
  enable(0x8DB9); clearcolor(0, 0, 0, 1); clear(0x4000 | 0x100); u4(l_tint, 1, grey); u1(l_use, 1, &f0); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("9b window, conversion on", 48, 32, 188, 188, 188);
  disable(0x8DB9); clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("9b window, conversion off", 48, 32, 128, 128, 128);

  /* 10: a compressed texture (BC1, one 4x4 block of pure green) with its smaller levels made by glGenerateMipmap of a plain one beside it */
  uint8_t bc1[8] = {0xE0, 0x07, 0xE0, 0x07, 0, 0, 0, 0};
  GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, tex[1]);
  GL(void, glCompressedTexImage2D, unsigned, int, unsigned, int, int, int, int, const void *)(0x0DE1, 0, 0x83F1, 4, 4, 0, 8, bc1);
  clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100); u4(l_tint, 1, white); u1(l_use, 1, &f1); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("10 compressed texture", 48, 32, 0, 255, 0);
  unsigned mt; GL(void, glGenTextures, int, unsigned *)(1, &mt);
  GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, mt);
  static uint8_t big[8 * 8 * 4];
  for (int i = 0; i < 64; i++) { big[i * 4] = (i % 8 < 4) ? 255 : 0; big[i * 4 + 1] = 0; big[i * 4 + 2] = (i % 8 < 4) ? 0 : 255; big[i * 4 + 3] = 255; }   /* left half red, right half blue */
  GL(void, glTexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)(0x0DE1, 0, 0x8058, 8, 8, 0, 0x1908, 0x1401, big);
  GL(void, glGenerateMipmap, unsigned)(0x0DE1);
  sp(samp, 0x2801, 0x2700); GL(void, glSamplerParameterf, unsigned, unsigned, float)(samp, 0x813A, 3.0f);   /* nearest, from the smallest level only (1x1): the average */
  clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
  vkr_present(px); expect("10 smallest level made by glGenerateMipmap", 48, 32, 128, 0, 128);
  sp(samp, 0x2801, 0x2600); GL(void, glSamplerParameterf, unsigned, unsigned, float)(samp, 0x813A, -1000.0f);

  /* 11: many small textures and buffers alive at once (more than the 4096 memory blocks many phones give out): the renderer takes
     few large blocks from the device and hands out pieces; what each texture holds stays its own */
  {
    enum { NT = 5000, NB = 3000 };
    static unsigned many[NT], bufs[NB];
    long pieces0 = vkr_stat(2);
    GL(void, glGenTextures, int, unsigned *)(NT, many);
    GL(void, glGenBuffers, int, unsigned *)(NB, bufs);
    u4(l_tint, 1, white); u1(l_use, 1, &f1);
    for (int i = 0; i < NT; i++) {
      uint8_t t[16 * 4];
      for (int k = 0; k < 16; k++) { t[k * 4] = (uint8_t)(i & 255); t[k * 4 + 1] = (uint8_t)(i >> 8); t[k * 4 + 2] = 77; t[k * 4 + 3] = 255; }
      GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, many[i]);
      GL(void, glTexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)(0x0DE1, 0, 0x8058, 4, 4, 0, 0x1908, 0x1401, t);
      draw(4, 6, 0x1403, 0, 0);                            /* (a texture gets its image when it is first drawn with) */
    }
    for (int i = 0; i < NB; i++) { uint8_t d[256]; memset(d, i & 255, sizeof d); bindbuf(0x8892, bufs[i]); GL(void, glBufferData, unsigned, intptr_t, const void *, unsigned)(0x8892, sizeof d, d, 0x88E4); }
    long pieces = vkr_stat(2) - pieces0, blocks = vkr_stat(1);
    expect_true("11 textures and buffers got memory", pieces >= NT + NB, pieces, NT + NB);
    if (!getenv("RECOMP_VKR_NO_POOL")) expect_true("11 few memory blocks for many textures and buffers", blocks < 64, blocks, pieces);
    static const int look[3] = {0, 1234, NT - 1};
    for (int k = 0; k < 3; k++) {
      GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, many[look[k]]);
      clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
      vkr_present(px); expect("11 one of many textures", 48, 32, look[k] & 255, look[k] >> 8, 77);
    }
    GL(void, glBindTexture, unsigned, unsigned)(0x0DE1, mt);
    GL(void, glDeleteTextures, int, const unsigned *)(NT, many);
    GL(void, glDeleteBuffers, int, const unsigned *)(NB, bufs);
    bindbuf(0x8892, buf[2]);
    float purple[4] = {0.5f, 0, 0.5f, 1}; u4(l_tint, 1, purple); u1(l_use, 1, &f0);     /* from here on the quad is plain purple */
    for (int k = 0; k < 3; k++) { clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0); vkr_present(px); }
    long left = vkr_stat(2) - pieces0;
    expect_true("11 the memory came back after deleting", left < 16, left, vkr_stat(0));
    expect("11 drawing goes on after deleting", 48, 32, 128, 0, 128);
    printf("memory: %ld textures and buffers were held in at most %ld blocks; after deleting: %ld blocks\n", pieces, blocks, vkr_stat(0));
  }

  /* 12: the screen. The finished picture goes to a window's own pictures (here a window that shows nothing) without being read back
     by the main processor, the app's controls laid over it; what went to the screen is read back only to check it. */
  {
    enable(0x0C11); GL(void, glScissor, int, int, int, int)(0, 0, W, 16); clearcolor(1, 0, 0, 1); clear(0x4000); disable(0x0C11);   /* the 16 bottom rows red */
    static uint8_t over[W * H * 4];
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        uint8_t *a = &over[(y * W + x) * 4], *b = &over[(y * W + 32 + x) * 4];
        a[0] = 255; a[1] = 255; a[2] = 0; a[3] = 255;      /* top left: a yellow square that hides what is under it */
        b[0] = 128; b[1] = 128; b[2] = 128; b[3] = 128;    /* beside it: white, half transparent (colours already multiplied by alpha) */
      }
    if (vkr_window((void *)1, W, H)) {
      int r = vkr_show(over, 1, shot);
      expect_true("12 the picture went to the screen", r == 1 && vkr_direct(), r, vkr_stat(4));
      expect_shown("12 control over the picture", 8, 8, 255, 255, 0);
      expect_shown("12 half transparent control", 40, 8, 192, 128, 192);
      expect_shown("12 the picture beside the controls", 56, 8, 128, 0, 128);
      expect_shown("12 the picture, cleared part", 8, 30, 0, 0, 255);
      expect_shown("12 the picture, bottom rows at the bottom", 8, 56, 255, 0, 0);
      expect_shown("12 the picture, bottom right", 56, 56, 255, 0, 0);
      r = vkr_show(0, 0, shot);
      expect_true("12 shown without controls", r == 1, r, 0);
      expect_shown("12 no control any more", 8, 8, 0, 0, 255);
      r = vkr_show(over, 0, shot);
      expect_true("12 shown with the controls kept from before", r == 1, r, 0);
      expect_shown("12 kept control", 8, 8, 255, 255, 0);
      for (int k = 0; k < 20; k++) r = vkr_show(over, k & 1, 0);                      /* many in a row, nothing read back */
      expect_true("12 twenty more pictures", r == 1 && vkr_stat(4) == 23, r, vkr_stat(4));
      vkr_window(0, 0, 0);                                                            /* the window goes away (app in the background) */
      expect_true("12 window given up", !vkr_direct() && vkr_show(over, 1, shot) == 0, vkr_direct(), 0);
      vkr_present(px); expect("12 the processor's copy still works", 48, 32, 128, 0, 128);
      expect_true("12 window taken again", vkr_window((void *)1, W, H) && vkr_show(over, 1, shot) == 1, vkr_direct(), vkr_stat(4));
      expect_shown("12 control after taking the window again", 8, 8, 255, 255, 0);
      expect_shown("12 picture after taking the window again", 56, 40, 128, 0, 128);
      vkr_window(0, 0, 0);
    } else printf("the screen: NOT CHECKED: this Vulkan has no window to show pictures on\n");
    clearcolor(0, 0, 1, 1);
  }
  /* 13: only with RECOMP_VKR_LATE=n, where the renderer takes the device to be n frames behind (a software device finishes at
     once; a telephone's does not). A fence is then not there at once, and what the program writes into a buffer that stays
     mapped before the device had finished with it is found and counted. */
  if (vkr_stat(9) > 0) {
    void *(*fence)(unsigned, unsigned) = GL(void *, glFenceSync, unsigned, unsigned);
    unsigned (*cws)(void *, unsigned, uint64_t) = GL(unsigned, glClientWaitSync, void *, unsigned, uint64_t);
    long ch0 = vkr_stat(7), rg0 = vkr_stat(8);
    Vtx keep = mapped[0];
    clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
    void *sy = fence(0x9117, 0);
    unsigned r0 = cws(sy, 0, 0);
    expect_true("13 the fence of a device that is behind is not there at once", r0 == 0x911B, (long)r0, 0);
    int st[1] = {0}; GL(void, glGetSynciv, void *, unsigned, int, int *, int *)(sy, 0x9114, 1, 0, st);
    expect_true("13 glGetSynciv says the same", st[0] == 0x9118, st[0], 0);
    unsigned r1 = cws(sy, 1, 1000000000ull);
    expect_true("13 waiting for the fence works", r1 == 0x911C || r1 == 0x911A, (long)r1, 0);
    GL(void, glGetSynciv, void *, unsigned, int, int *, int *)(sy, 0x9114, 1, 0, st);
    expect_true("13 glGetSynciv after the wait", st[0] == 0x9119, st[0], 0);
    mapped[0].pos[0] = -0.5f;                             /* allowed: the program waited */
    vkr_present(px);
    expect_true("13 a write after the fence is not counted", vkr_stat(7) == ch0 && vkr_stat(8) > rg0, vkr_stat(7) - ch0, vkr_stat(8) - rg0);
    mapped[0] = keep;
    clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0);
    fence(0x9117, 0);
    mapped[0].pos[0] = -0.5f;                             /* a mistake: nobody waited */
    vkr_present(px);
    expect_true("13 a write before the device had finished is counted", vkr_stat(7) == ch0 + 1, vkr_stat(7) - ch0, 0);
    mapped[0] = keep;
    for (int k = 0; k < 3; k++) { clear(0x4000 | 0x100); draw(4, 6, 0x1403, 0, 0); vkr_present(px); }
    expect("13 drawing goes on", 48, 32, 128, 0, 128);
    expect_true("13 nothing more was counted", vkr_stat(7) == ch0 + 1, vkr_stat(7) - ch0, 0);
  }
  /* 14: vertices brought in as the game's 2D screens do it: written into one buffer through an unsynchronized mapping, copied
     into the buffer the draws read (glCopyBufferSubData), drawn; the same places of both buffers again for the next piece.
     A device carries the copy out when it gets to it, not at the call: the copy must still take the bytes of the call, and
     the draws must come in the program's order between the copies. With RECOMP_VKR_COPY_PLAIN=1 (the renderer as it was)
     the two "kept" checks are expected to be WRONG: that run is the control that this check can tell the difference. */
  {
    void *(*map)(unsigned, intptr_t, intptr_t, unsigned) = GL(void *, glMapBufferRange, unsigned, intptr_t, intptr_t, unsigned);
    uint8_t (*unmap)(unsigned) = GL(uint8_t, glUnmapBuffer, unsigned);
    void (*copy)(unsigned, unsigned, intptr_t, intptr_t, intptr_t) = GL(void, glCopyBufferSubData, unsigned, unsigned, intptr_t, intptr_t, intptr_t);
    void (*bvb)(unsigned, int, const unsigned *, const intptr_t *, const int *) = GL(void, glBindVertexBuffers, unsigned, int, const unsigned *, const intptr_t *, const int *);
    Vtx left[4], right[4];
    memcpy(left, quad, sizeof quad); memcpy(right, quad, sizeof quad);
    for (int i = 0; i < 4; i++) right[i].pos[0] += 1.0f;                 /* the same quad over the right half */
    unsigned cb[2]; GL(void, glGenBuffers, int, unsigned *)(2, cb);
    bindbuf(0x8F36, cb[0]); GL(void, glBufferStorage, unsigned, intptr_t, const void *, unsigned)(0x8F36, sizeof quad, 0, 0x2 | 0x100);     /* written through mappings */
    bindbuf(0x8F37, cb[1]); GL(void, glBufferStorage, unsigned, intptr_t, const void *, unsigned)(0x8F37, sizeof quad, left, 0x100);        /* read by the draws */
    bvb(0, 1, &cb[1], offs, strides);
    GL(void, glBindFramebuffer, unsigned, unsigned)(0x8D40, 0); GL(void, glViewport, int, int, int, int)(0, 0, W, H);
    disable(0x0BE2); disable(0x0B71); disable(0x0B44); disable(0x0C11); disable(0x0B90);
    float green[4] = {0, 1, 0, 1};
    u4(l_mvp, 4, ident); u4(l_off, 1, zero4); u1(l_use, 1, &f0);
    long n0 = vkr_stat(11), k0 = vkr_stat(12);
#define STAGE(q) do { Vtx *m_ = map(0x8F36, 0, sizeof quad, 0x2 | 0x4 | 0x20); memcpy(m_, q, sizeof quad); unmap(0x8F36); } while (0)
    /* a: the draw sees what the copy brought */
    clearcolor(0, 0, 1, 1); clear(0x4000 | 0x100);
    STAGE(right); copy(0x8F36, 0x8F37, 0, 0, sizeof quad);
    u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
    vkr_present(px);
    expect("14 the draw reads what the copy brought", 48, 32, 255, 0, 0); expect("14 and nothing of what was there before", 16, 32, 0, 0, 255);
    /* b: the program writes its buffer again right after the copy, before anything was handed to the device */
    clear(0x4000 | 0x100);
    STAGE(right); copy(0x8F36, 0x8F37, 0, 0, sizeof quad);
    draw(4, 6, 0x1403, 0, 0);
    STAGE(left);
    vkr_present(px);
    expect("14 the copy kept the bytes of the call (expected WRONG with RECOMP_VKR_COPY_PLAIN)", 48, 32, 255, 0, 0); expect("14 the later bytes did not reach it", 16, 32, 0, 0, 255);
    /* c: two pieces in one picture through the same places: copy, draw, copy, draw */
    clear(0x4000 | 0x100);
    STAGE(right); copy(0x8F36, 0x8F37, 0, 0, sizeof quad); u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
    STAGE(left); copy(0x8F36, 0x8F37, 0, 0, sizeof quad); u4(l_tint, 1, green); draw(4, 6, 0x1403, 0, 0);
    vkr_present(px);
    expect("14 first piece where it was drawn (expected WRONG with RECOMP_VKR_COPY_PLAIN)", 48, 32, 255, 0, 0); expect("14 second piece where it was drawn", 16, 32, 0, 255, 0);
    /* d: many pictures of it, each piece moved a little, as an animation does */
    int bad = 0;
    for (int k = 0; k < 24; k++) {
      Vtx a[4], b2[4]; memcpy(a, right, sizeof a); memcpy(b2, left, sizeof b2);
      for (int i = 0; i < 4; i++) { a[i].pos[1] *= 0.5f + 0.02f * (float)k; b2[i].pos[1] *= 0.5f + 0.02f * (float)k; }
      clear(0x4000 | 0x100);
      STAGE(a); copy(0x8F36, 0x8F37, 0, 0, sizeof quad); u4(l_tint, 1, red); draw(4, 6, 0x1403, 0, 0);
      STAGE(b2); copy(0x8F36, 0x8F37, 0, 0, sizeof quad); u4(l_tint, 1, green); draw(4, 6, 0x1403, 0, 0);
      vkr_present(px);
      const uint8_t *pr = &px[((H - 1 - 32) * W + 48) * 4], *pl = &px[((H - 1 - 32) * W + 16) * 4], *pt = &px[((H - 1 - 63) * W + 48) * 4];
      if (!(pr[0] > 250 && pr[1] < 5) || !(pl[1] > 250 && pl[0] < 5) || !(pt[2] > 250 && pt[0] < 5)) bad++;   /* red right, green left, the top row still the background (k < 24: the quads end below it) */
    }
    expect_true("14 an animation of 24 pictures: every one right", bad == 0, bad, 24);
#undef STAGE
    expect_true("14 the copies were counted", vkr_stat(11) - n0 == 2 + 2 + 48, vkr_stat(11) - n0, 0);
    if (vkr_stat(9) > 0) expect_true("14 with the device taken as behind: the sources written again too early were found", vkr_stat(13) >= 25, vkr_stat(13), 0);
    if (!vkr_stat(14)) expect_true("14 every copy took its bytes at the call", vkr_stat(12) - k0 == vkr_stat(11) - n0, vkr_stat(12) - k0, vkr_stat(11) - n0);
    bvb(0, 1, &buf[0], offs, strides);
    u4(l_tint, 1, white);
  }
  { unsigned lv = 0, dv = 0; int t = vkr_device_type(&lv, &dv); printf("device type %d (1, 2: a graphics processor; 4: the main processor), Vulkan library %u.%u, device %u.%u; validation messages: %ld; validation control: %ld (1 reported, 0 not reported, -1 no layer)\n", t, lv >> 22, lv >> 12 & 0x3FF, dv >> 22, dv >> 12 & 0x3FF, vkr_stat(3), vkr_stat(6)); }

  if (argc > 5) { FILE *f = fopen(argv[5], "wb"); if (f) { fprintf(f, "P6\n%d %d\n255\n", W, H); for (int i = 0; i < W * H; i++) fwrite(&px[i * 4], 1, 3, f); fclose(f); } }
  vkr_report("end of the test");
  printf("RESULT vkr test: %d checks, %d wrong\n", checks, wrong);
  return wrong ? 1 : 0;
}
