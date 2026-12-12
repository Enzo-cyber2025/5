/* OpenGL 3.3 (what the program asks for) on top of OpenGL ES 3.x (what an Android device has as its own,
 * native graphics library). Included by gl_host.c; chosen with RECOMP_GFX=gles.
 *
 * Nothing here is Mesa and nothing goes through zink: the program's OpenGL calls reach the device's own
 * OpenGL ES driver. OpenGL ES 3.2 holds nearly all of OpenGL 3.3 core; this file covers the differences:
 *   - functions that exist under another name or shape (glClearDepth -> glClearDepthf, glMapBuffer ->
 *     glMapBufferRange, glDrawBuffer -> glDrawBuffers, ...);
 *   - texture data layouts ES does not take (BGRA byte order, unsized or legacy internal formats);
 *   - states ES does not have (they are always on there, or cannot be asked for);
 *   - the shader text: "#version 330" becomes "#version 320 es" plus the default precisions ES demands;
 *   - what glGetString / glGetIntegerv say about the version and the extensions.
 * A function of OpenGL 3.3 with no counterpart is answered by a function that does nothing, and its name is
 * written to the log the first time the program calls it. */
#ifndef GL_ES_H
#define GL_ES_H

static struct {
  int ready, ver;                       /* 30, 31, 32 */
  int s3tc, s3tc_srgb, rgtc, aniso, clip, bgra_read, depth_clamp, srgb_ctl, norm16, timer, border, polymode;
  char shader_ext[400];                 /* the "#extension" lines every shader gets on this device */
  const char *ext[48]; int next;
  char version[200], renderer[200];
  unsigned long shaders, shader_fail, ignored;
} G;

static void *es_real(const char *name) {
  void *p = E.lib_gl ? dlsym(E.lib_gl, name) : 0;
  if (!p && E.GetProcAddress) p = E.GetProcAddress(name);
  return p;
}
/* the same function under the name an OpenGL ES extension gives it */
static void *es_real_any(const char *name) {
  void *p = es_real(name);
  static const char *suf[] = {"OES", "EXT", "KHR", "ANGLE", "NV", 0};
  char b[128];
  for (int i = 0; !p && suf[i]; i++) { snprintf(b, sizeof b, "%s%s", name, suf[i]); p = es_real(b); }
  return p;
}
#define ES_REAL(ret, var, name, args) static ret (*var) args; if (!var) var = (ret (*) args)es_real_any(name)

/* has this text been seen before? Numbers are left out, so that one kind of message counts once. */
static int es_new_text(const char *msg, uint32_t *seen, int *nseen, int cap) {
  uint32_t hsh = 2166136261u;
  for (const char *p = msg; p && *p; p++) if (*p < '0' || *p > '9') hsh = (hsh ^ (unsigned char)*p) * 16777619u;
  for (int i = 0; i < *nseen; i++) if (seen[i] == hsh) return 0;
  if (*nseen >= cap) return 0;
  seen[(*nseen)++] = hsh;
  return 1;
}
/* say something once */
static int es_once(const char *key) {
  static char seen[160][48]; static int n;
  for (int i = 0; i < n; i++) if (!strncmp(seen[i], key, 47)) return 0;
  if (n < 160) snprintf(seen[n++], 48, "%s", key);
  return n < 160;
}
static uint64_t es_nop0(void) { return 0; }

/* ---- the shader text ---- */
static int es_line_has(const char *p, size_t n, const char *what) {
  size_t m = strlen(what);
  for (size_t i = 0; i + m <= n; i++) if (!memcmp(p + i, what, m)) return 1;
  return 0;
}
/* Is this line "out <type> <name>;" (a shader output declared without a location)? Gives the name.
 * Parameter lists ("out vec4 x," / "out vec4 x);") and lines that already have "layout(" are not. */
static int es_out_decl(const char *p, size_t n, char *name, size_t cap) {
  const char *e = p + n, *t = p;
  while (t < e && (*t == ' ' || *t == '\t')) t++;
  if (e - t < 5 || strncmp(t, "out", 3) || (t[3] != ' ' && t[3] != '\t')) return 0;
  const char *semi = memchr(t, ';', (size_t)(e - t));
  if (!semi || memchr(t, '(', (size_t)(semi - t)) || memchr(t, ')', (size_t)(semi - t)) || memchr(t, ',', (size_t)(semi - t))) return 0;
  const char *b = semi;
  while (b > t && (b[-1] == ' ' || b[-1] == '\t')) b--;
  if (b > t && b[-1] == ']') { while (b > t && b[-1] != '[') b--; if (b > t) b--; while (b > t && (b[-1] == ' ' || b[-1] == '\t')) b--; }
  const char *a = b;
  while (a > t && ((a[-1] >= 'a' && a[-1] <= 'z') || (a[-1] >= 'A' && a[-1] <= 'Z') || (a[-1] >= '0' && a[-1] <= '9') || a[-1] == '_')) a--;
  if (a == b || a <= t + 4 || (size_t)(b - a) >= cap) return 0;
  memcpy(name, a, (size_t)(b - a)); name[b - a] = 0;
  return 1;
}
/* The numbers for the outputs of a fragment shader. OpenGL numbers several outputs by itself; OpenGL ES wants
 * "layout(location = N)" on each as soon as there are two. The game's shaders come out of the Cg compiler, which names
 * them after what they were: cg_FragColor (output 0) and cg_FragData<N> (output N). Other names get the free numbers
 * in the order they are declared, which is what OpenGL drivers do. n < 2: nothing to add. */
#define ES_MAX_OUT 16
static int es_out_locations(const char *body, int loc[ES_MAX_OUT]) {
  char names[ES_MAX_OUT][64]; int n = 0; unsigned used = 0;
  for (const char *p = body; *p && n < ES_MAX_OUT;) {
    const char *nl = strchr(p, '\n'); size_t len = nl ? (size_t)(nl - p) : strlen(p);
    if (es_out_decl(p, len, names[n], sizeof names[n])) n++;
    p += len + (nl ? 1 : 0);
  }
  for (int i = 0; i < n; i++) {
    loc[i] = -1;
    if (!strcmp(names[i], "cg_FragColor")) loc[i] = 0;
    else if (!strncmp(names[i], "cg_FragData", 11) && names[i][11] >= '0' && names[i][11] <= '9' && !names[i][12]) loc[i] = names[i][11] - '0';
    if (loc[i] >= 0) { if (used & (1u << loc[i])) loc[i] = -1; else used |= 1u << loc[i]; }
  }
  for (int i = 0; i < n; i++) if (loc[i] < 0) { int k = 0; while (used & (1u << k)) k++; loc[i] = k; used |= 1u << k; }
  return n;
}

/* Returns a new text (free it). Pure text work: no OpenGL call.
 *   "#version 330 [core]"  ->  "#version 320 es" (310, 300 on older devices)
 *   + "#extension ... : enable" for each name in exts (blank separated)
 *   + the program's own "#extension" lines, moved up (OpenGL ES wants them before any code); GL_ARB_* ones are dropped
 *   + default precisions (OpenGL ES has none for float in fragment shaders, nor for most sampler types)
 *   + "#line 1" so that the compiler's messages keep the program's line numbers
 *   + in a fragment shader with two or more outputs: "layout(location = N)" before each (see es_out_locations)
 * frag: 1 fragment shader, 0 another kind, -1 not known (then: a text that never writes gl_Position) */
static char *es_shader_text_kind(int count, const char *const *strs, const int *lens, int ver, const char *exts, int frag) {
  size_t total = 0;
  for (int i = 0; i < count; i++) total += strs[i] ? (lens && lens[i] >= 0 ? (size_t)lens[i] : strlen(strs[i])) : 0;
  char *src = malloc(total + 1), *q = src;
  for (int i = 0; i < count; i++) {
    if (!strs[i]) continue;
    size_t n = lens && lens[i] >= 0 ? (size_t)lens[i] : strlen(strs[i]);
    memcpy(q, strs[i], n); q += n;
  }
  *q = 0;
  /* the "#version" line: everything before it stays (comments), the line itself is replaced */
  char *v = src;
  for (;;) {
    char *h = strstr(v, "#version");
    if (!h) { v = 0; break; }
    char *ls = h; while (ls > src && ls[-1] != '\n') ls--;
    int only_space = 1; for (char *t = ls; t < h; t++) if (*t != ' ' && *t != '\t') only_space = 0;
    if (only_space) { v = ls; break; }
    v = h + 8;
  }
  const char *rest = src;
  if (v) { rest = strchr(v, '\n'); rest = rest ? rest + 1 : v + strlen(v); }
  size_t cap = total + 2600 + ES_MAX_OUT * 32 + (exts ? strlen(exts) * 2 : 0);
  if (frag < 0) frag = !strstr(src, "gl_Position");
  int loc[ES_MAX_OUT], nout = frag ? es_out_locations(rest, loc) : 0, kout = 0;
  char *out = malloc(cap), *o = out;
  /* OpenGL ES wants the version on the very first line; what the program had before its version line (blank lines, comments) follows the header */
  o += sprintf(o, "#version %s es\n", ver >= 32 ? "320" : ver == 31 ? "310" : "300");
  for (const char *e = exts; e && *e;) {
    const char *sp = strchr(e, ' '); int len = sp ? (int)(sp - e) : (int)strlen(e);
    if (len) o += sprintf(o, "#extension %.*s : enable\n", len, e);
    e += len; while (*e == ' ') e++;
  }
  for (const char *p = rest; *p;) {                       /* the program's own "#extension" lines */
    const char *nl = strchr(p, '\n'); size_t n = nl ? (size_t)(nl - p) : strlen(p);
    const char *t = p; while (*t == ' ' || *t == '\t') t++;
    if (!strncmp(t, "#extension", 10) && !es_line_has(t, n - (size_t)(t - p), "GL_ARB_") && !es_line_has(t, n - (size_t)(t - p), "GL_EXT_gpu_shader4")) {
      size_t m = n - (size_t)(t - p); while (m && (t[m - 1] == '\r' || t[m - 1] == ' ')) m--;
      memcpy(o, t, m); o += m; *o++ = '\n';
    }
    p += n + (nl ? 1 : 0);
  }
  o += sprintf(o,
    "precision highp float; precision highp int; precision highp sampler2D; precision highp sampler3D; precision highp samplerCube; "
    "precision highp sampler2DShadow; precision highp samplerCubeShadow; precision highp sampler2DArray; precision highp sampler2DArrayShadow; "
    "precision highp isampler2D; precision highp isampler3D; precision highp isamplerCube; precision highp isampler2DArray; "
    "precision highp usampler2D; precision highp usampler3D; precision highp usamplerCube; precision highp usampler2DArray;");
  if (ver >= 31) o += sprintf(o, " precision highp sampler2DMS; precision highp isampler2DMS; precision highp usampler2DMS;");
  if (ver >= 32 || (exts && strstr(exts, "GL_EXT_texture_buffer"))) o += sprintf(o, " precision highp samplerBuffer; precision highp isamplerBuffer; precision highp usamplerBuffer;");
  if (ver >= 32 || (exts && strstr(exts, "GL_EXT_texture_cube_map_array"))) o += sprintf(o, " precision highp samplerCubeArray; precision highp samplerCubeArrayShadow;");
  if (ver >= 32 || (exts && strstr(exts, "GL_OES_texture_storage_multisample_2d_array"))) o += sprintf(o, " precision highp sampler2DMSArray;");
  o += sprintf(o, "\n#line 1\n");
  if (v) { memcpy(o, src, (size_t)(v - src)); o += v - src; *o++ = '\n'; }      /* an empty line where the version line was */
  for (const char *p = rest; *p;) {                       /* the body; "#extension" lines blanked, the line count stays */
    const char *nl = strchr(p, '\n'); size_t n = nl ? (size_t)(nl - p) + 1 : strlen(p);
    const char *t = p; while (*t == ' ' || *t == '\t') t++;
    char nm[64];
    if (!strncmp(t, "#extension", 10)) { if (nl) *o++ = '\n'; }
    else if (nout >= 2 && kout < nout && es_out_decl(p, nl ? n - 1 : n, nm, sizeof nm)) {
      memcpy(o, p, (size_t)(t - p)); o += t - p;
      o += sprintf(o, "layout(location = %d) ", loc[kout++]);
      memcpy(o, t, n - (size_t)(t - p)); o += n - (size_t)(t - p);
    }
    else { memcpy(o, p, n); o += n; }
    p += n;
  }
  *o = 0;
  free(src);
  return out;
}

/* ---- pixel data layouts ---- */
/* S3TC / RGTC blocks (4x4 pixels) decoded by the processor: used only when the device's OpenGL ES cannot take them. */
static void es_bc_alpha(const unsigned char *b, unsigned char out[16]) {
  unsigned a[8]; a[0] = b[0]; a[1] = b[1];
  if (a[0] > a[1]) for (unsigned i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
  else { for (unsigned i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5; a[6] = 0; a[7] = 255; }
  uint64_t bits = 0;
  for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
  for (int i = 0; i < 16; i++) out[i] = (unsigned char)a[(bits >> (3 * i)) & 7];
}
static void es_bc_color(const unsigned char *b, unsigned char out[16][4], int dxt1, int dxt1_alpha) {
  unsigned c0 = b[0] | (unsigned)b[1] << 8, c1 = b[2] | (unsigned)b[3] << 8;
  uint32_t bits = b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
  unsigned c[4][4];
  for (int i = 0; i < 2; i++) {
    unsigned v = i ? c1 : c0, r = v >> 11, g = (v >> 5) & 63, bl = v & 31;
    c[i][0] = r << 3 | r >> 2; c[i][1] = g << 2 | g >> 4; c[i][2] = bl << 3 | bl >> 2; c[i][3] = 255;
  }
  if (!dxt1 || c0 > c1) for (int k = 0; k < 3; k++) { c[2][k] = (2 * c[0][k] + c[1][k] + 1) / 3; c[3][k] = (c[0][k] + 2 * c[1][k] + 1) / 3; }
  else for (int k = 0; k < 3; k++) { c[2][k] = (c[0][k] + c[1][k]) / 2; c[3][k] = 0; }
  c[2][3] = 255; c[3][3] = dxt1 && c0 <= c1 && dxt1_alpha ? 0 : 255;
  for (int i = 0; i < 16; i++) for (int k = 0; k < 4; k++) out[i][k] = (unsigned char)c[(bits >> (2 * i)) & 3][k];
}
/* 1..4: DXT1 without alpha, DXT1 with alpha, DXT3, DXT5; +4 for the sRGB ones; 9: RGTC1 (one channel), 10: RGTC2 (two); 0: something else */
static int es_bc_kind(unsigned f) {
  if (f >= 0x83F0 && f <= 0x83F3) return (int)(f - 0x83F0) + 1;
  if (f >= 0x8C4C && f <= 0x8C4F) return (int)(f - 0x8C4C) + 5;
  if (f == 0x8DBB) return 9;
  if (f == 0x8DBD) return 10;
  return 0;
}
static int es_bc_soft(unsigned f) { int k = es_bc_kind(f); return k == 0 ? 0 : k <= 4 ? !G.s3tc : k <= 8 ? !G.s3tc_srgb : !G.rgtc; }
static int es_bc_comps(int k) { return k == 9 ? 1 : k == 10 ? 2 : 4; }
static unsigned es_bc_ifmt(int k) { return k == 9 ? 0x8229 : k == 10 ? 0x822B : k > 4 ? 0x8C43 : 0x8058; }       /* R8, RG8, SRGB8_ALPHA8, RGBA8 */
static unsigned es_bc_fmt(int k) { return k == 9 ? 0x1903 : k == 10 ? 0x8227 : 0x1908; }
static size_t es_bc_size(int k, int w, int h) { return (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4) * (size_t)(k == 1 || k == 2 || k == 5 || k == 6 || k == 9 ? 8 : 16); }
static void es_bc_decode(int k, const unsigned char *src, int w, int h, unsigned char *dst) {
  int comps = es_bc_comps(k), base = k > 4 && k <= 8 ? k - 4 : k;
  for (int by = 0; by < h; by += 4)
    for (int bx = 0; bx < w; bx += 4) {
      unsigned char px[16][4], al[16], al2[16];
      if (base == 9) { es_bc_alpha(src, al); src += 8; }
      else if (base == 10) { es_bc_alpha(src, al); es_bc_alpha(src + 8, al2); src += 16; }
      else if (base <= 2) { es_bc_color(src, px, 1, base == 2); src += 8; }
      else if (base == 3) { for (int i = 0; i < 16; i++) al[i] = (unsigned char)(((src[i / 2] >> (i & 1 ? 4 : 0)) & 15) * 17); es_bc_color(src + 8, px, 0, 0); src += 16; }
      else { es_bc_alpha(src, al); es_bc_color(src + 8, px, 0, 0); src += 16; }
      for (int y = 0; y < 4 && by + y < h; y++)
        for (int x = 0; x < 4 && bx + x < w; x++) {
          unsigned char *d = dst + ((size_t)(by + y) * (size_t)w + (size_t)(bx + x)) * (size_t)comps; int i = y * 4 + x;
          if (base == 9) d[0] = al[i];
          else if (base == 10) { d[0] = al[i]; d[1] = al2[i]; }
          else { d[0] = px[i][0]; d[1] = px[i][1]; d[2] = px[i][2]; d[3] = base >= 3 ? al[i] : px[i][3]; }
        }
    }
}

/* the internal format ES takes in place of one it does not; type: what the caller's data is (0 when unknown) */
static unsigned es_ifmt(unsigned f, unsigned type) {
  if (es_bc_soft(f)) return es_bc_ifmt(es_bc_kind(f));
  switch (f) {
    case 3: case 0x1907: case 0x84ED: return type == 0x1406 ? 0x8815 : type == 0x140B ? 0x881B : 0x8051;          /* RGB */
    case 4: case 0x1908: case 0x84EE: return type == 0x1406 ? 0x8814 : type == 0x140B ? 0x881A : 0x8058;          /* RGBA */
    case 1: case 0x1903: return type == 0x1406 ? 0x822E : type == 0x140B ? 0x822D : 0x8229;                       /* RED */
    case 2: case 0x8227: return type == 0x1406 ? 0x8230 : type == 0x140B ? 0x822F : 0x822B;                       /* RG */
    case 0x1902: return type == 0x1406 ? 0x8CAC : type == 0x1403 ? 0x81A5 : 0x81A6;                               /* DEPTH_COMPONENT */
    case 0x81A7: return 0x8CAC;                           /* DEPTH_COMPONENT32 -> 32F */
    case 0x84F9: return 0x88F0;                           /* DEPTH_STENCIL -> DEPTH24_STENCIL8 */
    case 0x8C40: case 0x8C41: case 0x8C48: return 0x8C43; /* SRGB, SRGB8 -> SRGB8_ALPHA8: OpenGL ES cannot draw into SRGB8, and the game draws into such textures.
                                                           * Data given in three channels gets alpha 255 on the way in (es_upload_fix); reading the texture gives the same values. */
    case 0x8C42: case 0x8C49: return 0x8C43;              /* SRGB_ALPHA -> SRGB8_ALPHA8 */
    case 0x8054: return G.norm16 ? f : 0x881B;            /* RGB16 */
    case 0x805B: return G.norm16 ? f : 0x881A;            /* RGBA16 */
    case 0x822A: return G.norm16 ? f : 0x822D;            /* R16 */
    case 0x822C: return G.norm16 ? f : 0x822F;            /* RG16 */
    case 0x8052: case 0x8050: case 0x804F: return 0x8051; /* RGB10, RGB5, RGB4 -> RGB8 */
    case 0x8055: return 0x8058;                           /* RGBA2 -> RGBA8 */
  }
  return f;
}
/* the data layout that goes with a sized internal format when the program gives no data */
static void es_layout(unsigned ifmt, unsigned *fmt, unsigned *type) {
  static const unsigned t[][3] = {
    {0x8229, 0x1903, 0x1401}, {0x822B, 0x8227, 0x1401}, {0x8051, 0x1907, 0x1401}, {0x8058, 0x1908, 0x1401}, {0x8C41, 0x1907, 0x1401}, {0x8C43, 0x1908, 0x1401},
    {0x822D, 0x1903, 0x140B}, {0x822F, 0x8227, 0x140B}, {0x881B, 0x1907, 0x140B}, {0x881A, 0x1908, 0x140B},
    {0x822E, 0x1903, 0x1406}, {0x8230, 0x8227, 0x1406}, {0x8815, 0x1907, 0x1406}, {0x8814, 0x1908, 0x1406},
    {0x8C3A, 0x1907, 0x8C3B}, {0x8059, 0x1908, 0x8368}, {0x8D62, 0x1907, 0x8363}, {0x8056, 0x1908, 0x8033}, {0x8057, 0x1908, 0x8034},
    {0x81A5, 0x1902, 0x1403}, {0x81A6, 0x1902, 0x1405}, {0x8CAC, 0x1902, 0x1406}, {0x88F0, 0x84F9, 0x84FA}, {0x8CAD, 0x84F9, 0x8DAD},
    {0x8232, 0x8D94, 0x1401}, {0x8234, 0x8D94, 0x1403}, {0x8236, 0x8D94, 0x1405}, {0x8231, 0x8D94, 0x1400}, {0x8233, 0x8D94, 0x1402}, {0x8235, 0x8D94, 0x1404},
    {0x8238, 0x8228, 0x1401}, {0x823A, 0x8228, 0x1403}, {0x823C, 0x8228, 0x1405},
    {0x8D7C, 0x8D99, 0x1401}, {0x8D76, 0x8D99, 0x1403}, {0x8D70, 0x8D99, 0x1405}, {0x8D8E, 0x8D99, 0x1400}, {0x8D88, 0x8D99, 0x1402}, {0x8D82, 0x8D99, 0x1404},
    {0x822A, 0x1903, 0x1403}, {0x822C, 0x8227, 0x1403}, {0x805B, 0x1908, 0x1403}, {0x8054, 0x1907, 0x1403},
    {0x8F94, 0x1903, 0x1400}, {0x8F95, 0x8227, 0x1400}, {0x8F97, 0x1908, 0x1400}, {0x8C3D, 0x1907, 0x8C3E},
  };
  for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i][0] == ifmt) { *fmt = t[i][1]; *type = t[i][2]; return; }
}
/* colour channels a texture of this internal format must be given in ES: 3, 4, or 0 for "as the data comes" */
static int es_ifmt_comps(unsigned f) {
  switch (f) { case 0x8051: case 0x8C41: case 0x8D62: return 3; case 0x8058: case 0x8C43: case 0x8056: case 0x8057: return 4; }
  return 0;
}
/* how the program's pixels are laid out, for the layouts this file reorders */
typedef struct { unsigned kind; int comps, bgr, bpp; } EsSrc;        /* kind: 0 one byte per channel, else the packed 16-bit type */
static int es_src(unsigned fmt, unsigned type, EsSrc *s) {
  int c = fmt == 0x1908 || fmt == 0x80E1 ? 4 : fmt == 0x1907 || fmt == 0x80E0 ? 3 : 0;
  if (!c) return 0;
  s->bgr = fmt == 0x80E1 || fmt == 0x80E0; s->comps = c; s->kind = 0; s->bpp = c;
  switch (type) {
    case 0x1401: return 1;
    case 0x8033: case 0x8365: case 0x8034: case 0x8366: if (c != 4) return 0; s->kind = type; s->bpp = 2; return 1;
    case 0x8363: case 0x8364: if (c != 3) return 0; s->kind = type; s->bpp = 2; return 1;
  }
  return 0;
}
static void es_px(const EsSrc *s, const unsigned char *p, unsigned char o[4]) {
  unsigned c0, c1, c2, c3 = 255;
  if (!s->kind) { c0 = p[0]; c1 = p[1]; c2 = p[2]; if (s->comps == 4) c3 = p[3]; }
  else {
    unsigned v = p[0] | (unsigned)p[1] << 8;
    switch (s->kind) {
      case 0x8033: c0 = (v >> 12) * 17; c1 = ((v >> 8) & 15) * 17; c2 = ((v >> 4) & 15) * 17; c3 = (v & 15) * 17; break;
      case 0x8365: c0 = (v & 15) * 17; c1 = ((v >> 4) & 15) * 17; c2 = ((v >> 8) & 15) * 17; c3 = (v >> 12) * 17; break;
      case 0x8034: c0 = v >> 11; c1 = (v >> 6) & 31; c2 = (v >> 1) & 31; c3 = (v & 1) * 255; c0 = c0 << 3 | c0 >> 2; c1 = c1 << 3 | c1 >> 2; c2 = c2 << 3 | c2 >> 2; break;
      case 0x8366: c0 = v & 31; c1 = (v >> 5) & 31; c2 = (v >> 10) & 31; c3 = (v >> 15) * 255; c0 = c0 << 3 | c0 >> 2; c1 = c1 << 3 | c1 >> 2; c2 = c2 << 3 | c2 >> 2; break;
      case 0x8363: c0 = v >> 11; c1 = (v >> 5) & 63; c2 = v & 31; c0 = c0 << 3 | c0 >> 2; c1 = c1 << 2 | c1 >> 4; c2 = c2 << 3 | c2 >> 2; break;
      default:     c0 = v & 31; c1 = (v >> 5) & 63; c2 = v >> 11; c0 = c0 << 3 | c0 >> 2; c1 = c1 << 2 | c1 >> 4; c2 = c2 << 3 | c2 >> 2; break;
    }
  }
  if (s->bgr) { unsigned t = c0; c0 = c2; c2 = t; }
  o[0] = (unsigned char)c0; o[1] = (unsigned char)c1; o[2] = (unsigned char)c2; o[3] = (unsigned char)c3;
}
/* rows as the program's unpack settings describe them -> rows without gaps, dc channels of one byte each */
static void es_convert(const EsSrc *s, const unsigned char *src, unsigned char *dst, int w, int h, int d, int dc, int rowlen, int align, int skipr, int skipp, int imgh) {
  size_t stride = ((size_t)(rowlen ? rowlen : w) * (size_t)s->bpp + (size_t)align - 1) / (size_t)align * (size_t)align;
  size_t layer = stride * (size_t)(imgh ? imgh : h);
  for (int z = 0; z < d; z++)
    for (int y = 0; y < h; y++) {
      const unsigned char *p = src + (size_t)z * layer + (size_t)(y + skipr) * stride + (size_t)skipp * (size_t)s->bpp;
      unsigned char *q = dst + ((size_t)z * (size_t)h + (size_t)y) * (size_t)w * (size_t)dc;
      for (int x = 0; x < w; x++, p += s->bpp, q += dc) { unsigned char o[4]; es_px(s, p, o); q[0] = o[0]; q[1] = o[1]; q[2] = o[2]; if (dc == 4) q[3] = o[3]; }
    }
}

/* every distinct layout the program asks textures and render buffers in, once: what it asked, what OpenGL ES was given */
static void es_census(const char *what, unsigned a_ifmt, unsigned a_fmt, unsigned a_type, int has, unsigned g_ifmt, unsigned g_fmt, unsigned g_type) {
  static uint32_t seen[160]; static int n;
  uint32_t k = ((a_ifmt * 2654435761u) ^ (a_fmt * 40503u) ^ (a_type * 9176u) ^ (unsigned)has) + (unsigned char)what[0] * 131u + (unsigned char)what[1];
  for (int i = 0; i < n; i++) if (seen[i] == k) return;
  if (n >= 160) return;
  seen[n++] = k;
  if (a_ifmt == g_ifmt && a_fmt == g_fmt && a_type == g_type) glog("OpenGL ES: format census: %s internal %#x format %#x type %#x %s: passed as it is", what, a_ifmt, a_fmt, a_type, has ? "with data" : "empty");
  else glog("OpenGL ES: format census: %s internal %#x format %#x type %#x %s -> given internal %#x format %#x type %#x", what, a_ifmt, a_fmt, a_type, has ? "with data" : "empty", g_ifmt, g_fmt, g_type);
}
static void es_swizzle(unsigned target, unsigned pname, int v) {
  ES_REAL(void, f, "glTexParameteri", (unsigned, unsigned, int));
  if (target >= 0x8515 && target <= 0x851A) target = 0x8513;          /* a cube face -> the cube */
  if (f) f(target, pname, v);
}
/* the program's unpack settings, set aside while a reordered copy (rows without gaps, in memory) is handed over */
typedef struct { int on, v[6], pbo; } EsTight;
static void es_tight(EsTight *t, int begin) {
  ES_REAL(void, GetIntegerv, "glGetIntegerv", (unsigned, int *));
  ES_REAL(void, PixelStorei, "glPixelStorei", (unsigned, int));
  ES_REAL(void, BindBuffer, "glBindBuffer", (unsigned, unsigned));
  static const unsigned pn[6] = {0x0CF2, 0x0CF3, 0x0CF4, 0x0CF5, 0x806E, 0x806D};
  static const int tightv[6] = {0, 0, 0, 1, 0, 0};
  if (!t->on) return;
  if (begin) { for (int i = 0; i < 6; i++) { GetIntegerv(pn[i], &t->v[i]); PixelStorei(pn[i], tightv[i]); } if (t->pbo) BindBuffer(0x88EC, 0); }
  else { for (int i = 0; i < 6; i++) PixelStorei(pn[i], t->v[i]); if (t->pbo) BindBuffer(0x88EC, (unsigned)t->pbo); }
}
/* the program's data: in memory, or inside the buffer object bound for unpacking (then: mapped for reading) */
static const unsigned char *es_data_in(const void *data, size_t size, int pbo) {
  ES_REAL(void *, Map, "glMapBufferRange", (unsigned, intptr_t, intptr_t, unsigned));
  return pbo ? (const unsigned char *)Map(0x88EC, (intptr_t)data, (intptr_t)size, 1) : (const unsigned char *)data;
}
static void es_data_out(int pbo) { ES_REAL(unsigned char, Unmap, "glUnmapBuffer", (unsigned)); if (pbo) Unmap(0x88EC); }

/* One upload. ifmt: in/out internal format (0 for glTexSubImage). Gives back the data to pass on (a reordered copy
 * when ES does not take the program's layout; *tofree) and fixes fmt/type. */
static const void *es_upload_fix(unsigned target, int level, unsigned *ifmt, int w, int h, int d, unsigned *fmt, unsigned *type, const void *data, void **tofree, EsTight *tight) {
  ES_REAL(void, GetIntegerv, "glGetIntegerv", (unsigned, int *));
  ES_REAL(void, LevelParam, "glGetTexLevelParameteriv", (unsigned, int, unsigned, int *));
  *tofree = 0; tight->on = 0; tight->pbo = 0;
  int pbo = 0; GetIntegerv(0x88EF, &pbo);
  int has = data != 0 || pbo;
  if (d < 1) d = 1;
  if (*type == 0x8367 && (*fmt == 0x1908 || *fmt == 0x80E1)) *type = 0x1401;      /* UNSIGNED_INT_8_8_8_8_REV: the same bytes on this machine */
  unsigned want = 0;
  if (ifmt) {
    want = es_ifmt(*ifmt, has ? *type : 0);
    if (!has) es_layout(want, fmt, type);
    *ifmt = want;
  } else if (G.ver >= 31 && LevelParam) { int q = 0; LevelParam(target, level, 0x1003, &q); want = (unsigned)q; }
  int bgr = *fmt == 0x80E1 || *fmt == 0x80E0;
  EsSrc s;
  if (!has || w <= 0 || h <= 0 || !es_src(*fmt, *type, &s)) {
    if (bgr) {
      *fmt = *fmt == 0x80E1 ? 0x1908 : 0x1907;
      if (has) {                                           /* BGR order in a layout this file does not reorder (floats, ...): swap when the texture is read */
        es_swizzle(target, 0x8E42, 0x1905); es_swizzle(target, 0x8E44, 0x1903);
        if (es_once("bgr-swizzle")) glog("OpenGL ES: a texture given in BGR order with data type %#x: red and blue are swapped when it is read", *type);
      }
    }
    return data;
  }
  int dc = es_ifmt_comps(want);
  if (!dc) dc = s.comps;
  if (!s.kind && !s.bgr && dc == s.comps) return data;                 /* ES takes it as it is */
  int rowlen = 0, skipr = 0, skipp = 0, align = 4, imgh = 0;
  GetIntegerv(0x0CF2, &rowlen); GetIntegerv(0x0CF3, &skipr); GetIntegerv(0x0CF4, &skipp); GetIntegerv(0x0CF5, &align); GetIntegerv(0x806E, &imgh);
  size_t stride = ((size_t)(rowlen ? rowlen : w) * (size_t)s.bpp + (size_t)align - 1) / (size_t)align * (size_t)align;
  size_t total = stride * (size_t)(imgh ? imgh : h) * (size_t)(d - 1) + stride * (size_t)(skipr + h - 1) + (size_t)(skipp + w) * (size_t)s.bpp;
  const unsigned char *src = es_data_in(data, total, pbo);
  if (!src) { if (bgr) *fmt = *fmt == 0x80E1 ? 0x1908 : 0x1907; return data; }
  unsigned char *b = malloc((size_t)w * (size_t)h * (size_t)d * (size_t)dc);
  es_convert(&s, src, b, w, h, d, dc, rowlen, align, skipr, skipp, imgh);
  es_data_out(pbo);
  *fmt = dc == 4 ? 0x1908 : 0x1907; *type = 0x1401;
  *tofree = b; tight->on = 1; tight->pbo = pbo;
  return b;
}
static void es_TexImage2D(unsigned target, int level, int ifmt, int w, int h, int border, unsigned fmt, unsigned type, const void *data) {
  ES_REAL(void, f, "glTexImage2D", (unsigned, int, int, int, int, int, unsigned, unsigned, const void *));
  void *fr; EsTight t; unsigned i = (unsigned)ifmt, a_fmt = fmt, a_type = type; int has = data != 0;
  data = es_upload_fix(target, level, &i, w, h, 1, &fmt, &type, data, &fr, &t);
  es_census("texture", (unsigned)ifmt, a_fmt, a_type, has, i, fmt, type);
  es_tight(&t, 1);
  f(target, level, (int)i, w, h, border, fmt, type, data);
  es_tight(&t, 0);
  free(fr);
}
static void es_TexSubImage2D(unsigned target, int level, int x, int y, int w, int h, unsigned fmt, unsigned type, const void *data) {
  ES_REAL(void, f, "glTexSubImage2D", (unsigned, int, int, int, int, int, unsigned, unsigned, const void *));
  void *fr; EsTight t; unsigned a_fmt = fmt, a_type = type;
  data = es_upload_fix(target, level, 0, w, h, 1, &fmt, &type, data, &fr, &t);
  es_census("texture part", 0, a_fmt, a_type, 1, 0, fmt, type);
  es_tight(&t, 1);
  f(target, level, x, y, w, h, fmt, type, data);
  es_tight(&t, 0);
  free(fr);
}
static void es_TexImage3D(unsigned target, int level, int ifmt, int w, int h, int d, int border, unsigned fmt, unsigned type, const void *data) {
  ES_REAL(void, f, "glTexImage3D", (unsigned, int, int, int, int, int, int, unsigned, unsigned, const void *));
  void *fr; EsTight t; unsigned i = (unsigned)ifmt, a_fmt = fmt, a_type = type; int has = data != 0;
  data = es_upload_fix(target, level, &i, w, h, d, &fmt, &type, data, &fr, &t);
  es_census("3D/array texture", (unsigned)ifmt, a_fmt, a_type, has, i, fmt, type);
  es_tight(&t, 1);
  f(target, level, (int)i, w, h, d, border, fmt, type, data);
  es_tight(&t, 0);
  free(fr);
}
static void es_TexSubImage3D(unsigned target, int level, int x, int y, int z, int w, int h, int d, unsigned fmt, unsigned type, const void *data) {
  ES_REAL(void, f, "glTexSubImage3D", (unsigned, int, int, int, int, int, int, int, unsigned, unsigned, const void *));
  void *fr; EsTight t;
  data = es_upload_fix(target, level, 0, w, h, d, &fmt, &type, data, &fr, &t);
  es_tight(&t, 1);
  f(target, level, x, y, z, w, h, d, fmt, type, data);
  es_tight(&t, 0);
  free(fr);
}
/* compressed textures: handed over as they are when the device takes the format; decoded here when it does not */
static unsigned char *es_bc_pixels(int k, int w, int h, int d, int size, const void *data, EsTight *t) {
  ES_REAL(void, GetIntegerv, "glGetIntegerv", (unsigned, int *));
  int pbo = 0; GetIntegerv(0x88EF, &pbo);
  t->on = 0; t->pbo = 0;
  size_t layer = es_bc_size(k, w, h);
  if (d < 1) d = 1;
  if ((!data && !pbo) || w <= 0 || h <= 0 || (size_t)size < layer * (size_t)d) return 0;
  const unsigned char *src = es_data_in(data, (size_t)size, pbo);
  if (!src) return 0;
  int comps = es_bc_comps(k);
  unsigned char *b = malloc((size_t)w * (size_t)h * (size_t)d * (size_t)comps);
  for (int z = 0; z < d; z++) es_bc_decode(k, src + (size_t)z * layer, w, h, b + (size_t)z * (size_t)w * (size_t)h * (size_t)comps);
  es_data_out(pbo);
  t->on = 1; t->pbo = pbo;
  if (es_once("bc-soft")) glog("OpenGL ES: this device does not take compressed format %d (1-4 S3TC, 5-8 S3TC sRGB, 9-10 RGTC): such textures are decoded by the processor", k);
  return b;
}
static void es_CompressedTexImage2D(unsigned target, int level, unsigned ifmt, int w, int h, int border, int size, const void *data) {
  ES_REAL(void, f, "glCompressedTexImage2D", (unsigned, int, unsigned, int, int, int, int, const void *));
  ES_REAL(void, ti, "glTexImage2D", (unsigned, int, int, int, int, int, unsigned, unsigned, const void *));
  es_census("compressed texture", ifmt, 0, 0, 1, es_bc_soft(ifmt) ? es_bc_ifmt(es_bc_kind(ifmt)) : ifmt, 0, 0);
  if (!es_bc_soft(ifmt)) { f(target, level, ifmt, w, h, border, size, data); return; }
  int k = es_bc_kind(ifmt); EsTight t;
  unsigned char *b = es_bc_pixels(k, w, h, 1, size, data, &t);
  es_tight(&t, 1);
  ti(target, level, (int)es_bc_ifmt(k), w, h, border, es_bc_fmt(k), 0x1401, b);
  es_tight(&t, 0);
  free(b);
}
static void es_CompressedTexSubImage2D(unsigned target, int level, int x, int y, int w, int h, unsigned fmt, int size, const void *data) {
  ES_REAL(void, f, "glCompressedTexSubImage2D", (unsigned, int, int, int, int, int, unsigned, int, const void *));
  ES_REAL(void, ti, "glTexSubImage2D", (unsigned, int, int, int, int, int, unsigned, unsigned, const void *));
  if (!es_bc_soft(fmt)) { f(target, level, x, y, w, h, fmt, size, data); return; }
  int k = es_bc_kind(fmt); EsTight t;
  unsigned char *b = es_bc_pixels(k, w, h, 1, size, data, &t);
  if (!b) return;
  es_tight(&t, 1);
  ti(target, level, x, y, w, h, es_bc_fmt(k), 0x1401, b);
  es_tight(&t, 0);
  free(b);
}
static void es_CompressedTexImage3D(unsigned target, int level, unsigned ifmt, int w, int h, int d, int border, int size, const void *data) {
  ES_REAL(void, f, "glCompressedTexImage3D", (unsigned, int, unsigned, int, int, int, int, int, const void *));
  ES_REAL(void, ti, "glTexImage3D", (unsigned, int, int, int, int, int, int, unsigned, unsigned, const void *));
  if (!es_bc_soft(ifmt)) { f(target, level, ifmt, w, h, d, border, size, data); return; }
  int k = es_bc_kind(ifmt); EsTight t;
  unsigned char *b = es_bc_pixels(k, w, h, d, size, data, &t);
  es_tight(&t, 1);
  ti(target, level, (int)es_bc_ifmt(k), w, h, d, border, es_bc_fmt(k), 0x1401, b);
  es_tight(&t, 0);
  free(b);
}
static void es_CompressedTexSubImage3D(unsigned target, int level, int x, int y, int z, int w, int h, int d, unsigned fmt, int size, const void *data) {
  ES_REAL(void, f, "glCompressedTexSubImage3D", (unsigned, int, int, int, int, int, int, int, unsigned, int, const void *));
  ES_REAL(void, ti, "glTexSubImage3D", (unsigned, int, int, int, int, int, int, int, unsigned, unsigned, const void *));
  if (!es_bc_soft(fmt)) { f(target, level, x, y, z, w, h, d, fmt, size, data); return; }
  int k = es_bc_kind(fmt); EsTight t;
  unsigned char *b = es_bc_pixels(k, w, h, d, size, data, &t);
  if (!b) return;
  es_tight(&t, 1);
  ti(target, level, x, y, z, w, h, d, es_bc_fmt(k), 0x1401, b);
  es_tight(&t, 0);
  free(b);
}
static void es_TexStorage2D(unsigned target, int levels, unsigned ifmt, int w, int h) {
  ES_REAL(void, f, "glTexStorage2D", (unsigned, int, unsigned, int, int));
  es_census("texture storage", ifmt, 0, 0, 0, es_ifmt(ifmt, 0), 0, 0);
  if (f) f(target, levels, es_ifmt(ifmt, 0), w, h);
}
static void es_TexStorage3D(unsigned target, int levels, unsigned ifmt, int w, int h, int d) {
  ES_REAL(void, f, "glTexStorage3D", (unsigned, int, unsigned, int, int, int));
  if (f) f(target, levels, es_ifmt(ifmt, 0), w, h, d);
}
static void es_TexImage2DMultisample(unsigned target, int samples, unsigned ifmt, int w, int h, unsigned char fixed) {
  ES_REAL(void, f, "glTexStorage2DMultisample", (unsigned, int, unsigned, int, int, unsigned char));
  es_census("multisample texture", ifmt, 0, 0, 0, es_ifmt(ifmt, 0), 0, 0);
  if (f) f(target, samples, es_ifmt(ifmt, 0), w, h, fixed);
}
static unsigned es_CheckFramebufferStatus(unsigned target) {
  ES_REAL(unsigned, f, "glCheckFramebufferStatus", (unsigned));
  ES_REAL(void, ga, "glGetFramebufferAttachmentParameteriv", (unsigned, unsigned, unsigned, int *));
  ES_REAL(unsigned, ge, "glGetError", (void));
  unsigned st = f(target);
  static uint32_t seen[24]; static int nseen;
  if (st != 0x8CD5 && st) {
    /* what is attached: kind of object, bits of each channel, kind of numbers; the same description is logged once */
    char d[600]; int dn = 0;
    static const unsigned att[] = {0x8CE0, 0x8CE1, 0x8CE2, 0x8CE3, 0x8D00, 0x8D20};
    static const char *const an[] = {"colour 0", "colour 1", "colour 2", "colour 3", "depth", "stencil"};
    for (int i = 0; i < 6; i++) {
      int ty = 0, r = 0, g = 0, b = 0, a = 0, dp = 0, sn = 0, ct = 0, enc = 0;
      ga(target, att[i], 0x8CD0, &ty);
      if (!ty) continue;
      ga(target, att[i], 0x8212, &r); ga(target, att[i], 0x8213, &g); ga(target, att[i], 0x8214, &b); ga(target, att[i], 0x8215, &a);
      ga(target, att[i], 0x8216, &dp); ga(target, att[i], 0x8217, &sn); ga(target, att[i], 0x8211, &ct); ga(target, att[i], 0x8210, &enc);
      dn += snprintf(d + dn, sizeof d - (size_t)dn, "%s: %s, bits r%d g%d b%d a%d depth%d stencil%d, %s%s; ", an[i], ty == 0x1702 ? "texture" : ty == 0x8D41 ? "render buffer" : "window",
                     r, g, b, a, dp, sn, ct == 0x1406 ? "float" : ct == 0x8C17 ? "0..1" : ct == 0x8F9C ? "-1..1" : ct == 0x1404 ? "int" : ct == 0x1405 ? "unsigned int" : "no numbers", enc == 0x8C40 ? " sRGB" : "");
    }
    while (ge()) {}
    if (!dn) snprintf(d, sizeof d, "nothing attached");
    if (es_new_text(d, seen, &nseen, 24)) glog("OpenGL ES: a framebuffer of the program is not usable here (status %#x): %s", st, d);
  }
  return st;
}
static unsigned es_rb_fmt(unsigned f) {
  switch (f) {
    case 0x1901: return 0x8D48;                           /* STENCIL_INDEX -> STENCIL_INDEX8 */
    case 0x8C41: return 0x8C43;                           /* SRGB8 cannot be drawn into: with alpha */
    case 0x881B: return 0x881A; case 0x8815: return 0x8814;
  }
  return es_ifmt(f, 0);
}
static void es_RenderbufferStorage(unsigned target, unsigned ifmt, int w, int h) {
  ES_REAL(void, f, "glRenderbufferStorage", (unsigned, unsigned, int, int));
  es_census("render buffer", ifmt, 0, 0, 0, es_rb_fmt(ifmt), 0, 0);
  f(target, es_rb_fmt(ifmt), w, h);
}
static void es_RenderbufferStorageMultisample(unsigned target, int samples, unsigned ifmt, int w, int h) {
  ES_REAL(void, f, "glRenderbufferStorageMultisample", (unsigned, int, unsigned, int, int));
  es_census("render buffer, multisample", ifmt, 0, 0, 0, es_rb_fmt(ifmt), 0, 0);
  f(target, samples, es_rb_fmt(ifmt), w, h);
}

/* ---- texture and sampler settings ---- */
static int es_texparam(unsigned pname, int *v) {
  if (pname == 0x8501) return 0;                                       /* TEXTURE_LOD_BIAS: not in ES */
  if ((pname == 0x2802 || pname == 0x2803 || pname == 0x8072) && *v == 0x2900) *v = 0x812F;           /* CLAMP -> CLAMP_TO_EDGE */
  if ((pname == 0x2802 || pname == 0x2803 || pname == 0x8072) && *v == 0x812D && !G.border) *v = 0x812F;    /* CLAMP_TO_BORDER: OpenGL ES 3.2 or an extension */
  return 1;
}
static void es_TexParameteri(unsigned target, unsigned pname, int v) {
  ES_REAL(void, f, "glTexParameteri", (unsigned, unsigned, int));
  if (es_texparam(pname, &v)) f(target, pname, v);
}
static void es_TexParameterf(unsigned target, unsigned pname, float v) {
  ES_REAL(void, f, "glTexParameterf", (unsigned, unsigned, float));
  ES_REAL(void, fi, "glTexParameteri", (unsigned, unsigned, int));
  int iv = (int)v;
  if (pname == 0x8501) return;
  if (pname == 0x2802 || pname == 0x2803 || pname == 0x8072) { if (es_texparam(pname, &iv)) fi(target, pname, iv); return; }
  f(target, pname, v);
}
static void es_TexParameteriv(unsigned target, unsigned pname, const int *v) {
  ES_REAL(void, f, "glTexParameteriv", (unsigned, unsigned, const int *));
  ES_REAL(void, fi, "glTexParameteri", (unsigned, unsigned, int));
  if (pname == 0x8E46) { for (int i = 0; i < 4; i++) fi(target, 0x8E42 + (unsigned)i, v[i]); return; }   /* TEXTURE_SWIZZLE_RGBA: one by one */
  if (pname == 0x8501) return;
  if (pname == 0x2802 || pname == 0x2803 || pname == 0x8072) { int x = v[0]; if (es_texparam(pname, &x)) fi(target, pname, x); return; }
  f(target, pname, v);
}
static void es_TexParameterfv(unsigned target, unsigned pname, const float *v) {
  ES_REAL(void, f, "glTexParameterfv", (unsigned, unsigned, const float *));
  if (pname == 0x8501) return;
  if (pname == 0x1004 && !G.border) return;                            /* TEXTURE_BORDER_COLOR */
  f(target, pname, v);
}
static void es_SamplerParameteri(unsigned s, unsigned pname, int v) {
  ES_REAL(void, f, "glSamplerParameteri", (unsigned, unsigned, int));
  if (es_texparam(pname, &v)) f(s, pname, v);
}
static void es_SamplerParameterf(unsigned s, unsigned pname, float v) {
  ES_REAL(void, f, "glSamplerParameterf", (unsigned, unsigned, float));
  ES_REAL(void, fi, "glSamplerParameteri", (unsigned, unsigned, int));
  int iv = (int)v;
  if (pname == 0x8501) return;
  if (pname == 0x2802 || pname == 0x2803 || pname == 0x8072) { if (es_texparam(pname, &iv)) fi(s, pname, iv); return; }
  f(s, pname, v);
}
static void es_SamplerParameteriv(unsigned s, unsigned pname, const int *v) {
  ES_REAL(void, f, "glSamplerParameteriv", (unsigned, unsigned, const int *));
  ES_REAL(void, fi, "glSamplerParameteri", (unsigned, unsigned, int));
  if (pname == 0x8501) return;
  if (pname == 0x2802 || pname == 0x2803 || pname == 0x8072) { int x = v[0]; if (es_texparam(pname, &x)) fi(s, pname, x); return; }
  f(s, pname, v);
}
static void es_SamplerParameterfv(unsigned s, unsigned pname, const float *v) {
  ES_REAL(void, f, "glSamplerParameterfv", (unsigned, unsigned, const float *));
  if (pname == 0x8501) return;
  if (pname == 0x1004 && !G.border) return;
  f(s, pname, v);
}

/* ---- states ---- */
/* 1: pass on (cap may have been replaced); 0: ES has no such switch (answer: the value in *always) */
static int es_cap(unsigned *cap, int *always) {
  *always = 1;
  switch (*cap) {
    case 0x809D: case 0x884F: case 0x8642: return 0;                  /* MULTISAMPLE, seamless cube maps, PROGRAM_POINT_SIZE: always on in ES */
    case 0x0B20: case 0x0B41: case 0x2A01: case 0x2A02: case 0x0BF2: *always = 0; return 0;   /* line/polygon smooth, offset point/line, logic op */
    case 0x8DB9: if (G.srgb_ctl) return 1; if (es_once("srgb")) glog("OpenGL ES: no switch for sRGB writing on this device (always on for sRGB targets)"); return 0;
    case 0x864F: *always = 0; return G.depth_clamp;
    case 0x8F9D: *cap = 0x8D69; return 1;                             /* PRIMITIVE_RESTART -> with the fixed index (all bits set) */
  }
  if (*cap >= 0x3000 && *cap <= 0x3007) { *always = 0; return G.clip; }
  return 1;
}
static void es_Enable(unsigned cap) { ES_REAL(void, f, "glEnable", (unsigned)); int a; if (es_cap(&cap, &a)) f(cap); }
static void es_Disable(unsigned cap) { ES_REAL(void, f, "glDisable", (unsigned)); int a; if (es_cap(&cap, &a)) f(cap); }
static unsigned char es_IsEnabled(unsigned cap) { ES_REAL(unsigned char, f, "glIsEnabled", (unsigned)); int a; return es_cap(&cap, &a) ? f(cap) : (unsigned char)a; }
static void es_ClearDepth(double d) { ES_REAL(void, f, "glClearDepthf", (float)); f((float)d); }
static void es_DepthRange(double n, double fa) { ES_REAL(void, f, "glDepthRangef", (float, float)); f((float)n, (float)fa); }
static unsigned es_winbuf(unsigned b) { return (b >= 0x0400 && b <= 0x0408) ? 0x0405 : b; }           /* FRONT, BACK_LEFT, ... -> BACK */
static void es_DrawBuffers(int n, const unsigned *b) {
  ES_REAL(void, f, "glDrawBuffers", (int, const unsigned *));
  unsigned t[16];
  if (n < 0 || n > 16 || !b) { f(n, b); return; }
  for (int i = 0; i < n; i++) t[i] = es_winbuf(b[i]);
  f(n, t);
}
static void es_DrawBuffer(unsigned b) {
  ES_REAL(void, f, "glDrawBuffers", (int, const unsigned *));
  unsigned t[16];
  if (b >= 0x8CE0 && b < 0x8CF0) {                                     /* COLOR_ATTACHMENTi sits at place i in ES */
    int i = (int)(b - 0x8CE0);
    for (int k = 0; k < i; k++) t[k] = 0;
    t[i] = b; f(i + 1, t); return;
  }
  t[0] = es_winbuf(b); f(1, t);
}
static void es_ReadBuffer(unsigned b) { ES_REAL(void, f, "glReadBuffer", (unsigned)); f(es_winbuf(b)); }
static void es_PolygonMode(unsigned face, unsigned mode) {
  static void (*f)(unsigned, unsigned); static int looked;
  if (!looked) { looked = 1; f = G.polymode == 1 ? (void (*)(unsigned, unsigned))es_real("glPolygonModeNV") : G.polymode == 2 ? (void (*)(unsigned, unsigned))es_real("glPolygonModeANGLE") : 0; }
  if (f) f(face, mode);                                                /* wireframe: an extension on some devices */
  else if (mode != 0x1B02 && es_once("polymode")) glog("OpenGL ES: no wireframe drawing on this device; triangles stay filled");
}
static void es_Hint(unsigned target, unsigned mode) { ES_REAL(void, f, "glHint", (unsigned, unsigned)); if (target == 0x8192 || target == 0x8B8B) f(target, mode); }
static void es_PixelStorei(unsigned pname, int v) {
  ES_REAL(void, f, "glPixelStorei", (unsigned, int));
  if (pname == 0x0CF0 || pname == 0x0CF1 || pname == 0x0D00 || pname == 0x0D01) return;      /* byte swapping, bit order: not in ES */
  f(pname, v);
}
static void es_PointSize(float s) { (void)s; }                         /* set by the shader in ES */

/* ---- buffers ---- */
static void *es_MapBuffer(unsigned target, unsigned access) {
  ES_REAL(void *, f, "glMapBufferRange", (unsigned, intptr_t, intptr_t, unsigned));
  ES_REAL(void, gp, "glGetBufferParameteriv", (unsigned, unsigned, int *));
  int size = 0; gp(target, 0x8764, &size);
  return size > 0 ? f(target, 0, size, access == 0x88B8 ? 1u : access == 0x88B9 ? 2u : 3u) : 0;
}
static void es_GetBufferSubData(unsigned target, intptr_t off, intptr_t size, void *data) {
  ES_REAL(void *, f, "glMapBufferRange", (unsigned, intptr_t, intptr_t, unsigned));
  ES_REAL(unsigned char, un, "glUnmapBuffer", (unsigned));
  void *p = size > 0 ? f(target, off, size, 1) : 0;
  if (p) { memcpy(data, p, (size_t)size); un(target); }
}

/* ---- queries ---- */
static unsigned es_qtarget(unsigned t) { return t == 0x8914 ? 0x8C2F : t; }      /* SAMPLES_PASSED -> ANY_SAMPLES_PASSED: "was anything drawn", not how much */
static int es_qskip(unsigned t) { return (t == 0x88BF || t == 0x8E28) && !G.timer; }
static void es_BeginQuery(unsigned t, unsigned id) { ES_REAL(void, f, "glBeginQuery", (unsigned, unsigned)); if (!es_qskip(t)) f(es_qtarget(t), id); }
static void es_EndQuery(unsigned t) { ES_REAL(void, f, "glEndQuery", (unsigned)); if (!es_qskip(t)) f(es_qtarget(t)); }
static void es_GetQueryiv(unsigned t, unsigned pname, int *v) { ES_REAL(void, f, "glGetQueryiv", (unsigned, unsigned, int *)); *v = 0; if (!es_qskip(t)) f(es_qtarget(t), pname, v); }
static void es_GetQueryObjectuiv(unsigned id, unsigned pname, unsigned *v) {
  ES_REAL(void, f, "glGetQueryObjectuiv", (unsigned, unsigned, unsigned *));
  *v = pname == 0x8867;                                                /* a query that never ran: "result available", value 0 */
  f(id, pname, v);
}
static void es_GetQueryObjectiv(unsigned id, unsigned pname, int *v) { unsigned u; es_GetQueryObjectuiv(id, pname, &u); *v = (int)u; }
static void es_GetQueryObjectui64v(unsigned id, unsigned pname, uint64_t *v) {
  ES_REAL(void, f, "glGetQueryObjectui64v", (unsigned, unsigned, uint64_t *));
  if (f && G.timer) { *v = pname == 0x8867; f(id, pname, v); return; }
  unsigned u; es_GetQueryObjectuiv(id, pname, &u); *v = u;
}
static void es_GetQueryObjecti64v(unsigned id, unsigned pname, int64_t *v) { uint64_t u; es_GetQueryObjectui64v(id, pname, &u); *v = (int64_t)u; }
static void es_QueryCounter(unsigned id, unsigned target) { ES_REAL(void, f, "glQueryCounter", (unsigned, unsigned)); if (f && G.timer) f(id, target); }

/* ---- drawing ---- */
static void es_MultiDrawArrays(unsigned mode, const int *first, const int *count, int n) {
  ES_REAL(void, f, "glDrawArrays", (unsigned, int, int));
  for (int i = 0; i < n; i++) if (count[i] > 0) f(mode, first[i], count[i]);
}
static void es_MultiDrawElements(unsigned mode, const int *count, unsigned type, const void *const *idx, int n) {
  ES_REAL(void, f, "glDrawElements", (unsigned, int, unsigned, const void *));
  for (int i = 0; i < n; i++) if (count[i] > 0) f(mode, count[i], type, idx[i]);
}
static void es_MultiDrawElementsBaseVertex(unsigned mode, const int *count, unsigned type, const void *const *idx, int n, const int *base) {
  ES_REAL(void, f, "glDrawElementsBaseVertex", (unsigned, int, unsigned, const void *, int));
  for (int i = 0; f && i < n; i++) if (count[i] > 0) f(mode, count[i], type, idx[i], base[i]);
}
static void es_VertexAttribPointer(unsigned index, int size, unsigned type, unsigned char norm, int stride, const void *p) {
  ES_REAL(void, f, "glVertexAttribPointer", (unsigned, int, unsigned, unsigned char, int, const void *));
  if (size == 0x80E1) {                                                /* four bytes in BGRA order (a Direct3D colour): ES has no such attribute */
    if (es_once("attr-bgra")) glog("OpenGL ES: a vertex attribute in BGRA order (attribute %u): passed as RGBA, red and blue of that colour are swapped", index);
    size = 4;
  }
  f(index, size, type, norm, stride, p);
}
static void es_ReadPixels(int x, int y, int w, int h, unsigned fmt, unsigned type, void *data) {
  ES_REAL(void, f, "glReadPixels", (int, int, int, int, unsigned, unsigned, void *));
  ES_REAL(void, GetIntegerv, "glGetIntegerv", (unsigned, int *));
  if (type == 0x8367) type = 0x1401;
  if (fmt == 0x80E1 && type == 0x1401 && !G.bgra_read) {
    int pbo = 0, rowlen = 0; GetIntegerv(0x88ED, &pbo); GetIntegerv(0x0D02, &rowlen);
    f(x, y, w, h, 0x1908, type, data);
    if (!pbo && data) {
      size_t stride = (size_t)(rowlen ? rowlen : w) * 4;
      for (int r = 0; r < h; r++) { unsigned char *p = (unsigned char *)data + (size_t)r * stride; for (int i = 0; i < w; i++, p += 4) { unsigned char t = p[0]; p[0] = p[2]; p[2] = t; } }
    }
    return;
  }
  f(x, y, w, h, fmt, type, data);
}

static char *es_shader_text(int count, const char *const *strs, const int *lens, int ver, const char *exts) { return es_shader_text_kind(count, strs, lens, ver, exts, -1); }
/* OpenGL lets the program number the outputs of a fragment shader by name before linking. OpenGL ES has no such call:
 * the numbers are written into the shader text (es_out_locations). A request that asks for another number than the text
 * got is logged, once per name. */
static void es_BindFragDataLocation(unsigned prog, unsigned number, const char *name) {
  (void)prog;
  int want = -1;
  if (name && !strcmp(name, "cg_FragColor")) want = 0;
  else if (name && !strncmp(name, "cg_FragData", 11) && name[11] >= '0' && name[11] <= '9' && !name[12]) want = name[11] - '0';
  char key[80]; snprintf(key, sizeof key, "fragdata-%.60s-%u", name ? name : "", number);
  if (want != (int)number && es_once(key)) glog("OpenGL ES: the program asks for fragment output \"%s\" at number %u; the shader text was given %s", name ? name : "", number, want < 0 ? "numbers in the order of declaration" : "another number");
}

/* ---- shaders ---- */
static void es_ShaderSource(unsigned shader, int count, const char *const *strs, const int *lens) {
  ES_REAL(void, f, "glShaderSource", (unsigned, int, const char *const *, const int *));
  ES_REAL(void, gi, "glGetShaderiv", (unsigned, unsigned, int *));
  int kind = 0; if (gi) gi(shader, 0x8B4F, &kind);
  char *t = es_shader_text_kind(count, strs, lens, G.ver, G.shader_ext, kind == 0x8B30 ? 1 : kind == 0x8B31 ? 0 : -1);
  const char *one = t;
  f(shader, 1, &one, 0);
  free(t);
  G.shaders++;
}
/* a shader the device's compiler refuses is the first thing to look at: its message goes to the log (the first few) */
static void es_CompileShader(unsigned shader) {
  ES_REAL(void, f, "glCompileShader", (unsigned));
  ES_REAL(void, gi, "glGetShaderiv", (unsigned, unsigned, int *));
  ES_REAL(void, gl, "glGetShaderInfoLog", (unsigned, int, int *, char *));
  f(shader);
  int ok = 1; gi(shader, 0x8B81, &ok);
  if (!ok) {
    static uint32_t seen[64]; static int nseen;
    G.shader_fail++;
    char info[900] = ""; int type = 0; gl(shader, sizeof info, 0, info); gi(shader, 0x8B4F, &type);
    for (char *p = info; *p; p++) if (*p == '\n' || *p == '\r') *p = '|';
    if (es_new_text(info, seen, &nseen, 64))               /* each kind of message once */
      glog("OpenGL ES: shader does not compile (refused so far: %lu of %lu; %s): %.800s", G.shader_fail, G.shaders, type == 0x8B31 ? "vertex" : type == 0x8B30 ? "fragment" : "other", info);
  }
  if (G.shaders % 500 == 0) glog("OpenGL ES: shaders so far: %lu compiled, %lu refused", G.shaders - G.shader_fail, G.shader_fail);
}
static void es_LinkProgram(unsigned prog) {
  ES_REAL(void, f, "glLinkProgram", (unsigned));
  ES_REAL(void, gi, "glGetProgramiv", (unsigned, unsigned, int *));
  ES_REAL(void, gl, "glGetProgramInfoLog", (unsigned, int, int *, char *));
  static unsigned long fails, links; static uint32_t seen[32]; static int nseen;
  f(prog);
  links++;
  int ok = 1; gi(prog, 0x8B82, &ok);
  if (!ok) {
    char info[900] = ""; gl(prog, sizeof info, 0, info);
    for (char *p = info; *p; p++) if (*p == '\n' || *p == '\r') *p = '|';
    fails++;
    if (es_new_text(info, seen, &nseen, 32)) glog("OpenGL ES: program does not link (refused so far: %lu of %lu): %.800s", fails, links, info);
  }
}

/* ---- what the library says about itself ---- */
static const unsigned char *es_GetString(unsigned name) {
  ES_REAL(const unsigned char *, f, "glGetString", (unsigned));
  switch (name) {
    case 0x1F02: return (const unsigned char *)G.version;              /* VERSION */
    case 0x8B8C: return (const unsigned char *)"3.30";                  /* SHADING_LANGUAGE_VERSION */
    case 0x1F03: return (const unsigned char *)"";                      /* EXTENSIONS: not in a core context */
  }
  return f(name);
}
static const unsigned char *es_GetStringi(unsigned name, unsigned i) {
  ES_REAL(const unsigned char *, f, "glGetStringi", (unsigned, unsigned));
  if (name == 0x1F03) return i < (unsigned)G.next ? (const unsigned char *)G.ext[i] : 0;
  return f(name, i);
}
static void es_GetIntegerv(unsigned pname, int *v) {
  ES_REAL(void, f, "glGetIntegerv", (unsigned, int *));
  switch (pname) {
    case 0x821B: *v = 3; return;                                       /* MAJOR_VERSION */
    case 0x821C: *v = 3; return;                                       /* MINOR_VERSION */
    case 0x821D: *v = G.next; return;                                  /* NUM_EXTENSIONS */
    case 0x9126: *v = 1; return;                                       /* CONTEXT_PROFILE_MASK: core */
    case 0x821E: *v = 0; return;                                       /* CONTEXT_FLAGS */
    case 0x0C32: *v = 1; return;                                       /* DOUBLEBUFFER */
    case 0x0C33: *v = 0; return;                                       /* STEREO */
    case 0x0C01: *v = 0; f(0x8825, v); return;                         /* DRAW_BUFFER -> DRAW_BUFFER0 */
    case 0x0B40: v[0] = v[1] = 0x1B02; return;                         /* POLYGON_MODE: FILL */
    case 0x84F8: pname = 0x0D33; break;                                /* MAX_RECTANGLE_TEXTURE_SIZE */
    case 0x0D32: if (!G.clip) { *v = 0; return; } break;              /* MAX_CLIP_DISTANCES */
    case 0x88FC: *v = 0; return;                                       /* MAX_DUAL_SOURCE_DRAW_BUFFERS */
    case 0x8F9E: *v = -1; return;                                      /* PRIMITIVE_RESTART_INDEX */
  }
  *v = 0;
  f(pname, v);
}

/* messages of the device's library about calls it refused (KHR_debug): each distinct one once */
static void es_debug_cb(unsigned source, unsigned type, unsigned id, unsigned severity, int length, const char *msg, const void *user) {
  (void)source; (void)length; (void)user;
  static int shown; static uint32_t seen[256]; static int nseen;
  if (type != 0x824C && type != 0x824E) return;                        /* errors and undefined behaviour only */
  uint32_t hsh = id * 2654435761u;
  for (const char *p = msg; p && *p; p++) if (*p < '0' || *p > '9') hsh = hsh * 31 + (unsigned char)*p;   /* numbers left out: one line per kind */
  for (int i = 0; i < nseen; i++) if (seen[i] == hsh) return;
  if (nseen < 256) seen[nseen++] = hsh;
  if (shown++ < 120) glog("OpenGL ES refused a call: %.300s (severity %#x)", msg ? msg : "", severity);
}

static int es_has(const char *list, const char *name) {
  size_t n = strlen(name);
  for (const char *p = list; (p = strstr(p, name)); p += n) if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n])) return 1;
  return 0;
}
/* with a context current for the first time: what this device's OpenGL ES can do */
static void es_setup(void) {
  if (G.ready) return;
  G.ready = 1;
  const unsigned char *(*gs)(unsigned) = (const unsigned char *(*)(unsigned))es_real("glGetString");
  const unsigned char *(*gsi)(unsigned, unsigned) = (const unsigned char *(*)(unsigned, unsigned))es_real("glGetStringi");
  void (*gi)(unsigned, int *) = (void (*)(unsigned, int *))es_real("glGetIntegerv");
  const char *ver = gs ? (const char *)gs(0x1F02) : 0, *ren = gs ? (const char *)gs(0x1F01) : 0;
  int major = 3, minor = 0;
  if (gi) { gi(0x821B, &major); gi(0x821C, &minor); }
  G.ver = major * 10 + minor;
  snprintf(G.renderer, sizeof G.renderer, "%s", ren ? ren : "?");
  snprintf(G.version, sizeof G.version, "3.3.0 (Core Profile) on %.150s", ver ? ver : "OpenGL ES");
  static char all[12000]; int an = 0, n = 0;
  if (gi) gi(0x821D, &n);
  for (int i = 0; gsi && i < n && an < (int)sizeof all - 100; i++) { const char *e = (const char *)gsi(0x1F03, (unsigned)i); if (e) an += snprintf(all + an, sizeof all - (size_t)an, "%s ", e); }
  G.s3tc = es_has(all, "GL_EXT_texture_compression_s3tc") || (es_has(all, "GL_EXT_texture_compression_dxt1") && es_has(all, "GL_ANGLE_texture_compression_dxt5"));
  G.s3tc_srgb = es_has(all, "GL_EXT_texture_compression_s3tc_srgb");
  G.rgtc = es_has(all, "GL_EXT_texture_compression_rgtc");
  G.aniso = es_has(all, "GL_EXT_texture_filter_anisotropic");
  G.clip = es_has(all, "GL_EXT_clip_cull_distance");
  G.bgra_read = es_has(all, "GL_EXT_read_format_bgra");
  G.depth_clamp = es_has(all, "GL_EXT_depth_clamp");
  G.srgb_ctl = es_has(all, "GL_EXT_sRGB_write_control");
  G.norm16 = es_has(all, "GL_EXT_texture_norm16");
  G.timer = es_has(all, "GL_EXT_disjoint_timer_query");
  G.polymode = es_has(all, "GL_NV_polygon_mode") ? 1 : es_has(all, "GL_ANGLE_polygon_mode") ? 2 : 0;
  G.border = G.ver >= 32 || es_has(all, "GL_EXT_texture_border_clamp") || es_has(all, "GL_OES_texture_border_clamp");
  if (getenv("RECOMP_ES_NO_BC")) G.s3tc = G.s3tc_srgb = G.rgtc = 0;   /* for testing the decoder of this file */
  /* shader language extensions that bring OpenGL ES nearer to OpenGL 3.3; below 3.2 also what 3.2 has built in */
  { static const char *const any[] = {"GL_EXT_clip_cull_distance", "GL_EXT_shader_implicit_conversions", 0};
    static const char *const old[] = {"GL_EXT_shader_io_blocks", "GL_EXT_texture_buffer", "GL_EXT_texture_cube_map_array", "GL_EXT_gpu_shader5", "GL_OES_sample_variables",
                                      "GL_OES_shader_multisample_interpolation", "GL_EXT_geometry_shader", "GL_OES_texture_storage_multisample_2d_array", 0};
    int sn = 0;
    for (int i = 0; any[i]; i++) if (es_has(all, any[i]) && !(i == 1 && getenv("RECOMP_ES_STRICT"))) sn += snprintf(G.shader_ext + sn, sizeof G.shader_ext - (size_t)sn, "%s ", any[i]);
    for (int i = 0; G.ver < 32 && old[i]; i++) if (es_has(all, old[i])) sn += snprintf(G.shader_ext + sn, sizeof G.shader_ext - (size_t)sn, "%s ", old[i]);
    glog("OpenGL ES: shader extensions switched on in every shader: %s", sn ? G.shader_ext : "none");
  }
  /* the extension names an OpenGL 3.3 program looks for, for what this device has */
  #define ADD(cond, name) if ((cond) && G.next < 47) G.ext[G.next++] = name
  /* kept short on purpose: with few optional features the program takes its plain OpenGL 3.3 route.
   * S3TC and RGTC are always offered: where the device does not take them, this file decodes them. */
  ADD(1, "GL_ARB_seamless_cube_map"); ADD(1, "GL_ARB_framebuffer_sRGB"); ADD(1, "GL_EXT_framebuffer_sRGB"); ADD(1, "GL_ARB_texture_float");
  ADD(1, "GL_EXT_texture_compression_s3tc"); ADD(1, "GL_EXT_texture_compression_dxt1"); ADD(1, "GL_EXT_texture_sRGB");
  ADD(1, "GL_ARB_texture_compression_rgtc"); ADD(1, "GL_EXT_texture_compression_rgtc");
  ADD(G.aniso, "GL_EXT_texture_filter_anisotropic"); ADD(G.aniso, "GL_ARB_texture_filter_anisotropic");
  ADD(G.depth_clamp, "GL_ARB_depth_clamp"); ADD(G.timer, "GL_ARB_timer_query");
  #undef ADD
  glog("OpenGL ES of the device: %s | %s | %s", ver ? ver : "?", ren ? ren : "?", gs ? (const char *)gs(0x1F00) : "?");
  glog("OpenGL ES %d.%d, %d extensions; used here: S3TC %d, S3TC sRGB %d, RGTC %d, anisotropic filter %d, clip distances %d, BGRA read %d, depth clamp %d, "
       "sRGB write switch %d, 16-bit textures %d, timer queries %d, border clamp %d", major, minor, n, G.s3tc, G.s3tc_srgb, G.rgtc, G.aniso, G.clip, G.bgra_read, G.depth_clamp, G.srgb_ctl, G.norm16, G.timer, G.border);
  { char row[300]; int rn = 0;
    for (const char *p = all; *p;) {
      const char *sp = strchr(p, ' '); int len = sp ? (int)(sp - p) : (int)strlen(p);
      const char *e = p; int el = len; if (!strncmp(e, "GL_", 3)) { e += 3; el -= 3; }
      if (rn + el + 2 > 270) { glog("es ext: %s", row); rn = 0; }
      rn += snprintf(row + rn, sizeof row - (size_t)rn, "%.*s ", el, e);
      p += len; while (*p == ' ') p++;
    }
    if (rn) glog("es ext: %s", row);
  }
  if (!getenv("RECOMP_GL_QUIET")) {
    void (*cb)(void *, const void *) = (void (*)(void *, const void *))es_real_any("glDebugMessageCallback");
    void (*en)(unsigned) = (void (*)(unsigned))es_real("glEnable");
    if (cb && en) { cb((void *)es_debug_cb, 0); en(0x92E0); en(0x8242); }
    glog("OpenGL ES: the library's reports about calls it refuses: %s", cb && en ? "on (each kind is logged once)" : "not offered by this device");
  }
}

static const struct { const char *name; void *fn; } es_table[] = {
  {"glTexImage2D", es_TexImage2D}, {"glTexSubImage2D", es_TexSubImage2D}, {"glTexImage3D", es_TexImage3D}, {"glTexSubImage3D", es_TexSubImage3D},
  {"glCompressedTexImage2D", es_CompressedTexImage2D}, {"glCompressedTexSubImage2D", es_CompressedTexSubImage2D},
  {"glCompressedTexImage3D", es_CompressedTexImage3D}, {"glCompressedTexSubImage3D", es_CompressedTexSubImage3D}, {"glCheckFramebufferStatus", es_CheckFramebufferStatus},
  {"glTexStorage2D", es_TexStorage2D}, {"glTexStorage3D", es_TexStorage3D}, {"glTexImage2DMultisample", es_TexImage2DMultisample},
  {"glRenderbufferStorage", es_RenderbufferStorage}, {"glRenderbufferStorageMultisample", es_RenderbufferStorageMultisample},
  {"glTexParameteri", es_TexParameteri}, {"glTexParameterf", es_TexParameterf}, {"glTexParameteriv", es_TexParameteriv}, {"glTexParameterfv", es_TexParameterfv},
  {"glSamplerParameteri", es_SamplerParameteri}, {"glSamplerParameterf", es_SamplerParameterf}, {"glSamplerParameteriv", es_SamplerParameteriv}, {"glSamplerParameterfv", es_SamplerParameterfv},
  {"glEnable", es_Enable}, {"glDisable", es_Disable}, {"glIsEnabled", es_IsEnabled}, {"glClearDepth", es_ClearDepth}, {"glDepthRange", es_DepthRange},
  {"glDrawBuffer", es_DrawBuffer}, {"glDrawBuffers", es_DrawBuffers}, {"glDrawBuffersARB", es_DrawBuffers}, {"glReadBuffer", es_ReadBuffer}, {"glPolygonMode", es_PolygonMode},
  {"glHint", es_Hint}, {"glPixelStorei", es_PixelStorei}, {"glPointSize", es_PointSize},
  {"glMapBuffer", es_MapBuffer}, {"glMapBufferARB", es_MapBuffer}, {"glGetBufferSubData", es_GetBufferSubData},
  {"glBeginQuery", es_BeginQuery}, {"glEndQuery", es_EndQuery}, {"glGetQueryiv", es_GetQueryiv}, {"glGetQueryObjectuiv", es_GetQueryObjectuiv}, {"glGetQueryObjectiv", es_GetQueryObjectiv},
  {"glGetQueryObjectui64v", es_GetQueryObjectui64v}, {"glGetQueryObjecti64v", es_GetQueryObjecti64v}, {"glQueryCounter", es_QueryCounter},
  {"glMultiDrawArrays", es_MultiDrawArrays}, {"glMultiDrawElements", es_MultiDrawElements}, {"glMultiDrawElementsBaseVertex", es_MultiDrawElementsBaseVertex},
  {"glVertexAttribPointer", es_VertexAttribPointer}, {"glReadPixels", es_ReadPixels},
  {"glShaderSource", es_ShaderSource}, {"glBindFragDataLocation", es_BindFragDataLocation}, {"glBindFragDataLocationEXT", es_BindFragDataLocation}, {"glCompileShader", es_CompileShader}, {"glLinkProgram", es_LinkProgram},
  {"glGetString", es_GetString}, {"glGetStringi", es_GetStringi}, {"glGetIntegerv", es_GetIntegerv},
  /* the library's messages go to this file's own function (es_setup): the program's function is translated code, the library cannot call it */
  {"glDebugMessageCallback", es_nop0}, {"glDebugMessageCallbackARB", es_nop0}, {"glDebugMessageCallbackKHR", es_nop0},
};
/* the function to call for an OpenGL name; 0 when ES has none */
static void *es_sym(const char *name) {
  for (unsigned i = 0; i < sizeof es_table / sizeof es_table[0]; i++) if (!strcmp(es_table[i].name, name)) return es_table[i].fn;
  return es_real_any(name);
}
/* is this the name of an extension function (ends in capital letters, like ...ARB, ...EXT)? */
static int es_vendor_name(const char *name) {
  size_t n = strlen(name); int caps = 0;
  while (n > 0 && name[n - 1] >= 'A' && name[n - 1] <= 'Z') { n--; caps++; }
  return caps >= 2;
}
#endif
