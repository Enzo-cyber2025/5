/* Two small tools around runtime/gl_es.h for the shader census (ci/shader_census.py):
 *   es_tool text <version 30|31|32> <extensions, blank separated> < shader.glsl > shader.es.glsl
 *       the text the layer hands to OpenGL ES for an OpenGL 3.3 shader (no graphics library needed)
 *   es_tool compile < list of files (one per line, ending in .vert or .frag)
 *       every shader goes through the layer into the compiler of this machine's real OpenGL ES library;
 *       prints how many it took and each kind of message it gave, with a count.
 *       RECOMP_ES_STRICT=1: without the extension that lets a whole number stand where a decimal one is wanted
 *       (ANGLE, the OpenGL ES library of many phones, does not have that extension). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { void *lib_gl; void *(*GetProcAddress)(const char *); } E;
static int g_quiet;
static void glog(const char *fmt, ...) { if (g_quiet) return; va_list ap; va_start(ap, fmt); printf("[layer] "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
#include "gl_es.h"

static char *slurp(FILE *f, size_t *n) {
  size_t cap = 1 << 16, len = 0; char *b = malloc(cap);
  for (size_t r; (r = fread(b + len, 1, cap - len - 1, f)) > 0;) { len += r; if (len + 1 >= cap) b = realloc(b, cap *= 2); }
  b[len] = 0; if (n) *n = len;
  return b;
}
static struct { char msg[400]; int count; char first[200]; } g_kinds[400];
static int g_nkinds;
static void kind_add(const char *msg, const char *file) {
  char norm[400]; int k = 0;
  for (const char *p = msg; *p && k < 398; p++) { if (*p >= '0' && *p <= '9') { if (k && norm[k - 1] == '#') continue; norm[k++] = '#'; } else norm[k++] = *p; }
  norm[k] = 0;
  for (int i = 0; i < g_nkinds; i++) if (!strcmp(g_kinds[i].msg, norm)) { g_kinds[i].count++; return; }
  if (g_nkinds < 400) { snprintf(g_kinds[g_nkinds].msg, 400, "%s", norm); snprintf(g_kinds[g_nkinds].first, 200, "%s", file); g_kinds[g_nkinds++].count = 1; }
}

int main(int argc, char **argv) {
  if (argc >= 2 && !strcmp(argv[1], "text")) {
    char *src = slurp(stdin, 0); const char *one = src;
    char *t = es_shader_text(1, &one, 0, argc > 2 ? atoi(argv[2]) : 32, argc > 3 ? argv[3] : "");
    fputs(t, stdout);
    return 0;
  }
  if (argc < 2 || strcmp(argv[1], "compile")) { fprintf(stderr, "usage: es_tool text <ver> <exts> | es_tool compile\n"); return 2; }
  void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL), *gl = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_GLOBAL);
  if (!egl || !gl) { printf("NOT RUN: no EGL / OpenGL ES library on this machine\n"); return 2; }
  void *(*GetPlatformDisplay)(unsigned, void *, const intptr_t *) = dlsym(egl, "eglGetPlatformDisplay");
  void *(*GetDisplay)(void *) = dlsym(egl, "eglGetDisplay");
  unsigned (*Initialize)(void *, int *, int *) = dlsym(egl, "eglInitialize");
  unsigned (*BindAPI)(unsigned) = dlsym(egl, "eglBindAPI");
  unsigned (*ChooseConfig)(void *, const int *, void **, int, int *) = dlsym(egl, "eglChooseConfig");
  void *(*CreatePbufferSurface)(void *, void *, const int *) = dlsym(egl, "eglCreatePbufferSurface");
  void *(*CreateContext)(void *, void *, void *, const int *) = dlsym(egl, "eglCreateContext");
  unsigned (*MakeCurrent)(void *, void *, void *, void *) = dlsym(egl, "eglMakeCurrent");
  void *dpy = GetPlatformDisplay ? GetPlatformDisplay(0x31DD, 0, 0) : 0;
  if (!dpy) dpy = GetDisplay(0);
  int major = 0, minor = 0, n = 0; void *cfg = 0;
  const int want[] = {0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038};
  if (!dpy || !Initialize(dpy, &major, &minor) || !BindAPI(0x30A0) || !ChooseConfig(dpy, want, &cfg, 1, &n) || n < 1) { printf("NOT RUN: EGL has no OpenGL ES 3 here\n"); return 2; }
  void *ctx = 0;
  for (int m = 2; m >= 0 && !ctx; m--) { const int at[] = {0x3098, 3, 0x30FB, m, 0x3038}; ctx = CreateContext(dpy, cfg, 0, at); }
  const int sa[] = {0x3057, 16, 0x3056, 16, 0x3038};
  void *surf = CreatePbufferSurface(dpy, cfg, sa);
  if (!ctx || !surf || !MakeCurrent(dpy, surf, surf, ctx)) { printf("NOT RUN: no OpenGL ES 3 context\n"); return 2; }
  E.lib_gl = gl; E.GetProcAddress = dlsym(egl, "eglGetProcAddress");
  setenv("RECOMP_GL_QUIET", "1", 1);
  g_quiet = 1; es_setup(); g_quiet = 0;
  printf("compiler: %s | %s; shader extensions switched on by the layer: %s\n", G.version, G.renderer, G.shader_ext[0] ? G.shader_ext : "none");
  g_quiet = 1;
  unsigned (*CreateShader)(unsigned) = es_sym("glCreateShader"); void (*DeleteShader)(unsigned) = es_sym("glDeleteShader");
  void (*ShaderSource)(unsigned, int, const char *const *, const int *) = es_sym("glShaderSource");
  void (*CompileShader)(unsigned) = (void (*)(unsigned))es_real("glCompileShader");
  void (*GetShaderiv)(unsigned, unsigned, int *) = es_sym("glGetShaderiv"); void (*GetShaderInfoLog)(unsigned, int, int *, char *) = es_sym("glGetShaderInfoLog");
  char path[1000]; int total = 0, bad = 0, badv = 0, badf = 0;
  while (fgets(path, sizeof path, stdin)) {
    path[strcspn(path, "\r\n")] = 0;
    FILE *f = fopen(path, "rb"); if (!f) continue;
    char *src = slurp(f, 0); fclose(f);
    int vert = strstr(path, ".vert") != 0;
    unsigned sh = CreateShader(vert ? 0x8B31 : 0x8B30);
    const char *one = src; int ok = 0;
    ShaderSource(sh, 1, &one, 0); CompileShader(sh); GetShaderiv(sh, 0x8B81, &ok);
    total++;
    if (!ok) {
      char info[4000] = ""; GetShaderInfoLog(sh, sizeof info, 0, info);
      bad++; if (vert) badv++; else badf++;
      const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
      int any = 0;
      for (char *line = strtok(info, "\n"); line; line = strtok(0, "\n")) {          /* each message line of the compiler counts once per shader */
        if (!strstr(line, "rror")) continue;
        char *m = strstr(line, ": "); kind_add(m ? line : line, base); any = 1;
      }
      if (!any) kind_add("(no message)", base);
    }
    DeleteShader(sh); free(src);
  }
  printf("shaders: %d; taken: %d; refused: %d (vertex %d, fragment %d)\n", total, total - bad, bad, badv, badf);
  for (int i = 0; i < g_nkinds; i++) for (int j = i + 1; j < g_nkinds; j++) if (g_kinds[j].count > g_kinds[i].count) { __typeof__(g_kinds[0]) t = g_kinds[i]; g_kinds[i] = g_kinds[j]; g_kinds[j] = t; }
  for (int i = 0; i < g_nkinds && i < 80; i++) printf("%6d  %s   [first: %s]\n", g_kinds[i].count, g_kinds[i].msg, g_kinds[i].first);
  if (g_nkinds > 80) printf("... %d more kinds of message\n", g_nkinds - 80);
  return 0;
}
