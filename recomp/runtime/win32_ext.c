/* Larger Win32 layer for recompiled real programs: kernel32 core (memory, modules, process,
 * time, synchronisation, threads, files). Functions here override the minimal ones of
 * win32_recomp.c (those are weak). Only what programs were actually seen to call. */
#include "win32_ext.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* ---------------------------------------------------------------- helpers */
static int g_log = -1;
void x_vlog(const char *fmt, ...) {              /* RECOMP_LOG=2: detail, first lines only */
  static int level = -1, left = 3000;
  if (level < 0) { const char *e = getenv("RECOMP_LOG"); level = e ? atoi(e) : 0; }
  if (level < 2 || left <= 0) return;
  left--;
  va_list ap;
  va_start(ap, fmt);
  fputs("[w32] ", stderr);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}
void x_log(const char *fmt, ...) {
  if (g_log < 0) g_log = getenv("RECOMP_LOG") != 0;
  if (!g_log) return;
  va_list ap;
  va_start(ap, fmt);
  fputs("[w32] ", stderr);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}
void x_seterr(uint32_t e) { w32_SetLastError(e); }
size_t x_wlen(const wch *w) { size_t n = 0; while (w[n]) n++; return n; }
size_t x_w2u(const wch *w, long wn, char *out, size_t n) {
  size_t o = 0;
  if (wn < 0) wn = (long)x_wlen(w);
  for (long i = 0; i < wn; i++) {
    uint32_t ch = w[i];
    if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < wn && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) { ch = 0x10000 + ((ch - 0xD800) << 10) + (w[i + 1] - 0xDC00); i++; }
    char b[4]; int k;
    if (ch < 0x80) { b[0] = (char)ch; k = 1; }
    else if (ch < 0x800) { b[0] = (char)(0xC0 | (ch >> 6)); b[1] = (char)(0x80 | (ch & 63)); k = 2; }
    else if (ch < 0x10000) { b[0] = (char)(0xE0 | (ch >> 12)); b[1] = (char)(0x80 | ((ch >> 6) & 63)); b[2] = (char)(0x80 | (ch & 63)); k = 3; }
    else { b[0] = (char)(0xF0 | (ch >> 18)); b[1] = (char)(0x80 | ((ch >> 12) & 63)); b[2] = (char)(0x80 | ((ch >> 6) & 63)); b[3] = (char)(0x80 | (ch & 63)); k = 4; }
    if (o + k + 1 > n) break;
    memcpy(out + o, b, k); o += k;
  }
  if (n) out[o < n ? o : n - 1] = 0;
  return o;
}
size_t x_u2w(const char *s, wch *out, size_t n) {
  size_t o = 0;
  const unsigned char *p = (const unsigned char *)s;
  while (*p) {
    uint32_t ch = *p++;
    if (ch >= 0xF0 && p[0] && p[1] && p[2]) { ch = ((ch & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (ch >= 0xE0 && p[0] && p[1]) { ch = ((ch & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (ch >= 0xC0 && p[0]) { ch = ((ch & 31) << 6) | (p[0] & 63); p += 1; }
    if (ch >= 0x10000) {
      ch -= 0x10000;
      if (out && o + 1 < n) { out[o] = (uint16_t)(0xD800 + (ch >> 10)); out[o + 1] = (uint16_t)(0xDC00 + (ch & 0x3FF)); }
      o += 2;
    } else { if (out && o < n) out[o] = (uint16_t)ch; o++; }
  }
  if (out && n) out[o < n ? o : n - 1] = 0;
  return o;
}
const char *x_wtmp(uint64_t wptr) {
  static __thread char buf[4][600];
  static __thread int k;
  char *b = buf[k++ & 3];
  if (!wptr) return "(null)";
  x_w2u(P(wptr), -1, b, 600);
  return b;
}
uint64_t x_unix_to_filetime(int64_t sec, long nsec) { return ((uint64_t)sec + 11644473600ull) * 10000000ull + (uint64_t)nsec / 100; }

/* ---- paths: drive C: lives in $RECOMP_ROOT/c, names are matched without regard to case ---- */
static char g_cwd[600] = "C:\\game\\bin\\win_x64";
const char *x_cwd(void) { return g_cwd; }
void x_set_cwd(const char *w) { snprintf(g_cwd, sizeof g_cwd, "%s", w); }
static const char *x_root(void) {
  static char root[600];
  if (!root[0]) { const char *e = getenv("RECOMP_ROOT"); snprintf(root, sizeof root, "%s", e ? e : w32_host_file_dir()); }
  return root;
}
void x_winpath(const char *in, char *out, size_t n) {
  char tmp[1400];
  if (!strncmp(in, "\\\\?\\", 4)) in += 4;
  if (isalpha((unsigned char)in[0]) && in[1] == ':') snprintf(tmp, sizeof tmp, "%s", in);
  else if (in[0] == '\\' || in[0] == '/') snprintf(tmp, sizeof tmp, "C:%s", in);
  else snprintf(tmp, sizeof tmp, "%s\\%s", g_cwd, in);
  /* normalise separators, "." and ".." */
  char *parts[128]; int np = 0;
  for (char *p = tmp + 2; *p;) {
    while (*p == '\\' || *p == '/') *p++ = 0;
    if (!*p) break;
    char *s = p;
    while (*p && *p != '\\' && *p != '/') p++;
    char save = *p; *p = 0;
    if (!strcmp(s, ".")) { /* skip */ }
    else if (!strcmp(s, "..")) { if (np) np--; }
    else if (np < 128) parts[np++] = s;
    if (save) p++;
  }
  size_t o = (size_t)snprintf(out, n, "%c:", toupper((unsigned char)tmp[0]));
  if (!np && o + 1 < n) { out[o++] = '\\'; out[o] = 0; }
  for (int i = 0; i < np && o + 1 < n; i++) o += (size_t)snprintf(out + o, n - o, "\\%s", parts[i]);
}
void x_hostpath(const char *win, char *out, size_t n) {
  size_t o = (size_t)snprintf(out, n, "%s/%c", x_root(), tolower((unsigned char)win[0]));
  const char *p = win + 2;
  while (*p && o + 2 < n) {
    while (*p == '\\') p++;
    if (!*p) break;
    char comp[300]; size_t k = 0;
    while (*p && *p != '\\' && k + 1 < sizeof comp) comp[k++] = *p++;
    comp[k] = 0;
    size_t base = o;
    o += (size_t)snprintf(out + o, n - o, "/%s", comp);
    struct stat st;
    if (o < n && lstat(out, &st) != 0) {                 /* not found with this spelling: look for another case */
      out[base] = 0;
      DIR *d = opendir(out);
      const char *hit = 0;
      struct dirent *e;
      while (d && (e = readdir(d))) if (!strcasecmp(e->d_name, comp)) { hit = e->d_name; break; }
      o = base + (size_t)snprintf(out + base, n - base, "/%s", hit ? hit : comp);
      if (d) closedir(d);
    }
  }
}
void x_hostpath_any(const char *in, char *out, size_t n) {
  char w[1400];
  x_winpath(in, w, sizeof w);
  x_hostpath(w, out, n);
}

/* ---------------------------------------------------------------- heap (exact sizes are kept: the C runtime asks for them) */
typedef struct { uint64_t size, magic; } HHdr;
#define HMAGIC 0x48454150484D4147ull
void *x_alloc(uint64_t size, int zero) {
  HHdr *h = zero ? calloc(1, size + sizeof *h) : malloc(size + sizeof *h);
  if (!h) return 0;
  h->size = size; h->magic = HMAGIC;
  return h + 1;
}
static HHdr *hdr(void *p) { HHdr *h = (HHdr *)p - 1; return h->magic == HMAGIC ? h : 0; }
void x_free(void *p) {
  if (!p) return;
  HHdr *h = hdr(p);
  if (!h) { x_log("HeapFree of a block this heap did not allocate: %p", p); return; }
  h->magic = 0;
  free(h);
}
uint64_t x_size(void *p) { HHdr *h = p ? hdr(p) : 0; return h ? h->size : (uint64_t)-1; }
void *x_realloc(void *p, uint64_t size, int zero, int in_place) {
  if (!p) return x_alloc(size, zero);
  HHdr *h = hdr(p);
  if (!h) return 0;
  uint64_t old = h->size;
  if (in_place) { if (size > old) return 0; h->size = size; return p; }
  h = realloc(h, size + sizeof *h);
  if (!h) return 0;
  h->size = size;
  if (zero && size > old) memset((char *)(h + 1) + old, 0, size - old);
  return h + 1;
}
API(KERNEL32, GetProcessHeap) { RET(0x200); }
API(KERNEL32, HeapCreate) { RET(0x201); }
API(KERNEL32, HeapDestroy) { RET(1); }
API(KERNEL32, HeapValidate) { RET(1); }
API(KERNEL32, HeapSetInformation) { RET(1); }
API(KERNEL32, HeapQueryInformation) { RET(0); }
API(KERNEL32, HeapCompact) { RET(0); }
API(KERNEL32, HeapLock) { RET(1); }
API(KERNEL32, HeapUnlock) { RET(1); }
API(KERNEL32, HeapAlloc) { void *p = x_alloc(A2, (A1 & 8) != 0); if (!p) x_seterr(8); RET(p); }
API(KERNEL32, HeapFree) { x_free(P(A2)); RET(1); }
API(KERNEL32, HeapReAlloc) { void *p = x_realloc(P(A2), A3, (A1 & 8) != 0, (A1 & 0x10) != 0); if (!p) x_seterr(8); RET(p); }
API(KERNEL32, HeapSize) { RET(x_size(P(A2))); }
API(KERNEL32, GlobalAlloc) { RET(x_alloc(A1, (A0 & 0x40) != 0)); }
API(KERNEL32, GlobalFree) { x_free(P(A0)); RET(0); }
API(KERNEL32, GlobalLock) { RET(A0); }
API(KERNEL32, GlobalUnlock) { RET(1); }
API(KERNEL32, GlobalSize) { uint64_t s = x_size(P(A0)); RET(s == (uint64_t)-1 ? 0 : s); }
API(KERNEL32, GlobalHandle) { RET(A0); }
API(KERNEL32, LocalAlloc) { RET(x_alloc(A1, (A0 & 0x40) != 0)); }
API(KERNEL32, LocalFree) { x_free(P(A0)); RET(0); }
API(KERNEL32, LocalReAlloc) { RET(x_realloc(P(A0), A1, (A2 & 0x40) != 0, 0)); }

/* ---------------------------------------------------------------- virtual memory */
typedef struct { uint64_t addr, size; } Region;
static pthread_mutex_t g_vl = PTHREAD_MUTEX_INITIALIZER;
static Region *g_reg; static int g_nreg, g_capreg;
static Region *region_of(uint64_t a) {
  for (int i = 0; i < g_nreg; i++) if (a >= g_reg[i].addr && a < g_reg[i].addr + g_reg[i].size) return &g_reg[i];
  return 0;
}
static void region_add(uint64_t a, uint64_t n) {
  if (g_nreg == g_capreg) { g_capreg = g_capreg ? g_capreg * 2 : 256; g_reg = realloc(g_reg, (size_t)g_capreg * sizeof *g_reg); }
  g_reg[g_nreg].addr = a; g_reg[g_nreg].size = n; g_nreg++;
}
static void *map64k(uint64_t hint, uint64_t n) {            /* Windows allocation bases are multiples of 64 KiB */
  if (hint) {
    void *p = mmap(P(hint), n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | 0x100000 /* FIXED_NOREPLACE */, -1, 0);
    if (p == MAP_FAILED) return 0;
    if ((uint64_t)p != hint) { munmap(p, n); return 0; }
    return p;
  }
  uint64_t big = n + 0x10000;
  char *p = mmap(0, big, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) return 0;
  uint64_t a = ((uint64_t)p + 0xFFFF) & ~0xFFFFull;
  if (a > (uint64_t)p) munmap(p, a - (uint64_t)p);
  if (a + n < (uint64_t)p + big) munmap(P(a + n), (uint64_t)p + big - (a + n));
  return P(a);
}
API(KERNEL32, VirtualAlloc) {
  uint64_t addr = A0, size = A1, type = A2, r = 0;
  pthread_mutex_lock(&g_vl);
  Region *g = addr ? region_of(addr) : 0;
  if (g) r = addr & ~0xFFFull;                               /* commit inside an existing reservation */
  else {
    uint64_t base = addr & ~0xFFFFull, n = (size + (addr - base) + 0xFFFF) & ~0xFFFFull;
    void *p = map64k(base, n);
    if (p) { region_add((uint64_t)p, n); r = addr ? (addr & ~0xFFFull) : (uint64_t)p; }
  }
  pthread_mutex_unlock(&g_vl);
  if (!r) { x_seterr(8); x_log("VirtualAlloc(%#llx, %#llx, %#llx) failed", (unsigned long long)addr, (unsigned long long)size, (unsigned long long)type); }
  RET(r);
}
API(KERNEL32, VirtualFree) {
  uint64_t addr = A0, size = A1, type = A2;
  pthread_mutex_lock(&g_vl);
  if (type & 0x8000) {                                       /* MEM_RELEASE */
    for (int i = 0; i < g_nreg; i++) if (g_reg[i].addr == addr) { munmap(P(addr), g_reg[i].size); g_reg[i] = g_reg[--g_nreg]; break; }
  } else if ((type & 0x4000) && size) {                      /* MEM_DECOMMIT: pages read as zero when committed again */
    long pg = sysconf(_SC_PAGESIZE);
    uint64_t a = (addr + pg - 1) & ~(uint64_t)(pg - 1), e = (addr + size) & ~(uint64_t)(pg - 1);
    if (e > a && region_of(a)) madvise(P(a), e - a, MADV_DONTNEED);
  }
  pthread_mutex_unlock(&g_vl);
  RET(1);
}
API(KERNEL32, VirtualProtect) { if (A3) *(u32u *)P(A3) = 4; RET(1); }
API(KERNEL32, VirtualLock) { RET(1); }
API(KERNEL32, VirtualUnlock) { RET(1); }
API(KERNEL32, VirtualQuery) {
  uint64_t a = A0, base = a & ~0xFFFull, ab = 0, size = 0x1000; uint32_t state = 0x10000, type = 0, prot = 0;
  u64u *m = P(A1);
  if (A2 < 48) RET(0);
  pthread_mutex_lock(&g_vl);
  Region *g = region_of(a);
  if (g) { ab = g->addr; size = g->addr + g->size - base; state = 0x1000; type = 0x20000; prot = 4; }
  pthread_mutex_unlock(&g_vl);
  if (!g) {
    uint64_t sb = LD64(c->gs_base + 8), sl = LD64(c->gs_base + 0x10);
    if (a >= rt_image_base && a < rt_image_base + rt_image_size) { ab = rt_image_base; size = rt_image_base + rt_image_size - base; state = 0x1000; type = 0x1000000; prot = 4; }
    else if (a >= sl && a < sb) { ab = sl; size = sb - base; state = 0x1000; type = 0x20000; prot = 4; }
  }
  m[0] = base; m[1] = ab; m[2] = prot; m[3] = size; m[4] = state | ((uint64_t)prot << 32); m[5] = type;
  RET(48);
}
API(KERNEL32, IsBadReadPtr) { RET(A0 == 0); }
API(KERNEL32, IsBadWritePtr) { RET(A0 == 0); }
API(KERNEL32, FlushInstructionCache) { RET(1); }

/* ---------------------------------------------------------------- modules */
static const char *g_exe_path = "C:\\game\\bin\\win_x64\\eurotrucks2.exe";
void *gl_sym(const char *name) __attribute__((weak));
static const char *const g_sysdll[] = {"kernel32", "kernelbase", "ntdll", "user32", "advapi32", "gdi32", "shell32", "ole32",
                                       "xinput1_4", "xinput1_3", "xinput9_1_0", 0};   /* XInput: win32_ext7.c */
uint64_t x_fake_module(const char *name) {
  const char *b = name;
  for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
  char low[64]; size_t k = 0;
  for (; b[k] && b[k] != '.' && k + 1 < sizeof low; k++) low[k] = (char)tolower((unsigned char)b[k]);
  low[k] = 0;
  { uint64_t lib = rt_module_base(low); if (lib) return lib; }           /* one of the program's own libraries, recompiled */
  for (int i = 0; g_sysdll[i]; i++) if (!strcmp(low, g_sysdll[i])) return 0x6D0D0001ull + (uint64_t)i * 0x10;
  if (!strcmp(low, "opengl32") && gl_sym) return 0x6D0D0F01ull;        /* only when the OpenGL bridge is linked in */
  if (!strcmp(low, "dinput8")) return 0x6D0D0E01ull;                    /* DirectInput: win32_ext5.c */
  return 0;
}
static uint64_t module_handle(const char *name) {
  uint64_t h = x_fake_module(name);
  if (!h) { x_seterr(126); x_log("module not provided: %s", name); }
  return h;
}
API(KERNEL32, GetModuleHandleW) { if (!A0) RET(rt_image_base); RET(module_handle(x_wtmp(A0))); }
API(KERNEL32, GetModuleHandleA) { if (!A0) RET(rt_image_base); RET(module_handle(P(A0))); }
API(KERNEL32, GetModuleHandleExW) {
  uint64_t h = (A0 & 4) ? rt_image_base : (A1 ? module_handle(x_wtmp(A1)) : rt_image_base);   /* 4: FROM_ADDRESS */
  if (A2) *(u64u *)P(A2) = h;
  RET(h != 0);
}
API(KERNEL32, GetModuleHandleExA) {
  uint64_t h = (A0 & 4) ? rt_image_base : (A1 ? module_handle(P(A1)) : rt_image_base);
  if (A2) *(u64u *)P(A2) = h;
  RET(h != 0);
}
API(KERNEL32, LoadLibraryExW) { RET(module_handle(x_wtmp(A0))); }
API(KERNEL32, LoadLibraryW) { RET(module_handle(x_wtmp(A0))); }
API(KERNEL32, LoadLibraryExA) { RET(module_handle(P(A0))); }
API(KERNEL32, LoadLibraryA) { RET(module_handle(P(A0))); }
API(KERNEL32, FreeLibrary) { RET(1); }
API(KERNEL32, DisableThreadLibraryCalls) { RET(1); }
/* every function of this layer by name; addresses in a range of their own for GetProcAddress */
#define X_PROC_BASE 0xF100000000ull
#define X_PROC_MAX 8192
static struct { const char *dll, *name; rt_fn fn; } g_procs[X_PROC_MAX];
static unsigned g_nprocs;
/* ---- which places of the program call OpenGL (RECOMP_GL_MAP=1, test sessions only) ----
 * The program's OpenGL renderer is the set of its functions that call OpenGL. Every call of an OpenGL function is
 * noted here with the address it returns to, which lies inside the calling function of the program. A new place is
 * logged once ("[glmap] site <function> <return address>"); x_glmap_dump() logs how often each was used so far.
 * ci/render_map.py turns the log into the list of functions. */
static struct { const char *name; uint64_t ret; unsigned long calls; int spec; } *g_glm;
enum { GLM_CAP = 1 << 15 };
static unsigned g_glm_n; static int g_glm_on = -1;
static pthread_mutex_t g_glm_lock = PTHREAD_MUTEX_INITIALIZER;
/* Which values the program gives to OpenGL (same switch). For the functions below, each different set of the listed
 * arguments is counted: a digit is the number of an argument (a = 10th), "f2" the float in the third place, "d0" a
 * double, "N8" whether argument 8 is a null pointer, "P" the first values of the array glDrawBuffers gets, "S" the
 * text glShaderSource gets (its size and a hash; with RECOMP_SHADER_DUMP=<folder> the text is also written there, for
 * the test machine to compare with the game's files). Only numbers are logged. */
static const struct { const char *name, *args; } g_glc_spec[] = {
  {"glEnable", "0"}, {"glDisable", "0"}, {"glBindTexture", "0"}, {"glBindBuffer", "0"}, {"glBindFramebuffer", "0"}, {"glDrawBuffer", "0"},
  {"glReadBuffer", "0"}, {"glDrawBuffers", "0P"}, {"glClear", "0"}, {"glFrontFace", "0"}, {"glCullFace", "0"}, {"glDepthFunc", "0"},
  {"glBlendFunc", "01"}, {"glBlendFuncSeparate", "0123"}, {"glStencilFuncSeparate", "013"}, {"glStencilOpSeparate", "0123"}, {"glStencilMask", "0"},
  {"glColorMask", "0123"}, {"glDepthMask", "0"}, {"glPixelStorei", "01"}, {"glTexImage2D", "02567N8"}, {"glCompressedTexImage2D", "02"},
  {"glTexSubImage2D", "067"}, {"glGenerateMipmap", "0"}, {"glRenderbufferStorage", "01"}, {"glFramebufferTexture2D", "0124"},
  {"glFramebufferRenderbuffer", "012"}, {"glCheckFramebufferStatus", "0"}, {"glBlitFramebuffer", "89"}, {"glSamplerParameteri", "12"},
  {"glSamplerParameterf", "1f2"}, {"glBufferStorage", "03N2"}, {"glMapBufferRange", "03"}, {"glUnmapBuffer", "0"}, {"glCopyBufferSubData", "01"},
  {"glVertexAttribFormat", "123"}, {"glVertexAttribIFormat", "12"}, {"glVertexBindingDivisor", "1"}, {"glDrawArrays", "0"},
  {"glDrawElementsBaseVertex", "02"}, {"glDrawElementsInstancedBaseVertex", "02"}, {"glGetIntegerv", "0"}, {"glGetFloatv", "0"},
  {"glGetString", "0"}, {"glGetStringi", "0"}, {"glFenceSync", "01"}, {"glClientWaitSync", "1"}, {"glCreateShader", "0"}, {"glGetShaderiv", "1"},
  {"glGetProgramiv", "1"}, {"glActiveTexture", "0"}, {"glBindSampler", "0"}, {"glUniform1i", "1"}, {"glBindVertexBuffers", "01"},
  {"glPolygonOffsetClamp", "f0f1f2"}, {"glDepthRange", "d0d1"}, {"glInvalidateBufferData", ""}, {"glEnableVertexAttribArray", "0"},
  {"glVertexAttribBinding", "01"}, {"glShaderSource", "S"}, {"glBindFragDataLocation", "1"}, {"glBindRenderbuffer", "0"},
  {"glTexParameteri", "012"}, {"glTexParameterf", "01"}, {"glBindBufferBase", "01"}, {"glBindBufferRange", "01"}, {"glBufferData", "03"},
  {"glGetError", ""},
};
enum { GLC_SPECS = sizeof g_glc_spec / sizeof g_glc_spec[0], GLC_CAP = 1 << 12, GLC_SH = 1 << 12 };
static struct { int spec; uint8_t n; uint32_t v[7]; unsigned long calls; } *g_glc;
static unsigned g_glc_n;
static uint64_t *g_glc_sh; static unsigned g_glc_shn;
static uint64_t glc_arg(CPU *c, int n) { return n == 0 ? A0 : n == 1 ? A1 : n == 2 ? A2 : n == 3 ? A3 : AN(n); }
static void glc_shader(CPU *c, uint32_t *size, uint32_t *hlo) {
  int count = (int)A1; const char **str = (const char **)(uintptr_t)A2; const int32_t *len = (const int32_t *)(uintptr_t)A3;
  uint64_t h = 0xcbf29ce484222325ull; size_t total = 0;
  if (!str || count < 1 || count > 64) { *size = 0; *hlo = 0; return; }
  for (int i = 0; i < count; i++) {
    size_t n = !str[i] ? 0 : (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]);
    for (size_t k = 0; k < n; k++) { h ^= (unsigned char)str[i][k]; h *= 0x100000001b3ull; }
    total += n;
  }
  *size = (uint32_t)total; *hlo = (uint32_t)h;
  if (!g_glc_sh) g_glc_sh = calloc(GLC_SH, sizeof *g_glc_sh);
  if (!g_glc_sh) return;
  for (unsigned i = 0; i < g_glc_shn; i++) if (g_glc_sh[i] == h) return;
  if (g_glc_shn >= GLC_SH) return;
  g_glc_sh[g_glc_shn++] = h;
  fprintf(stderr, "[glmap] shader %016llx %zu bytes in %d pieces\n", (unsigned long long)h, total, count);
  const char *dir = getenv("RECOMP_SHADER_DUMP");
  if (dir && *dir) {
    char p[600];
    mkdir(dir, 0777);
    snprintf(p, sizeof p, "%s/%016llx.glsl", dir, (unsigned long long)h);
    FILE *f = fopen(p, "wb");
    if (f) {
      for (int i = 0; i < count; i++) { size_t n = !str[i] ? 0 : (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]); fwrite(str[i], 1, n, f); }
      fclose(f);
    } else if (g_glc_shn == 1) fprintf(stderr, "[glmap] shader texts cannot be written to %s\n", dir);
  }
}
static void glc_note(CPU *c, int spec) {
  uint32_t v[7]; int n = 0;
  for (const char *a = g_glc_spec[spec].args; *a && n < 7; a++) {
    if (*a >= '0' && *a <= '9') v[n++] = (uint32_t)glc_arg(c, *a - '0');
    else if (*a == 'a') v[n++] = (uint32_t)glc_arg(c, 10);
    else if (*a == 'f') { float f = c->x[a[1] - '0'].f[0]; memcpy(&v[n++], &f, 4); a++; }
    else if (*a == 'd') { float f = (float)c->x[a[1] - '0'].pd[0]; memcpy(&v[n++], &f, 4); a++; }
    else if (*a == 'N') { v[n++] = glc_arg(c, a[1] - '0') == 0; a++; }
    else if (*a == 'P') { const uint32_t *p = (const uint32_t *)(uintptr_t)A1; int k = (int)A0; for (int i = 0; p && i < k && i < 5 && n < 7; i++) v[n++] = p[i]; }
    else if (*a == 'S') { glc_shader(c, &v[0], &v[1]); return; }
  }
  if (!g_glc) g_glc = calloc(GLC_CAP, sizeof *g_glc);
  if (!g_glc) return;
  uint32_t h = (uint32_t)spec * 2654435761u;
  for (int i = 0; i < n; i++) h = (h ^ v[i]) * 16777619u;
  h = (h >> 8) & (GLC_CAP - 1);
  for (unsigned k = 0; k < GLC_CAP; k++, h = (h + 1) & (GLC_CAP - 1)) {
    if (!g_glc[h].calls) {
      if (g_glc_n >= GLC_CAP - 64) return;
      g_glc[h].spec = spec; g_glc[h].n = (uint8_t)n; memcpy(g_glc[h].v, v, sizeof v[0] * (size_t)n); g_glc[h].calls = 1; g_glc_n++;
      return;
    }
    if (g_glc[h].spec == spec && g_glc[h].n == n && !memcmp(g_glc[h].v, v, sizeof v[0] * (size_t)n)) { g_glc[h].calls++; return; }
  }
}
static void glmap_note(CPU *c, const char *name, uint64_t ret) {
  if (g_glm_on < 0) g_glm_on = getenv("RECOMP_GL_MAP") != 0;
  if (!g_glm_on) return;
  pthread_mutex_lock(&g_glm_lock);
  if (!g_glm) g_glm = calloc(GLM_CAP, sizeof *g_glm);
  unsigned h = (unsigned)((ret * 0x9E3779B97F4A7C15ull) >> 40) & (GLM_CAP - 1);
  for (unsigned n = 0; g_glm && n < GLM_CAP; n++, h = (h + 1) & (GLM_CAP - 1)) {
    if (!g_glm[h].name) {
      if (g_glm_n >= GLM_CAP - 64) break;                  /* full: stop taking new places */
      g_glm[h].name = name; g_glm[h].ret = ret; g_glm[h].calls = 1; g_glm_n++;
      g_glm[h].spec = -1;
      for (int i = 0; i < GLC_SPECS; i++) if (!strcmp(g_glc_spec[i].name, name)) { g_glm[h].spec = i; break; }
      fprintf(stderr, "[glmap] site %s %#llx\n", name, (unsigned long long)ret);
      if (g_glm[h].spec >= 0) glc_note(c, g_glm[h].spec);
      break;
    }
    if (g_glm[h].ret == ret && !strcmp(g_glm[h].name, name)) { g_glm[h].calls++; if (g_glm[h].spec >= 0) glc_note(c, g_glm[h].spec); break; }
  }
  pthread_mutex_unlock(&g_glm_lock);
}
int x_glmap_values(const char *function, uint32_t *out, int cap) {
  int n = 0;
  if (g_glm_on <= 0 || !g_glc) return 0;
  pthread_mutex_lock(&g_glm_lock);
  for (unsigned h = 0; h < GLC_CAP && n < cap; h++)
    if (g_glc[h].calls && g_glc[h].n >= 1 && !strcmp(g_glc_spec[g_glc[h].spec].name, function)) out[n++] = g_glc[h].v[0];
  pthread_mutex_unlock(&g_glm_lock);
  return n;
}
void x_glmap_dump(void) {
  if (g_glm_on <= 0 || !g_glm) return;
  pthread_mutex_lock(&g_glm_lock);
  fprintf(stderr, "[glmap] dump begin: %u places\n", g_glm_n);
  for (unsigned h = 0; h < GLM_CAP; h++) if (g_glm[h].name) fprintf(stderr, "[glmap] count %s %#llx %lu\n", g_glm[h].name, (unsigned long long)g_glm[h].ret, g_glm[h].calls);
  for (unsigned h = 0; g_glc && h < GLC_CAP; h++) if (g_glc[h].calls) {
    char line[160]; int o = 0;
    for (int i = 0; i < g_glc[h].n; i++) o += snprintf(line + o, sizeof line - (size_t)o, " %#x", g_glc[h].v[i]);
    line[o] = 0;
    fprintf(stderr, "[glmap] args %s%s x%lu\n", g_glc_spec[g_glc[h].spec].name, line, g_glc[h].calls);
  }
  fprintf(stderr, "[glmap] dump end\n");
  pthread_mutex_unlock(&g_glm_lock);
}
static int proc_call(CPU *c, uint64_t target) {
  uint64_t k = (target - X_PROC_BASE) / 16;
  if (target < X_PROC_BASE || k >= g_nprocs) return 0;
  if (g_glm_on && g_procs[k].dll[0] == 'O' && !strcmp(g_procs[k].dll, "OPENGL32")) glmap_note(c, g_procs[k].name, LD64(c->r[RSP]));
  g_procs[k].fn(c);
  return 1;
}
void x_register(const char *dll, const char *name, rt_fn fn) {
  rt_extra_call = proc_call;
  rt_gl_note = glmap_note;
  if (g_nprocs < X_PROC_MAX) { g_procs[g_nprocs].dll = dll; g_procs[g_nprocs].name = name; g_procs[g_nprocs].fn = fn; g_nprocs++; }
}
uint64_t x_proc_address(const char *name) {
  uint64_t r = rt_import_address(name);
  if (r) return r;
  for (unsigned i = 0; i < g_nprocs; i++) if (!strcmp(g_procs[i].name, name)) return X_PROC_BASE + (uint64_t)i * 16;
  return 0;
}
API(KERNEL32, GetProcAddress) {
  uint64_t r = 0;
  if (A1 >= 0x10000) {
    if (A0 >= 0x100000000ull) r = rt_module_export_at(A0, P(A1));
    if (!r) r = x_proc_address(P(A1));
    if (!r) x_log("GetProcAddress: %s is not provided", (const char *)P(A1));
  }
  if (!r) x_seterr(127);
  RET(r);
}
API(KERNEL32, GetModuleFileNameW) {
  size_t need = x_u2w(g_exe_path, 0, 0);
  if (A2 <= need) { x_u2w(g_exe_path, P(A1), A2); x_seterr(122); RET(A2); }
  x_u2w(g_exe_path, P(A1), A2);
  RET(need);
}
API(KERNEL32, GetModuleFileNameA) {
  size_t need = strlen(g_exe_path);
  if (A2 <= need) { if (A2) { memcpy(P(A1), g_exe_path, A2 - 1); ((char *)P(A1))[A2 - 1] = 0; } x_seterr(122); RET(A2); }
  memcpy(P(A1), g_exe_path, need + 1);
  RET(need);
}

/* ---------------------------------------------------------------- process, environment, system */
API(KERNEL32, GetStartupInfoW) { memset(P(A0), 0, 104); *(u32u *)P(A0) = 104; RET(0); }
API(KERNEL32, GetStartupInfoA) { memset(P(A0), 0, 104); *(u32u *)P(A0) = 104; RET(0); }
static const char *cmdline(void) {               /* "C:\...\program.exe" plus $RECOMP_ARGS */
  static char buf[1200];
  if (!buf[0]) { const char *a = getenv("RECOMP_ARGS"); snprintf(buf, sizeof buf, "\"%s\"%s%s", g_exe_path, a ? " " : "", a ? a : ""); }
  return buf;
}
API(KERNEL32, GetCommandLineW) {
  static wch *w;
  if (!w) { const char *s = cmdline(); size_t n = x_u2w(s, 0, 0); w = malloc((n + 1) * 2); x_u2w(s, w, n + 1); }
  RET(w);
}
API(KERNEL32, GetCommandLineA) { RET(cmdline()); }
API(KERNEL32, GetEnvironmentStringsW) { RET(x_alloc(8, 1)); }
API(KERNEL32, FreeEnvironmentStringsW) { x_free(P(A0)); RET(1); }
API(KERNEL32, GetEnvironmentVariableW) { x_seterr(203); RET(0); }
API(KERNEL32, GetEnvironmentVariableA) { x_seterr(203); RET(0); }
API(KERNEL32, SetEnvironmentVariableW) { RET(1); }
API(KERNEL32, SetEnvironmentVariableA) { RET(1); }
API(KERNEL32, ExpandEnvironmentStringsW) {
  size_t n = x_wlen(P(A0)) + 1;
  if (A2 >= n) memcpy(P(A1), P(A0), n * 2);
  RET(n);
}
API(KERNEL32, GetCurrentProcess) { RET((uint64_t)-1); }
API(KERNEL32, GetCurrentThread) { RET((uint64_t)-2); }
API(KERNEL32, TerminateProcess) { x_log("TerminateProcess(%u)", (unsigned)A1); w32_host_exit((uint32_t)A1); }
API(KERNEL32, GetExitCodeProcess) { *(u32u *)P(A1) = 259; RET(1); }
API(KERNEL32, GetProcessId) { RET((uint32_t)getpid()); }
API(KERNEL32, GetVersion) { RET(0x4A64000Aull); }
static void fill_version(CPU *c, int wide) {
  u32u *v = P(A0);
  uint32_t cb = v[0];
  memset((char *)v + 4, 0, cb > 4 ? cb - 4 : 0);
  v[1] = 10; v[2] = 0; v[3] = 19045; v[4] = 2;
  (void)wide;
}
API(KERNEL32, GetVersionExW) { fill_version(c, 1); RET(1); }
API(KERNEL32, GetVersionExA) { fill_version(c, 0); RET(1); }
API(KERNEL32, VerifyVersionInfoW) { RET(1); }
API(KERNEL32, VerSetConditionMask) { RET(A0 | 1); }
static unsigned ncpu(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n < 1 ? 1 : n > 16 ? 16 : (unsigned)n; }
static void sysinfo(uint64_t p) {
  unsigned char *s = P(p);
  memset(s, 0, 48);
  *(u16u *)(s + 0) = 9; *(u32u *)(s + 4) = 4096;
  *(u64u *)(s + 8) = 0x10000; *(u64u *)(s + 16) = 0x00007FFFFFFEFFFFull;
  *(u64u *)(s + 24) = (1ull << ncpu()) - 1; *(u32u *)(s + 32) = ncpu(); *(u32u *)(s + 36) = 8664;
  *(u32u *)(s + 40) = 0x10000; *(u16u *)(s + 44) = 6; *(u16u *)(s + 46) = 0x3A09;
}
API(KERNEL32, GetSystemInfo) { sysinfo(A0); RET(0); }
API(KERNEL32, GetNativeSystemInfo) { sysinfo(A0); RET(0); }
API(KERNEL32, GlobalMemoryStatusEx) {
  u64u *m = (u64u *)((char *)P(A0) + 8);
  *(u32u *)((char *)P(A0) + 4) = 40;
  m[0] = 8ull << 30; m[1] = 5ull << 30; m[2] = 16ull << 30; m[3] = 12ull << 30; m[4] = 0x7FFFFFFE0000ull; m[5] = 0x7FFF00000000ull; m[6] = 0;
  RET(1);
}
API(KERNEL32, GetProcessAffinityMask) { uint64_t m = (1ull << ncpu()) - 1; if (A1) *(u64u *)P(A1) = m; if (A2) *(u64u *)P(A2) = m; RET(1); }
API(KERNEL32, SetProcessAffinityMask) { RET(1); }
API(KERNEL32, GetLogicalProcessorInformation) {
  uint32_t need = ncpu() * 32, have = *(u32u *)P(A1);
  *(u32u *)P(A1) = need;
  if (!A0 || have < need) { x_seterr(122); RET(0); }
  memset(P(A0), 0, need);
  for (unsigned i = 0; i < ncpu(); i++) *(u64u *)((char *)P(A0) + i * 32) = 1ull << i;   /* one core per logical CPU */
  RET(1);
}
API(KERNEL32, GetPriorityClass) { RET(0x20); }
API(KERNEL32, SetPriorityClass) { RET(1); }
API(KERNEL32, SetProcessWorkingSetSize) { RET(1); }
API(KERNEL32, GetProcessTimes) { if (A1) *(u64u *)P(A1) = 0; if (A2) *(u64u *)P(A2) = 0; if (A3) *(u64u *)P(A3) = 0; if (A4) *(u64u *)P(A4) = 0; RET(1); }
API(KERNEL32, SetErrorMode) { RET(0); }
API(KERNEL32, GetErrorMode) { RET(0); }
API(KERNEL32, SetUnhandledExceptionFilter) { RET(0); }
API(KERNEL32, UnhandledExceptionFilter) { RET(0); }
API(KERNEL32, AddVectoredExceptionHandler) { RET(0x7EC70001); }
API(KERNEL32, RemoveVectoredExceptionHandler) { RET(1); }
API(KERNEL32, RaiseException) {
  rt_fatal("the program raised a Windows exception (code %#x, %u parameters, first %#llx) at %#llx: exception unwinding is not implemented",
           (unsigned)A0, (unsigned)A2, A3 && A2 ? (unsigned long long)LD64(A3) : 0ull, (unsigned long long)LD64(c->r[RSP]));
}
API(KERNEL32, RtlCaptureContext) { memset(P(A0), 0, 1232); RET(0); }
API(KERNEL32, RtlLookupFunctionEntry) { RET(0); }
API(KERNEL32, RtlVirtualUnwind) { RET(0); }
API(KERNEL32, RtlUnwindEx) { rt_fatal("RtlUnwindEx: exception unwinding is not implemented (called from %#llx)", (unsigned long long)LD64(c->r[RSP])); }
API(KERNEL32, RtlUnwind) { rt_fatal("RtlUnwind: exception unwinding is not implemented"); }
API(KERNEL32, RtlPcToFileHeader) {
  uint64_t b = (A0 >= rt_image_base && A0 < rt_image_base + rt_image_size) ? rt_image_base : 0;
  if (A1) *(u64u *)P(A1) = b;
  RET(b);
}
API(KERNEL32, EncodePointer) { RET(A0); }
API(KERNEL32, DecodePointer) { RET(A0); }
API(KERNEL32, DebugBreak) { rt_fatal("DebugBreak called from %#llx", (unsigned long long)LD64(c->r[RSP])); }
API(KERNEL32, OutputDebugStringA) { fprintf(stderr, "[debug-string] %s\n", (const char *)P(A0)); RET(0); }
API(KERNEL32, OutputDebugStringW) { fprintf(stderr, "[debug-string] %s\n", x_wtmp(A0)); RET(0); }
API(KERNEL32, GetSystemDirectoryW) { RET(x_u2w("C:\\Windows\\system32", P(A0), A1)); }
API(KERNEL32, GetSystemDirectoryA) { snprintf(P(A0), A1, "C:\\Windows\\system32"); RET(19); }
API(KERNEL32, GetWindowsDirectoryW) { RET(x_u2w("C:\\Windows", P(A0), A1)); }
API(KERNEL32, GetWindowsDirectoryA) { snprintf(P(A0), A1, "C:\\Windows"); RET(10); }
API(KERNEL32, GetTempPathW) { RET(x_u2w("C:\\temp\\", P(A1), A0)); }
API(KERNEL32, GetTempPathA) { snprintf(P(A1), A0, "C:\\temp\\"); RET(8); }
API(KERNEL32, GetComputerNameW) { x_u2w("RECOMP", P(A0), *(u32u *)P(A1)); *(u32u *)P(A1) = 6; RET(1); }
API(KERNEL32, GetComputerNameA) { snprintf(P(A0), *(u32u *)P(A1), "RECOMP"); *(u32u *)P(A1) = 6; RET(1); }
API(KERNEL32, MulDiv) { int64_t a = (int32_t)A0, b = (int32_t)A1, d = (int32_t)A2; if (!d) RET((uint32_t)-1); int64_t p = a * b; RET((uint32_t)(int32_t)((p + ((p < 0) != (d < 0) ? -d / 2 : d / 2)) / d)); }
API(KERNEL32, Beep) { RET(1); }
API(KERNEL32, GetNumaHighestNodeNumber) { *(u32u *)P(A0) = 0; RET(1); }
API(KERNEL32, IsWow64Process) { *(u32u *)P(A1) = 0; RET(1); }
API(KERNEL32, GetSystemFirmwareTable) { RET(0); }
API(KERNEL32, SetConsoleCtrlHandler) { RET(1); }
API(KERNEL32, GetConsoleMode) { x_seterr(6); RET(0); }
API(KERNEL32, SetConsoleMode) { RET(0); }
API(KERNEL32, GetConsoleCP) { RET(0); }
API(KERNEL32, GetConsoleOutputCP) { RET(0); }
API(KERNEL32, GetConsoleWindow) { RET(0); }
API(KERNEL32, AllocConsole) { RET(0); }
API(KERNEL32, FreeConsole) { RET(1); }
API(KERNEL32, SetStdHandle) { RET(1); }
API(KERNEL32, WriteConsoleW) {
  char b[2048]; size_t n = x_w2u(P(A1), (long)(uint32_t)A2, b, sizeof b);
  w32_host_output(b, n);
  if (A3) *(u32u *)P(A3) = (uint32_t)A2;
  RET(1);
}
API(KERNEL32, WriteConsoleA) { w32_host_output(P(A1), (uint32_t)A2); if (A3) *(u32u *)P(A3) = (uint32_t)A2; RET(1); }

/* ---------------------------------------------------------------- time */
static uint64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
API(KERNEL32, GetTickCount64) { RET(rt_guest_ns() / 1000000ull); }
API(WINMM, timeGetTime) { RET((uint32_t)(rt_guest_ns() / 1000000ull)); }
API(WINMM, timeBeginPeriod) { RET(0); }
API(WINMM, timeEndPeriod) { RET(0); }
static void systime(uint64_t p, int local) {
  struct timespec ts; struct tm tm; (void)local;
  clock_gettime(CLOCK_REALTIME, &ts);
  gmtime_r(&ts.tv_sec, &tm);
  u16u *s = P(p);
  s[0] = (uint16_t)(tm.tm_year + 1900); s[1] = (uint16_t)(tm.tm_mon + 1); s[2] = (uint16_t)tm.tm_wday; s[3] = (uint16_t)tm.tm_mday;
  s[4] = (uint16_t)tm.tm_hour; s[5] = (uint16_t)tm.tm_min; s[6] = (uint16_t)tm.tm_sec; s[7] = (uint16_t)(ts.tv_nsec / 1000000);
}
API(KERNEL32, GetSystemTime) { systime(A0, 0); RET(0); }
API(KERNEL32, GetLocalTime) { systime(A0, 1); RET(0); }
API(KERNEL32, SystemTimeToFileTime) {
  u16u *s = P(A0); struct tm tm = {0};
  tm.tm_year = s[0] - 1900; tm.tm_mon = s[1] - 1; tm.tm_mday = s[3]; tm.tm_hour = s[4]; tm.tm_min = s[5]; tm.tm_sec = s[6];
  *(u64u *)P(A1) = x_unix_to_filetime(timegm(&tm), (long)s[7] * 1000000);
  RET(1);
}
API(KERNEL32, FileTimeToSystemTime) {
  uint64_t ft = *(u64u *)P(A0); time_t t = (time_t)(ft / 10000000ull - 11644473600ull); struct tm tm;
  gmtime_r(&t, &tm);
  u16u *s = P(A1);
  s[0] = (uint16_t)(tm.tm_year + 1900); s[1] = (uint16_t)(tm.tm_mon + 1); s[2] = (uint16_t)tm.tm_wday; s[3] = (uint16_t)tm.tm_mday;
  s[4] = (uint16_t)tm.tm_hour; s[5] = (uint16_t)tm.tm_min; s[6] = (uint16_t)tm.tm_sec; s[7] = (uint16_t)(ft % 10000000ull / 10000);
  RET(1);
}
API(KERNEL32, FileTimeToLocalFileTime) { *(u64u *)P(A1) = *(u64u *)P(A0); RET(1); }
API(KERNEL32, LocalFileTimeToFileTime) { *(u64u *)P(A1) = *(u64u *)P(A0); RET(1); }
API(KERNEL32, SystemTimeToTzSpecificLocalTime) { memcpy(P(A2), P(A1), 16); RET(1); }
API(KERNEL32, GetTimeZoneInformation) { memset(P(A0), 0, 172); RET(0); }
API(KERNEL32, GetDynamicTimeZoneInformation) { memset(P(A0), 0, 432); RET(0); }
API(KERNEL32, GetSystemTimePreciseAsFileTime) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); *(u64u *)P(A0) = x_unix_to_filetime(ts.tv_sec, ts.tv_nsec); RET(0); }
API(KERNEL32, SleepEx) { usleep((useconds_t)((uint32_t)A0 * 1000u)); RET(0); }
API(KERNEL32, SwitchToThread) { sched_yield(); RET(1); }
API(KERNEL32, QueryUnbiasedInterruptTime) { *(u64u *)P(A0) = rt_guest_ns() / 100; RET(1); }

/* ---------------------------------------------------------------- critical sections, SRW locks, condition variables, once */
API(KERNEL32, InitializeCriticalSectionAndSpinCount) { w32_InitializeCriticalSection(A0); RET(1); }
API(KERNEL32, InitializeCriticalSectionEx) { w32_InitializeCriticalSection(A0); RET(1); }
API(KERNEL32, SetCriticalSectionSpinCount) { RET(0); }
API(KERNEL32, TryEnterCriticalSection) { pthread_mutex_t *m; memcpy(&m, P(A0), sizeof m); RET(pthread_mutex_trylock(m) == 0); }
static void futex_wait(void *addr, uint32_t val, int64_t ms) {
  struct timespec ts, *t = 0;
  if (ms >= 0) { ts.tv_sec = ms / 1000; ts.tv_nsec = (long)(ms % 1000) * 1000000; t = &ts; }
  syscall(SYS_futex, addr, FUTEX_WAIT, val, t, 0, 0);
}
static void futex_wake(void *addr, int n) { syscall(SYS_futex, addr, FUTEX_WAKE, n, 0, 0, 0); }
/* SRW lock word: bit 0 = held exclusively, the rest = 2 * number of readers */
static void srw_lock_ex(uint32_t *w) { for (;;) { uint32_t z = 0; if (__atomic_compare_exchange_n(w, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return; futex_wait(w, z, 2); } }
static void srw_unlock_ex(uint32_t *w) { __atomic_store_n(w, 0, __ATOMIC_RELEASE); futex_wake(w, 0x7FFFFFFF); }
static void srw_lock_sh(uint32_t *w) { for (;;) { uint32_t v = __atomic_load_n(w, __ATOMIC_RELAXED); if (!(v & 1)) { if (__atomic_compare_exchange_n(w, &v, v + 2, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return; } else futex_wait(w, v, 2); } }
static void srw_unlock_sh(uint32_t *w) { if (__atomic_sub_fetch(w, 2, __ATOMIC_RELEASE) == 0) futex_wake(w, 0x7FFFFFFF); }
API(KERNEL32, InitializeSRWLock) { *(u64u *)P(A0) = 0; RET(0); }
API(KERNEL32, AcquireSRWLockExclusive) { srw_lock_ex(P(A0)); RET(0); }
API(KERNEL32, ReleaseSRWLockExclusive) { srw_unlock_ex(P(A0)); RET(0); }
API(KERNEL32, AcquireSRWLockShared) { srw_lock_sh(P(A0)); RET(0); }
API(KERNEL32, ReleaseSRWLockShared) { srw_unlock_sh(P(A0)); RET(0); }
API(KERNEL32, TryAcquireSRWLockExclusive) { uint32_t z = 0; RET(__atomic_compare_exchange_n((uint32_t *)P(A0), &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)); }
API(KERNEL32, TryAcquireSRWLockShared) { uint32_t *w = P(A0), v = __atomic_load_n(w, __ATOMIC_RELAXED); RET(!(v & 1) && __atomic_compare_exchange_n(w, &v, v + 2, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)); }
/* condition variable word: a counter of wake-ups */
API(KERNEL32, InitializeConditionVariable) { *(u64u *)P(A0) = 0; RET(0); }
API(KERNEL32, WakeConditionVariable) { __atomic_add_fetch((uint32_t *)P(A0), 1, __ATOMIC_RELEASE); futex_wake(P(A0), 1); RET(0); }
API(KERNEL32, WakeAllConditionVariable) { __atomic_add_fetch((uint32_t *)P(A0), 1, __ATOMIC_RELEASE); futex_wake(P(A0), 0x7FFFFFFF); RET(0); }
API(KERNEL32, SleepConditionVariableCS) {
  uint32_t *cv = P(A0), seq = __atomic_load_n(cv, __ATOMIC_ACQUIRE), ms = (uint32_t)A2;
  w32_LeaveCriticalSection(A1);
  uint64_t t0 = mono_ns();
  futex_wait(cv, seq, ms == 0xFFFFFFFFu ? -1 : (int64_t)ms);
  int timed_out = ms != 0xFFFFFFFFu && __atomic_load_n(cv, __ATOMIC_ACQUIRE) == seq && (mono_ns() - t0) / 1000000ull >= ms;
  w32_EnterCriticalSection(A1);
  if (timed_out) x_seterr(1460);
  RET(!timed_out);
}
API(KERNEL32, SleepConditionVariableSRW) {
  uint32_t *cv = P(A0), seq = __atomic_load_n(cv, __ATOMIC_ACQUIRE), ms = (uint32_t)A2;
  int shared = (A3 & 1) != 0;
  if (shared) srw_unlock_sh(P(A1)); else srw_unlock_ex(P(A1));
  uint64_t t0 = mono_ns();
  futex_wait(cv, seq, ms == 0xFFFFFFFFu ? -1 : (int64_t)ms);
  int timed_out = ms != 0xFFFFFFFFu && __atomic_load_n(cv, __ATOMIC_ACQUIRE) == seq && (mono_ns() - t0) / 1000000ull >= ms;
  if (shared) srw_lock_sh(P(A1)); else srw_lock_ex(P(A1));
  if (timed_out) x_seterr(1460);
  RET(!timed_out);
}
/* one-time initialisation word: 0 new, 1 running, 2 done */
API(KERNEL32, InitOnceExecuteOnce) {
  uint32_t *w = P(A0);
  uint64_t once = A0, fn = A1, param = A2, ctx = A3;
  for (;;) {
    uint32_t v = __atomic_load_n(w, __ATOMIC_ACQUIRE);
    if (v == 2) RET(1);
    uint32_t z = 0;
    if (v == 0 && __atomic_compare_exchange_n(w, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
    futex_wait(w, 1, 5);
  }
  uint64_t ok = w32_host_call(fn, once, param, ctx, 0) & 0xFFFFFFFFu;
  __atomic_store_n(w, ok ? 2 : 0, __ATOMIC_RELEASE);
  futex_wake(w, 0x7FFFFFFF);
  RET(ok != 0);
}
/* interlocked singly linked lists: [0] depth, [8] first entry; an entry's first field is the next pointer */
static pthread_mutex_t g_sl = PTHREAD_MUTEX_INITIALIZER;
API(KERNEL32, InitializeSListHead) { memset(P(A0), 0, 16); RET(0); }
API(KERNEL32, InterlockedPushEntrySList) {
  u64u *h = P(A0);
  pthread_mutex_lock(&g_sl);
  uint64_t prev = h[1];
  *(u64u *)P(A1) = prev; h[1] = A1; h[0]++;
  pthread_mutex_unlock(&g_sl);
  RET(prev);
}
API(KERNEL32, InterlockedPopEntrySList) {
  u64u *h = P(A0);
  pthread_mutex_lock(&g_sl);
  uint64_t e = h[1];
  if (e) { h[1] = *(u64u *)P(e); h[0]--; }
  pthread_mutex_unlock(&g_sl);
  RET(e);
}
API(KERNEL32, InterlockedFlushSList) {
  u64u *h = P(A0);
  pthread_mutex_lock(&g_sl);
  uint64_t e = h[1];
  h[1] = 0; h[0] = 0;
  pthread_mutex_unlock(&g_sl);
  RET(e);
}
API(KERNEL32, QueryDepthSList) { RET((uint16_t)*(u64u *)P(A0)); }
/* fiber-local storage, used by the C runtime as thread-local storage */
#define FLS_SLOTS 128
static uint8_t g_fls_used[FLS_SLOTS];
static __thread uint64_t t_fls[FLS_SLOTS];
API(KERNEL32, FlsAlloc) {
  uint64_t r = 0xFFFFFFFFu;
  pthread_mutex_lock(&g_sl);
  for (int i = 1; i < FLS_SLOTS; i++) if (!g_fls_used[i]) { g_fls_used[i] = 1; r = (uint64_t)i; break; }
  pthread_mutex_unlock(&g_sl);
  RET(r);
}
API(KERNEL32, FlsGetValue) { x_seterr(0); RET(A0 < FLS_SLOTS ? t_fls[A0] : 0); }
API(KERNEL32, FlsSetValue) { if (A0 >= FLS_SLOTS) RET(0); t_fls[A0] = A1; RET(1); }
API(KERNEL32, FlsFree) { if (A0 < FLS_SLOTS) g_fls_used[A0] = 0; RET(1); }

/* ---------------------------------------------------------------- kernel objects */
enum { K_EVENT = 1, K_MUTEX, K_SEM, K_THREAD, K_FILE, K_FIND, K_MAPPING, K_PORT };
#define XMAGIC 0x584F424Au
typedef struct XObj {
  uint32_t magic; int kind, refs; uint64_t h;  /* h: the handle value programs see */
  int manual, signaled;                       /* event */
  pthread_t owner; int count;                 /* mutex */
  long sem, sem_max;                          /* semaphore */
  uint64_t fn, arg; uint32_t code, tid; int done, suspended;   /* thread */
  int fd; char *path;                         /* file */
  const XEmbed *emb; uint64_t pos;           /* file kept inside another file (win32_ext8.c): which one, and this handle's position in it */
  DIR *dir; char mask[300], dirpath[1100];    /* find */
  uint64_t map_size;                          /* mapping */
  struct XObj *port; uint64_t key;            /* file bound to a completion port */
  struct Pkt *q_head, *q_tail; int closed;    /* completion port */
} XObj;
typedef struct Pkt { struct Pkt *next; uint32_t bytes; uint64_t key, ovl; } Pkt;
static pthread_mutex_t g_ol = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_oc = PTHREAD_COND_INITIALIZER;
/* Handles are small numbers, as on Windows (programs keep them in 32 bits and compare them). */
#define H_BASE 0x1000ull                     /* below it: the heap, console and other fixed handles */
#define H_MAX 15000
static XObj *g_handles[H_MAX];
static pthread_mutex_t g_hl = PTHREAD_MUTEX_INITIALIZER;
static XObj *obj(uint64_t h) {
  if (h < H_BASE || (h & 3) || (h - H_BASE) / 4 >= H_MAX) return 0;
  XObj *o = g_handles[(h - H_BASE) / 4];
  return o && o->magic == XMAGIC ? o : 0;
}
static XObj *obj_new(int kind) {
  static unsigned next;
  XObj *o = calloc(1, sizeof *o);
  o->magic = XMAGIC; o->kind = kind; o->refs = 1; o->fd = -1;
  pthread_mutex_lock(&g_hl);
  for (unsigned n = 0; n < H_MAX; n++) {
    unsigned i = (next + n) % H_MAX;
    if (!g_handles[i]) { g_handles[i] = o; o->h = H_BASE + 4ull * i; next = i + 1; break; }
  }
  pthread_mutex_unlock(&g_hl);
  if (!o->h) rt_fatal("out of handles");
  return o;
}
static void obj_free(XObj *o) {
  pthread_mutex_lock(&g_hl);
  g_handles[(o->h - H_BASE) / 4] = 0;
  pthread_mutex_unlock(&g_hl);
  o->magic = 0;
  free(o);
}
/* with g_ol held: is the object signaled? take=1 also consumes the signal as a successful wait does */
static int obj_ready(XObj *o, int take) {
  switch (o->kind) {
    case K_EVENT: if (!o->signaled) return 0; if (take && !o->manual) o->signaled = 0; return 1;
    case K_MUTEX:
      if (o->count && !pthread_equal(o->owner, pthread_self())) return 0;
      if (take) { o->owner = pthread_self(); o->count++; }
      return 1;
    case K_SEM: if (o->sem <= 0) return 0; if (take) o->sem--; return 1;
    case K_THREAD: return o->done;
    default: return 1;
  }
}
static uint32_t wait_many(XObj **os, unsigned n, int all, uint32_t ms) {
  struct timespec dl;
  clock_gettime(CLOCK_REALTIME, &dl);
  dl.tv_sec += ms / 1000; dl.tv_nsec += (long)(ms % 1000) * 1000000;
  if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
  uint32_t r = 0x102;
  pthread_mutex_lock(&g_ol);
  for (;;) {
    if (all) {
      unsigned k = 0;
      while (k < n && obj_ready(os[k], 0)) k++;
      if (k == n) { for (k = 0; k < n; k++) obj_ready(os[k], 1); r = 0; break; }
    } else {
      unsigned k = 0;
      while (k < n && !obj_ready(os[k], 1)) k++;
      if (k < n) { r = k; break; }
    }
    if (ms == 0) break;
    if (ms == 0xFFFFFFFFu) pthread_cond_wait(&g_oc, &g_ol);
    else if (pthread_cond_timedwait(&g_oc, &g_ol, &dl) == ETIMEDOUT) { ms = 0; }
  }
  pthread_mutex_unlock(&g_ol);
  return r;
}
API(KERNEL32, WaitForSingleObject) {
  XObj *o = obj(A0);
  if (!o) { usleep((useconds_t)(((uint32_t)A1 > 1000 ? 1000 : (uint32_t)A1) * 1000u)); RET(0x102); }
  RET(wait_many(&o, 1, 0, (uint32_t)A1));
}
API(KERNEL32, WaitForSingleObjectEx) {
  XObj *o = obj(A0);
  if (!o) RET(0xFFFFFFFFu);
  RET(wait_many(&o, 1, 0, (uint32_t)A1));
}
static uint32_t wait_multi(uint64_t n, uint64_t hs, uint64_t all, uint64_t ms) {
  XObj *os[64];
  if (n > 64) return 0xFFFFFFFFu;
  for (unsigned i = 0; i < n; i++) { os[i] = obj(((u64u *)P(hs))[i]); if (!os[i]) return 0xFFFFFFFFu; }
  return wait_many(os, (unsigned)n, all != 0, (uint32_t)ms);
}
API(KERNEL32, WaitForMultipleObjects) { RET(wait_multi(A0, A1, A2, A3)); }
API(KERNEL32, WaitForMultipleObjectsEx) { RET(wait_multi(A0, A1, A2, A3)); }
API(USER32, MsgWaitForMultipleObjects) { if (!A0) { usleep(1000); RET(0); } RET(wait_multi(A0, A1, A2, A3)); }
static uint64_t new_event(uint64_t manual, uint64_t initial) { XObj *o = obj_new(K_EVENT); o->manual = manual != 0; o->signaled = initial != 0; return o->h; }
API(KERNEL32, CreateEventW) { RET(new_event(A1, A2)); }
API(KERNEL32, CreateEventA) { RET(new_event(A1, A2)); }
API(KERNEL32, CreateEventExW) { RET(new_event(A2 & 1, A2 & 2)); }
static void port_post(XObj *p, uint32_t bytes, uint64_t key, uint64_t ovl);
static void set_event(uint64_t h, int v) {
  XObj *o = obj(h);
  if (!o) return;
  pthread_mutex_lock(&g_ol);
  o->signaled = v;
  if (v) pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
}
API(KERNEL32, SetEvent) { set_event(A0, 1); RET(1); }
API(KERNEL32, ResetEvent) { set_event(A0, 0); RET(1); }
API(KERNEL32, PulseEvent) { set_event(A0, 1); set_event(A0, 0); RET(1); }
static uint64_t new_mutex(uint64_t owned) { XObj *o = obj_new(K_MUTEX); if (owned) { o->owner = pthread_self(); o->count = 1; } return o->h; }
API(KERNEL32, CreateMutexW) { x_seterr(0); RET(new_mutex(A1)); }
API(KERNEL32, CreateMutexA) { x_seterr(0); RET(new_mutex(A1)); }
API(KERNEL32, OpenMutexW) { x_seterr(2); RET(0); }
API(KERNEL32, ReleaseMutex) {
  XObj *o = obj(A0);
  if (!o) RET(0);
  pthread_mutex_lock(&g_ol);
  if (o->count > 0) o->count--;
  pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
  RET(1);
}
static uint64_t new_sem(uint64_t initial, uint64_t max) { XObj *o = obj_new(K_SEM); o->sem = (long)(int32_t)initial; o->sem_max = (long)(int32_t)max; return o->h; }
API(KERNEL32, CreateSemaphoreW) { RET(new_sem(A1, A2)); }
API(KERNEL32, CreateSemaphoreA) { RET(new_sem(A1, A2)); }
API(KERNEL32, CreateSemaphoreExW) { RET(new_sem(A1, A2)); }
API(KERNEL32, ReleaseSemaphore) {
  XObj *o = obj(A0);
  if (!o) RET(0);
  pthread_mutex_lock(&g_ol);
  if (A2) *(u32u *)P(A2) = (uint32_t)o->sem;
  o->sem += (long)(int32_t)A1;
  pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
  RET(1);
}

/* ---------------------------------------------------------------- threads */
static __thread XObj *t_self;
static void thread_finish(XObj *t, uint32_t code) {
  pthread_mutex_lock(&g_ol);
  t->code = code; t->done = 1;
  pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
}
static void *xthread_main(void *p) {
  XObj *t = p;
  t_self = t;
  pthread_mutex_lock(&g_ol);
  while (t->suspended) pthread_cond_wait(&g_oc, &g_ol);
  pthread_mutex_unlock(&g_ol);
  w32_host_thread_begin();
  uint32_t code = (uint32_t)w32_host_call(t->fn, t->arg, 0, 0, 0);
  w32_host_thread_end();
  thread_finish(t, code);
  return 0;
}
API(KERNEL32, CreateThread) {
  XObj *t = obj_new(K_THREAD);
  t->fn = A2; t->arg = A3; t->suspended = (A4 & 4) != 0;
  t->refs = 2;                                              /* the handle and the running thread */
  pthread_attr_t at; pthread_t th;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 64u << 20);                /* guest call depth maps to host call depth */
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  uint64_t tidp = A5;
  int rc = pthread_create(&th, &at, xthread_main, t);
  pthread_attr_destroy(&at);
  if (rc) { free(t); x_seterr(8); x_log("CreateThread failed: %d", rc); RET(0); }
  t->tid = (uint32_t)((uintptr_t)th & 0x7FFFFFF);
  if (tidp) *(u32u *)P(tidp) = t->tid;
  RET(t->h);
}
API(KERNEL32, ResumeThread) {
  XObj *o = obj(A0);
  if (!o || o->kind != K_THREAD) RET(0xFFFFFFFFu);
  pthread_mutex_lock(&g_ol);
  int was = o->suspended; o->suspended = 0;
  pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
  RET(was);
}
API(KERNEL32, SuspendThread) { x_log("SuspendThread is not supported"); RET(0xFFFFFFFFu); }
API(KERNEL32, ExitThread) {
  if (!t_self) { x_log("ExitThread on the main thread: ending the process"); w32_host_exit((uint32_t)A0); }
  w32_host_thread_end();
  thread_finish(t_self, (uint32_t)A0);
  pthread_exit(0);
}
API(KERNEL32, GetExitCodeThread) { XObj *o = obj(A0); if (!o) RET(0); *(u32u *)P(A1) = o->done ? o->code : 259; RET(1); }
API(KERNEL32, GetThreadId) { XObj *o = obj(A0); RET(o ? o->tid : w32_GetCurrentThreadId()); }
API(KERNEL32, SetThreadPriority) { RET(1); }
API(KERNEL32, GetThreadPriority) { RET(0); }
API(KERNEL32, SetThreadPriorityBoost) { RET(1); }
API(KERNEL32, SetThreadAffinityMask) { RET((1ull << ncpu()) - 1); }
API(KERNEL32, SetThreadIdealProcessor) { RET(0); }
API(KERNEL32, SetThreadStackGuarantee) { RET(1); }
API(KERNEL32, SetThreadExecutionState) { RET(0x80000000u); }
API(KERNEL32, SetThreadDescription) { RET(0); }
API(KERNEL32, GetThreadTimes) { RET(0); }
API(KERNEL32, OpenThread) { RET(0); }
API(KERNEL32, DuplicateHandle) {
  XObj *o = obj(A1);
  if (o) { pthread_mutex_lock(&g_ol); o->refs++; pthread_mutex_unlock(&g_ol); }
  if (A3) *(u64u *)P(A3) = A1;
  RET(1);
}
API(KERNEL32, CloseHandle) {
  XObj *o = obj(A0);
  if (!o) { RET(1); }
  pthread_mutex_lock(&g_ol);
  int left = --o->refs;
  pthread_mutex_unlock(&g_ol);
  if (left > 0 || o->kind == K_THREAD) RET(1);               /* thread records stay: they are small and still referenced by the thread */
  if (o->kind == K_PORT) { pthread_mutex_lock(&g_ol); o->closed = 1; pthread_cond_broadcast(&g_oc); pthread_mutex_unlock(&g_ol); RET(1); }   /* kept: threads may still wait on it */
  if (o->kind == K_FILE) x_vlog("CloseHandle %s", o->path ? o->path : "(file)");
  if (o->fd >= 0) close(o->fd);
  if (o->dir) closedir(o->dir);
  free(o->path);
  obj_free(o);
  RET(1);
}

/* ---------------------------------------------------------------- I/O completion ports
 * File I/O itself is done at once; a file bound to a port reports each finished operation
 * through the port's queue, which is what the program's I/O threads wait on. */
static void port_post(XObj *p, uint32_t bytes, uint64_t key, uint64_t ovl) {
  Pkt *k = malloc(sizeof *k);
  k->next = 0; k->bytes = bytes; k->key = key; k->ovl = ovl;
  pthread_mutex_lock(&g_ol);
  if (p->q_tail) p->q_tail->next = k; else p->q_head = k;
  p->q_tail = k;
  pthread_cond_broadcast(&g_oc);
  pthread_mutex_unlock(&g_ol);
}
static void deadline_after(struct timespec *ts, uint64_t ms) {
  clock_gettime(CLOCK_REALTIME, ts);
  ts->tv_sec += (time_t)(ms / 1000); ts->tv_nsec += (long)(ms % 1000) * 1000000L;
  if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}
API(KERNEL32, CreateIoCompletionPort) {
  XObj *p = obj(A1);
  if (!p) p = obj_new(K_PORT);
  XObj *f = A0 != INVALID_HANDLE ? obj(A0) : 0;
  if (f) { f->port = p; f->key = A2; }
  x_vlog("CreateIoCompletionPort %s", f ? (f->path ? f->path : "(file)") : "(new port)");
  RET(p->h);
}
API(KERNEL32, PostQueuedCompletionStatus) {
  XObj *p = obj(A0);
  if (!p || p->kind != K_PORT) { x_seterr(6); RET(0); }
  port_post(p, (uint32_t)A1, A2, A3);
  RET(1);
}
API(KERNEL32, GetQueuedCompletionStatus) {
  XObj *p = obj(A0);
  *(u64u *)P(A3) = 0;
  if (!p || p->kind != K_PORT) { x_seterr(6); RET(0); }
  struct timespec ts;
  uint32_t ms = (uint32_t)A4;
  if (ms != 0xFFFFFFFFu) deadline_after(&ts, ms);
  pthread_mutex_lock(&g_ol);
  while (!p->q_head && !p->closed) {
    if (ms == 0xFFFFFFFFu) pthread_cond_wait(&g_oc, &g_ol);
    else if (pthread_cond_timedwait(&g_oc, &g_ol, &ts)) break;
  }
  Pkt *k = p->q_head;
  if (k) { p->q_head = k->next; if (!p->q_head) p->q_tail = 0; }
  int closed = p->closed;
  pthread_mutex_unlock(&g_ol);
  if (!k) { x_seterr(closed ? 735 : 258); RET(0); }
  x_vlog("GetQueuedCompletionStatus -> %u bytes, key %#llx", k->bytes, (unsigned long long)k->key);
  *(u32u *)P(A1) = k->bytes; *(u64u *)P(A2) = k->key; *(u64u *)P(A3) = k->ovl;
  free(k);
  RET(1);
}
API(KERNEL32, CancelIoEx) { x_seterr(1168); RET(0); }

/* ---------------------------------------------------------------- files */
static uint32_t errno_to_win(int e) {
  switch (e) { case ENOENT: return 2; case ENOTDIR: return 3; case EACCES: case EPERM: case EISDIR: return 5; case EEXIST: return 80; case ENOSPC: return 112; case EMFILE: return 4; }
  return 31;
}
static uint64_t create_file(const char *name, uint64_t access, uint64_t disp) {
  if (!strcasecmp(name, "CONOUT$") || !strcasecmp(name, "CON")) return 0x102;
  if (!strcasecmp(name, "CONIN$")) return 0x101;
  char win[1400], host[1800];
  x_winpath(name, win, sizeof win);
  x_hostpath(win, host, sizeof host);
  int fl = (access & 0x40000000u) ? ((access & 0x80000000u) ? O_RDWR : O_WRONLY) : O_RDONLY;
  if (access & 0x10000000u) fl = O_RDWR;                     /* GENERIC_ALL */
  if (!strcasecmp(name, "NUL")) snprintf(host, sizeof host, "/dev/null");
  struct stat st;
  int existed = stat(host, &st) == 0;
  switch (disp) { case 1: fl |= O_CREAT | O_EXCL; break; case 2: fl |= O_CREAT | O_TRUNC; break; case 4: fl |= O_CREAT; break; case 5: fl |= O_TRUNC; break; }
  if (existed && S_ISDIR(st.st_mode)) fl = O_RDONLY;
  const XEmbed *emb = existed && S_ISREG(st.st_mode) ? x_embed_find((uint64_t)st.st_dev, (uint64_t)st.st_ino) : 0;
  if (emb) {
    /* the file on disk only stands for a file kept inside the package: read-only, and the bytes come from there */
    if ((fl & O_ACCMODE) != O_RDONLY || disp == 1 || disp == 2 || disp == 5) { x_seterr(5); x_log("CreateFile %s (access %#x, disposition %u) -> refused, the file is inside the package and read-only", win, (unsigned)access, (unsigned)disp); return INVALID_HANDLE; }
    int bfd = open(emb->box, O_RDONLY | O_CLOEXEC);
    if (bfd < 0) { int e = errno; x_seterr(errno_to_win(e)); x_log("CreateFile %s -> the package %s could not be opened (%s)", win, emb->box, strerror(e)); return INVALID_HANDLE; }
    x_seterr(disp == 4 ? 183 : 0);
    XObj *o = obj_new(K_FILE);
    o->fd = bfd; o->path = strdup(host); o->emb = emb; o->pos = 0;
    x_log("CreateFile %s -> ok (read, %llu bytes inside the package, %d piece%s, first at offset %llu)", win, (unsigned long long)emb->size, emb->n, emb->n == 1 ? "" : "s", (unsigned long long)(emb->n ? emb->ext[0].off : 0));
    return o->h;
  }
  int fd = open(host, fl | O_CLOEXEC, 0644);
  if (fd < 0) { int e = errno; x_seterr(errno_to_win(e)); x_log("CreateFile %s (access %#x, disposition %u) -> not opened (%s)", win, (unsigned)access, (unsigned)disp, strerror(e)); return INVALID_HANDLE; }
  x_seterr(existed && (disp == 2 || disp == 4) ? 183 : 0);
  XObj *o = obj_new(K_FILE);
  o->fd = fd; o->path = strdup(host);
  x_log("CreateFile %s -> ok (%s)", win, (fl & O_ACCMODE) == O_RDONLY ? "read" : "write");
  return o->h;
}
/* what fstat says of a file handle; for a file kept inside the package, its own length and identity */
static int file_stat(XObj *o, struct stat *st) {
  if (o->emb) {
    if (fstat(o->fd, st)) return -1;                           /* times and device of the package */
    st->st_size = (off_t)o->emb->size; st->st_ino = (ino_t)o->emb->ino; st->st_dev = (dev_t)o->emb->dev;
    return 0;
  }
  return fstat(o->fd, st);
}
/* position of a handle inside its file */
static int64_t file_tell(XObj *o) { if (o->emb) return (int64_t)o->pos; off_t r = lseek(o->fd, 0, SEEK_CUR); return r < 0 ? -1 : (int64_t)r; }
static int64_t file_seek(XObj *o, int64_t d, uint32_t method) {
  if (!o->emb) return (int64_t)lseek(o->fd, (off_t)d, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
  int64_t base = method == 0 ? 0 : method == 1 ? (int64_t)o->pos : (int64_t)o->emb->size;
  if (d < -base) { errno = EINVAL; return -1; }
  o->pos = (uint64_t)(base + d);
  return base + d;
}
API(KERNEL32, CreateFileW) { RET(create_file(x_wtmp(A0), (uint32_t)A1, (uint32_t)A4)); }
API(KERNEL32, CreateFileA) { RET(create_file(P(A0), (uint32_t)A1, (uint32_t)A4)); }
API(KERNEL32, ReadFile) {
  XObj *o = obj(A0);
  if (A3) *(u32u *)P(A3) = 0;
  if (!o || o->kind != K_FILE) { x_vlog("ReadFile: %#llx is not a file", (unsigned long long)A0); x_seterr(6); RET(0); }
  ssize_t n;
  if (o->emb) {                                               /* the bytes are inside the package, possibly in several pieces */
    uint64_t at = A4 ? *(u64u *)((char *)P(A4) + 16) : o->pos;
    n = (ssize_t)x_embed_pread(o->emb, o->fd, P(A1), (uint32_t)A2, at);
    if (n > 0 && !A4) o->pos = at + (uint64_t)n;
  }
  else if (A4) { uint64_t off = *(u64u *)((char *)P(A4) + 16); n = pread(o->fd, P(A1), (uint32_t)A2, (off_t)off); }
  else n = read(o->fd, P(A1), (uint32_t)A2);
  if (n < 0) { x_seterr(errno_to_win(errno)); RET(0); }
  x_vlog("ReadFile %s: %u bytes asked, %ld read%s%s", o->path ? strrchr(o->path, '/') + 1 : "?", (uint32_t)A2, (long)n, A4 ? ", at a given offset" : "", o->port ? ", reported through a completion port" : "");
  if (A3) *(u32u *)P(A3) = (uint32_t)n;
  if (A4) {
    *(u64u *)P(A4) = 0; *(u64u *)((char *)P(A4) + 8) = (uint64_t)n;
    set_event(*(u64u *)((char *)P(A4) + 24), 1);                /* the operation is already complete */
    if (n == 0 && A2) { *(u64u *)P(A4) = 0xC0000011u; x_seterr(38); RET(0); }
    if (o->port) { port_post(o->port, (uint32_t)n, o->key, A4); x_seterr(997); RET(0); }   /* reported through the port, as pending I/O is */
  }
  RET(1);
}
API(KERNEL32, GetOverlappedResult) { if (A2) *(u32u *)P(A2) = (uint32_t)*(u64u *)((char *)P(A1) + 8); RET(1); }
API(KERNEL32, CancelIo) { RET(1); }
API(KERNEL32, WriteFile) {
  XObj *o = obj(A0);
  if (!o) RET(w32_WriteFile(A0, A1, A2, A3, A4));
  if (o->emb) { x_seterr(5); if (A3) *(u32u *)P(A3) = 0; RET(0); }
  ssize_t n;
  if (A4) { uint64_t off = *(u64u *)((char *)P(A4) + 16); n = pwrite(o->fd, P(A1), (uint32_t)A2, (off_t)off); }
  else n = write(o->fd, P(A1), (uint32_t)A2);
  if (n < 0) { x_seterr(errno_to_win(errno)); if (A3) *(u32u *)P(A3) = 0; RET(0); }
  if (A3) *(u32u *)P(A3) = (uint32_t)n;
  if (A4) {
    *(u64u *)P(A4) = 0; *(u64u *)((char *)P(A4) + 8) = (uint64_t)n;
    set_event(*(u64u *)((char *)P(A4) + 24), 1);
    if (o->port) { port_post(o->port, (uint32_t)n, o->key, A4); x_seterr(997); RET(0); }
  }
  RET(1);
}
API(KERNEL32, FlushFileBuffers) { RET(1); }
API(KERNEL32, SetFilePointerEx) {
  XObj *o = obj(A0);
  if (!o || o->kind != K_FILE) { x_seterr(6); RET(0); }
  int64_t r = file_seek(o, (int64_t)A1, (uint32_t)A3);
  x_vlog("SetFilePointerEx %lld method %u -> %lld", (long long)A1, (uint32_t)A3, (long long)r);
  if (r < 0) { x_seterr(131); RET(0); }
  if (A2) *(u64u *)P(A2) = (uint64_t)r;
  RET(1);
}
API(KERNEL32, SetFilePointer) {
  XObj *o = obj(A0);
  if (!o || o->kind != K_FILE) { x_seterr(6); RET(0xFFFFFFFFu); }
  int64_t d = A2 ? (int64_t)(((uint64_t)*(u32u *)P(A2) << 32) | (uint32_t)A1) : (int64_t)(int32_t)A1;
  int64_t r = file_seek(o, d, (uint32_t)A3);
  if (r < 0) { x_seterr(131); RET(0xFFFFFFFFu); }
  if (A2) *(u32u *)P(A2) = (uint32_t)((uint64_t)r >> 32);
  x_seterr(0);
  RET((uint32_t)r);
}
API(KERNEL32, GetFileSizeEx) {
  XObj *o = obj(A0); struct stat st;
  if (!o || o->kind != K_FILE || file_stat(o, &st)) { x_vlog("GetFileSizeEx: %#llx is not a file", (unsigned long long)A0); x_seterr(6); RET(0); }
  *(u64u *)P(A1) = (uint64_t)st.st_size;
  x_vlog("GetFileSizeEx -> %lld", (long long)st.st_size);
  RET(1);
}
API(KERNEL32, GetFileSize) {
  XObj *o = obj(A0); struct stat st;
  if (!o || o->kind != K_FILE || file_stat(o, &st)) { x_vlog("GetFileSize: %#llx is not a file", (unsigned long long)A0); x_seterr(6); RET(0xFFFFFFFFu); }
  x_vlog("GetFileSize -> %lld", (long long)st.st_size);
  if (A1) *(u32u *)P(A1) = (uint32_t)((uint64_t)st.st_size >> 32);
  RET((uint32_t)st.st_size);
}
API(KERNEL32, SetEndOfFile) { XObj *o = obj(A0); if (!o) RET(0); if (o->emb) { x_seterr(5); RET(0); } RET(ftruncate(o->fd, lseek(o->fd, 0, SEEK_CUR)) == 0); }
API(KERNEL32, GetFileType) { if (obj(A0)) RET(1); RET(A0 >= 0x101 && A0 <= 0x103 ? 2 : 0); }
API(KERNEL32, SetFileTime) { RET(1); }
API(KERNEL32, GetFileTime) {
  XObj *o = obj(A0); struct stat st;
  if (!o || file_stat(o, &st)) RET(0);
  uint64_t t = x_unix_to_filetime(st.st_mtime, 0);
  if (A1) *(u64u *)P(A1) = t;
  if (A2) *(u64u *)P(A2) = t;
  if (A3) *(u64u *)P(A3) = t;
  RET(1);
}
API(KERNEL32, LockFile) { RET(1); }
API(KERNEL32, UnlockFile) { RET(1); }
API(KERNEL32, LockFileEx) { RET(1); }
API(KERNEL32, UnlockFileEx) { RET(1); }
API(KERNEL32, DeviceIoControl) { x_seterr(50); RET(0); }
API(KERNEL32, SetHandleInformation) { RET(1); }
API(KERNEL32, GetFileInformationByHandle) {
  XObj *o = obj(A0); struct stat st;
  if (!o || file_stat(o, &st)) { x_vlog("GetFileInformationByHandle: %#llx is not a file", (unsigned long long)A0); x_seterr(6); RET(0); }
  x_vlog("GetFileInformationByHandle -> size %lld", (long long)st.st_size);
  u32u *d = P(A1);
  uint64_t t = x_unix_to_filetime(st.st_mtime, 0);
  memset(d, 0, 52);
  d[0] = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
  d[1] = d[3] = d[5] = (uint32_t)t; d[2] = d[4] = d[6] = (uint32_t)(t >> 32);
  d[8] = (uint32_t)((uint64_t)st.st_size >> 32); d[9] = (uint32_t)st.st_size; d[10] = 1;
  d[11] = (uint32_t)((uint64_t)st.st_ino >> 32); d[12] = (uint32_t)st.st_ino;
  RET(1);
}
static uint32_t attrs_of(const char *name, struct stat *st) {
  char host[1800];
  x_hostpath_any(name, host, sizeof host);
  if (stat(host, st)) { x_seterr(errno_to_win(errno)); return 0xFFFFFFFFu; }
  return S_ISDIR(st->st_mode) ? 0x10 : 0x80;
}
API(KERNEL32, GetFileAttributesW) { struct stat st; RET(attrs_of(x_wtmp(A0), &st)); }
API(KERNEL32, GetFileAttributesA) { struct stat st; RET(attrs_of(P(A0), &st)); }
static uint64_t attrs_ex(const char *name, uint64_t out) {
  struct stat st;
  uint32_t a = attrs_of(name, &st);
  if (a == 0xFFFFFFFFu) return 0;
  u32u *d = P(out);
  uint64_t t = x_unix_to_filetime(st.st_mtime, 0);
  d[0] = a; d[1] = d[3] = d[5] = (uint32_t)t; d[2] = d[4] = d[6] = (uint32_t)(t >> 32);
  d[7] = (uint32_t)((uint64_t)st.st_size >> 32); d[8] = (uint32_t)st.st_size;
  return 1;
}
API(KERNEL32, GetFileAttributesExW) { RET(attrs_ex(x_wtmp(A0), A2)); }
API(KERNEL32, GetFileAttributesExA) { RET(attrs_ex(P(A0), A2)); }
API(KERNEL32, SetFileAttributesW) { RET(1); }
API(KERNEL32, SetFileAttributesA) { RET(1); }
static uint64_t make_dir(const char *name) {
  char host[1800];
  x_hostpath_any(name, host, sizeof host);
  if (mkdir(host, 0755)) { x_seterr(errno == EEXIST ? 183 : errno_to_win(errno)); return 0; }
  x_log("CreateDirectory %s", name);
  return 1;
}
API(KERNEL32, CreateDirectoryW) { RET(make_dir(x_wtmp(A0))); }
API(KERNEL32, CreateDirectoryA) { RET(make_dir(P(A0))); }
static uint64_t del_file(const char *name, int dir) {
  char host[1800];
  x_hostpath_any(name, host, sizeof host);
  if (dir ? rmdir(host) : unlink(host)) { x_seterr(errno_to_win(errno)); return 0; }
  return 1;
}
API(KERNEL32, DeleteFileW) { RET(del_file(x_wtmp(A0), 0)); }
API(KERNEL32, DeleteFileA) { RET(del_file(P(A0), 0)); }
API(KERNEL32, RemoveDirectoryW) { RET(del_file(x_wtmp(A0), 1)); }
API(KERNEL32, RemoveDirectoryA) { RET(del_file(P(A0), 1)); }
static uint64_t move_file(const char *from, const char *to) {
  char a[1800], b[1800];
  x_hostpath_any(from, a, sizeof a); x_hostpath_any(to, b, sizeof b);
  if (rename(a, b)) { x_seterr(errno_to_win(errno)); return 0; }
  return 1;
}
API(KERNEL32, MoveFileW) { RET(move_file(x_wtmp(A0), x_wtmp(A1))); }
API(KERNEL32, MoveFileExW) { RET(move_file(x_wtmp(A0), x_wtmp(A1))); }
API(KERNEL32, MoveFileA) { RET(move_file(P(A0), P(A1))); }
API(KERNEL32, MoveFileExA) { RET(move_file(P(A0), P(A1))); }
API(KERNEL32, CopyFileW) { x_log("CopyFile is not implemented: %s", x_wtmp(A0)); x_seterr(5); RET(0); }
API(KERNEL32, GetCurrentDirectoryW) { size_t n = x_u2w(g_cwd, 0, 0); if (A0 <= n) RET(n + 1); x_u2w(g_cwd, P(A1), A0); RET(n); }
API(KERNEL32, GetCurrentDirectoryA) { size_t n = strlen(g_cwd); if (A0 <= n) RET(n + 1); memcpy(P(A1), g_cwd, n + 1); RET(n); }
API(KERNEL32, SetCurrentDirectoryW) { char w[1400]; x_winpath(x_wtmp(A0), w, sizeof w); x_set_cwd(w); x_log("SetCurrentDirectory %s", w); RET(1); }
API(KERNEL32, SetCurrentDirectoryA) { char w[1400]; x_winpath(P(A0), w, sizeof w); x_set_cwd(w); x_log("SetCurrentDirectory %s", w); RET(1); }
API(KERNEL32, GetFullPathNameW) {
  char w[1400];
  x_winpath(x_wtmp(A0), w, sizeof w);
  size_t n = x_u2w(w, 0, 0);
  if (A1 <= n) RET(n + 1);
  x_u2w(w, P(A2), A1);
  if (A3) { wch *b = P(A2), *last = 0; for (wch *p = b; *p; p++) if (*p == '\\') last = p + 1; *(u64u *)P(A3) = (last && *last) ? (uint64_t)last : 0; }
  RET(n);
}
API(KERNEL32, GetFullPathNameA) {
  char w[1400];
  x_winpath(P(A0), w, sizeof w);
  size_t n = strlen(w);
  if (A1 <= n) RET(n + 1);
  memcpy(P(A2), w, n + 1);
  if (A3) { char *b = P(A2), *last = strrchr(b, '\\'); *(u64u *)P(A3) = (last && last[1]) ? (uint64_t)(last + 1) : 0; }
  RET(n);
}
API(KERNEL32, GetLongPathNameW) { size_t n = x_wlen(P(A0)); if (A2 > n) memcpy(P(A1), P(A0), (n + 1) * 2); RET(n); }
API(KERNEL32, GetShortPathNameW) { size_t n = x_wlen(P(A0)); if (A2 > n) memcpy(P(A1), P(A0), (n + 1) * 2); RET(n); }
API(KERNEL32, GetDriveTypeW) { RET(3); }
API(KERNEL32, GetDriveTypeA) { RET(3); }
API(KERNEL32, GetLogicalDrives) { RET(4); }
API(KERNEL32, GetDiskFreeSpaceExW) { for (int i = 1; i <= 3; i++) { uint64_t p = i == 1 ? A1 : i == 2 ? A2 : A3; if (p) *(u64u *)P(p) = 64ull << 30; } RET(1); }
API(KERNEL32, GetDiskFreeSpaceExA) { for (int i = 1; i <= 3; i++) { uint64_t p = i == 1 ? A1 : i == 2 ? A2 : A3; if (p) *(u64u *)P(p) = 64ull << 30; } RET(1); }
API(KERNEL32, GetVolumeInformationW) { if (A1 && A2) *(wch *)P(A1) = 0; if (A3) *(u32u *)P(A3) = 0x12345678; if (A4) *(u32u *)P(A4) = 255; if (A5) *(u32u *)P(A5) = 3; if (A6 && (uint32_t)A7) x_u2w("NTFS", P(A6), A7); RET(1); }
/* directory listing */
static int mask_match(const char *m, const char *s) {
  if (!*m) return !*s;
  if (*m == '*') { for (;; s++) { if (mask_match(m + 1, s)) return 1; if (!*s) return 0; } }
  if (!*s) return 0;
  if (*m == '?' || tolower((unsigned char)*m) == tolower((unsigned char)*s)) return mask_match(m + 1, s + 1);
  return 0;
}
static int find_next(XObj *o, uint64_t out) {
  struct dirent *e;
  while ((e = readdir(o->dir))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    if (!mask_match(o->mask, e->d_name) && !(strchr(o->mask, '.') && !strchr(e->d_name, '.') && !strcmp(o->mask, "*.*"))) continue;
    char full[1500]; struct stat st;
    snprintf(full, sizeof full, "%s/%s", o->dirpath, e->d_name);
    if (stat(full, &st)) continue;
    unsigned char *d = P(out);
    memset(d, 0, 592);
    uint64_t t = x_unix_to_filetime(st.st_mtime, 0);
    *(u32u *)d = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
    for (int i = 0; i < 3; i++) *(u64u *)(d + 4 + 8 * i) = t;
    *(u32u *)(d + 28) = (uint32_t)((uint64_t)st.st_size >> 32); *(u32u *)(d + 32) = (uint32_t)st.st_size;
    x_u2w(e->d_name, (wch *)(d + 44), 260);
    return 1;
  }
  return 0;
}
static uint64_t find_first(const char *pattern, uint64_t out) {
  char win[1400], host[1800];
  x_winpath(pattern, win, sizeof win);
  char *slash = strrchr(win, '\\');
  if (!slash) { x_seterr(3); return INVALID_HANDLE; }
  XObj *o = obj_new(K_FIND);
  snprintf(o->mask, sizeof o->mask, "%s", slash + 1);
  if (slash == win + 2) slash[1] = 0; else *slash = 0;
  x_hostpath(win, host, sizeof host);
  snprintf(o->dirpath, sizeof o->dirpath, "%s", host);
  o->dir = opendir(host);
  if (!o->dir) { obj_free(o); x_seterr(3); x_log("FindFirstFile %s -> no such directory", pattern); return INVALID_HANDLE; }
  if (!find_next(o, out)) { closedir(o->dir); obj_free(o); x_seterr(2); x_log("FindFirstFile %s -> nothing", pattern); return INVALID_HANDLE; }
  x_log("FindFirstFile %s -> found", pattern);
  return o->h;
}
API(KERNEL32, FindFirstFileW) { RET(find_first(x_wtmp(A0), A1)); }
API(KERNEL32, FindFirstFileExW) { RET(find_first(x_wtmp(A0), A2)); }
API(KERNEL32, FindNextFileW) { XObj *o = obj(A0); if (!o || o->kind != K_FIND || !find_next(o, A1)) { x_seterr(18); RET(0); } RET(1); }
API(KERNEL32, FindClose) { XObj *o = obj(A0); if (o && o->kind == K_FIND) { closedir(o->dir); obj_free(o); } RET(1); }
/* file mappings */
API(KERNEL32, CreateFileMappingW) {
  XObj *f = obj(A0);
  XObj *o = obj_new(K_MAPPING);
  o->map_size = ((uint64_t)(uint32_t)A3 << 32) | (uint32_t)A4;
  if (f && f->kind == K_FILE) {
    o->fd = dup(f->fd); o->emb = f->emb;
    if (!o->map_size) { struct stat st; file_stat(f, &st); o->map_size = (uint64_t)st.st_size; }
    if (o->emb && o->map_size > o->emb->size) o->map_size = o->emb->size;
  }
  RET(o->h);
}
API(KERNEL32, CreateFileMappingA) { imp_KERNEL32_CreateFileMappingW(c); }
API(KERNEL32, MapViewOfFile) {
  XObj *o = obj(A0);
  if (!o || o->kind != K_MAPPING) { x_seterr(6); RET(0); }
  uint64_t off = ((uint64_t)(uint32_t)A2 << 32) | (uint32_t)A3, n = A4 ? A4 : o->map_size - off;
  int wr = (A1 & 2) != 0;
  if (o->emb) {                                               /* a view of a file kept inside the package */
    if (wr || off > o->map_size) { x_seterr(5); RET(0); }
    if (n > o->map_size - off) n = o->map_size - off;
    void *v = n ? x_embed_map(o->emb, o->fd, off, n) : MAP_FAILED;
    if (v == MAP_FAILED) { x_seterr(8); x_log("MapViewOfFile of a file inside the package failed (offset %llu, %llu bytes): %s", (unsigned long long)off, (unsigned long long)n, strerror(errno)); RET(0); }
    x_vlog("MapViewOfFile offset %llu size %llu (inside the package)", (unsigned long long)off, (unsigned long long)n);
    pthread_mutex_lock(&g_vl);
    region_add((uint64_t)v, n);
    pthread_mutex_unlock(&g_vl);
    RET(v);
  }
  void *p = o->fd >= 0 ? mmap(0, n, PROT_READ | (wr ? PROT_WRITE : 0), wr ? MAP_SHARED : MAP_PRIVATE, o->fd, (off_t)off)
                       : mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) { x_seterr(8); x_log("MapViewOfFile failed: %s", strerror(errno)); RET(0); }
  x_vlog("MapViewOfFile offset %llu size %llu", (unsigned long long)off, (unsigned long long)n);
  pthread_mutex_lock(&g_vl);
  region_add((uint64_t)p, n);
  pthread_mutex_unlock(&g_vl);
  RET(p);
}
API(KERNEL32, UnmapViewOfFile) {
  pthread_mutex_lock(&g_vl);
  for (int i = 0; i < g_nreg; i++) if (g_reg[i].addr == A0) { munmap(P(A0), g_reg[i].size); g_reg[i] = g_reg[--g_nreg]; break; }
  pthread_mutex_unlock(&g_vl);
  RET(1);
}
API(KERNEL32, FlushViewOfFile) { RET(1); }

uint64_t x_new_event(int manual, int initial) { return new_event((uint64_t)manual, (uint64_t)initial); }
void x_set_event(uint64_t h, int v) { set_event(h, v); }
