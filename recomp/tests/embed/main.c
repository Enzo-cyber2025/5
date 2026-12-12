/* Files test: a Windows program that asks about files and reads them in the ways the game does (attributes,
 * folder listing, sizes, reading in a row and at given offsets, seeking, mapped views). It is run twice by
 * run.sh, once with ordinary files and once with the same files kept inside a package (win32_ext8.c): the
 * two outputs must be the same. */
#include "../src/mini.h"
typedef unsigned short wch;
IMPORT void *CreateFileW(const wch *name, uint32_t access, uint32_t share, void *sa, uint32_t disp, uint32_t flags, void *tmpl);
IMPORT int ReadFile(void *h, void *buf, uint32_t n, uint32_t *got, void *ovl);
IMPORT int CloseHandle(void *h);
IMPORT int GetFileSizeEx(void *h, int64_t *size);
IMPORT uint32_t GetFileSize(void *h, uint32_t *high);
IMPORT int GetFileInformationByHandle(void *h, void *info);
IMPORT int SetFilePointerEx(void *h, int64_t d, int64_t *pos, uint32_t method);
IMPORT uint32_t SetFilePointer(void *h, int32_t low, int32_t *high, uint32_t method);
IMPORT int GetFileAttributesExW(const wch *name, int level, void *info);
IMPORT uint32_t GetFileAttributesW(const wch *name);
IMPORT void *FindFirstFileW(const wch *pattern, void *data);
IMPORT int FindNextFileW(void *h, void *data);
IMPORT int FindClose(void *h);
IMPORT void *CreateFileMappingW(void *h, void *sa, uint32_t protect, uint32_t size_high, uint32_t size_low, const wch *name);
IMPORT void *MapViewOfFile(void *m, uint32_t access, uint32_t off_high, uint32_t off_low, uint64_t n);
IMPORT int UnmapViewOfFile(void *p);
IMPORT uint32_t GetLastError(void);

#define INVALID ((void *)(intptr_t)-1)
static unsigned char buf[1 << 17];
static uint64_t fnv(uint64_t h, const unsigned char *p, uint64_t n) { for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull; return h; }
#define FNV0 0xCBF29CE484222325ull
static void out_w(const wch *w) { for (; *w; w++) out_char((char)*w); }
static uint32_t u32at(const unsigned char *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void kv(const char *k, int64_t v) { out_char(' '); out_str(k); out_char(' '); out_i64(v); }
static void kx(const char *k, uint64_t v) { out_char(' '); out_str(k); out_char(' '); out_hex(v, 16); }

static void one(const wch *name) {
  unsigned char info[64], fd[592];
  out_w(name); out_str(":\n");
  memset(info, 0, sizeof info);
  int ok = GetFileAttributesExW(name, 0, info);
  out_str("  attributes:"); kv("ok", ok); kv("kind", ok ? (int64_t)(u32at(info) & 0x10) : -1); kv("size", ok ? (int64_t)((uint64_t)u32at(info + 28) << 32 | u32at(info + 32)) : -1);
  kv("plain", GetFileAttributesW(name) != 0xFFFFFFFFu); out_char('\n');
  void *f = FindFirstFileW(name, fd);
  out_str("  find:"); kv("ok", f != INVALID);
  if (f != INVALID) { kv("size", (int64_t)((uint64_t)u32at(fd + 28) << 32 | u32at(fd + 32))); out_str(" name "); out_w((const wch *)(fd + 44)); FindClose(f); }
  out_char('\n');
  void *h = CreateFileW(name, 0x80000000u, 1, 0, 3, 0x80, 0);
  out_str("  open:"); kv("ok", h != INVALID); out_char('\n');
  if (h == INVALID) return;
  int64_t size = -1, pos = -1; uint32_t high = 77, got = 0;
  ok = GetFileSizeEx(h, &size);
  uint32_t low = GetFileSize(h, &high);
  memset(info, 0, sizeof info);
  int ok2 = GetFileInformationByHandle(h, info);
  out_str("  sizes:"); kv("ex", ok ? size : -1); kv("low", low); kv("high", high); kv("info", ok2 ? (int64_t)((uint64_t)u32at(info + 32) << 32 | u32at(info + 36)) : -1); kv("dir", u32at(info) & 0x10); out_char('\n');
  /* in a row, in pieces of changing length */
  static const uint32_t piece[] = {1, 7, 4096, 65536, 100000, 13, 131072};
  uint64_t h1 = FNV0, total = 0; int rounds = 0, last_ok = 0;
  for (;; rounds++) {
    last_ok = ReadFile(h, buf, piece[rounds % 7], &got, 0);
    if (!last_ok || !got) break;
    h1 = fnv(h1, buf, got); total += got;
  }
  out_str("  in a row:"); kv("bytes", (int64_t)total); kx("digest", h1); kv("end ok", last_ok); kv("end bytes", got); out_char('\n');
  got = 99; ok = ReadFile(h, buf, 10, &got, 0);
  out_str("  at the end again:"); kv("ok", ok); kv("bytes", got); out_char('\n');
  /* seeking */
  out_str("  seek:");
  ok = SetFilePointerEx(h, 0, &pos, 2); kv("end", ok ? pos : -1);
  ok = SetFilePointerEx(h, -10, &pos, 2); kv("end-10", ok ? pos : -1);
  got = 0; ReadFile(h, buf, 20, &got, 0); kv("read", got); kx("d", fnv(FNV0, buf, got));
  ok = SetFilePointerEx(h, 5, &pos, 0); kv("begin+5", ok ? pos : -1);
  ok = SetFilePointerEx(h, 3, &pos, 1); kv("cur+3", ok ? pos : -1);
  got = 0; ReadFile(h, buf, 4, &got, 0); kv("read", got); kx("d", fnv(FNV0, buf, got));
  ok = SetFilePointerEx(h, 0, &pos, 1); kv("cur", ok ? pos : -1);
  ok = SetFilePointerEx(h, -1, &pos, 0); kv("before the start ok", ok);
  ok = SetFilePointerEx(h, -(size + 1), &pos, 2); kv("end-size-1 ok", ok);
  ok = SetFilePointerEx(h, size + 100, &pos, 0); kv("past the end", ok ? pos - size : -1);
  got = 99; ok = ReadFile(h, buf, 10, &got, 0); kv("read ok", ok); kv("bytes", got);
  int32_t hi = (int32_t)((uint64_t)(size / 2) >> 32);
  low = SetFilePointer(h, (int32_t)(uint32_t)(size / 2), &hi, 0); kv("half low", low); kv("half high", hi);
  got = 0; ReadFile(h, buf, 33, &got, 0); kv("read", got); kx("d", fnv(FNV0, buf, got));
  low = SetFilePointer(h, -3, 0, 1); kv("back 3", size < (1ll << 31) ? (int64_t)low : (int64_t)(low != 0xFFFFFFFFu));
  out_char('\n');
  /* at given offsets (the position of the handle is not used) */
  static const int64_t where[] = {0, 1, 4095, 65536, -64, -5, 0x7fffffff};   /* negative: from the end; the last one: the middle */
  out_str("  at offsets:");
  for (int i = 0; i < 9; i++) {
    int64_t at = i < 7 ? (where[i] == 0x7fffffff ? size / 2 : where[i] < 0 ? size + where[i] : where[i]) : i == 7 ? size : size + 10;
    if (at < 0) at = 0;
    unsigned char ovl[32];
    memset(ovl, 0, sizeof ovl);
    ovl[16] = (unsigned char)at; ovl[17] = (unsigned char)(at >> 8); ovl[18] = (unsigned char)(at >> 16); ovl[19] = (unsigned char)(at >> 24);
    ovl[20] = (unsigned char)(at >> 32); ovl[21] = (unsigned char)(at >> 40);
    got = 99; ok = ReadFile(h, buf, 64, &got, ovl);
    uint32_t err = ok ? 0 : GetLastError();
    out_str(" ["); out_i64(i); kv("ok", ok); kv("bytes", got); kv("err", err); if (ok) kx("d", fnv(FNV0, buf, got)); out_char(']');
  }
  out_char('\n');
  /* reads that start before and end after a multiple of 1 MiB, of 1 GiB, and of 1,000,000 bytes: where one
   * piece of a file kept in pieces ends and the next begins */
  out_str("  across borders:");
  for (int i = 0; i < 9; i++) {
    int64_t at = (i < 3 ? (int64_t)(i + 1) << 20 : i < 7 ? (int64_t)(i - 2) << 30 : (int64_t)(i - 6) * 1000000) - 37;
    if (at + 100 > size) continue;
    unsigned char ovl[32];
    memset(ovl, 0, sizeof ovl);
    ovl[16] = (unsigned char)at; ovl[17] = (unsigned char)(at >> 8); ovl[18] = (unsigned char)(at >> 16); ovl[19] = (unsigned char)(at >> 24);
    ovl[20] = (unsigned char)(at >> 32); ovl[21] = (unsigned char)(at >> 40);
    got = 99; ok = ReadFile(h, buf, 100, &got, ovl);
    out_str(" ["); out_i64(i); kv("ok", ok); kv("bytes", got); if (ok) kx("d", fnv(FNV0, buf, got)); out_char(']');
    ok = SetFilePointerEx(h, at + 1, &pos, 0); got = 0; ReadFile(h, buf, 90, &got, 0);         /* and through the handle's own position */
    kv("pos", ok ? pos : -1); kv("read", got); kx("d", fnv(FNV0, buf, got));
  }
  out_char('\n');
  /* mapped views */
  if (size > 0) {
    void *m = CreateFileMappingW(h, 0, 2, 0, 0, 0);
    out_str("  mapping:"); kv("ok", m != 0);
    if (m) {
      const unsigned char *v = MapViewOfFile(m, 4, 0, 0, 0);
      kv("whole", v != 0);
      if (v) { kx("digest", fnv(FNV0, v, (uint64_t)size)); kv("same as in a row", fnv(FNV0, v, (uint64_t)size) == h1); UnmapViewOfFile((void *)v); }
      if (size > 200000) {
        v = MapViewOfFile(m, 4, 0, 65536, 1000);
        kv("part", v != 0);
        if (v) { kx("d", fnv(FNV0, v, 1000)); UnmapViewOfFile((void *)v); }
        int64_t far = (size - 70000) & ~65535ll;
        v = MapViewOfFile(m, 4, (uint32_t)((uint64_t)far >> 32), (uint32_t)far, 0);
        kv("tail", v != 0);
        if (v) { kx("d", fnv(FNV0, v, (uint64_t)(size - far))); UnmapViewOfFile((void *)v); }
      }
      for (int i = 0; i < 5; i++) {                              /* views that hold the end of one piece and the start of the next */
        int64_t at = (i < 2 ? (int64_t)(i + 1) << 20 : (int64_t)(i - 1) << 30) - 65536;
        if (at + 131072 + 5 > size) continue;
        v = MapViewOfFile(m, 4, (uint32_t)((uint64_t)at >> 32), (uint32_t)at, 131072 + 5);
        out_str(" [border"); out_i64(i); kv("view", v != 0);
        if (v) { kx("d", fnv(FNV0, v, 131072 + 5)); UnmapViewOfFile((void *)v); }
        out_char(']');
      }
      CloseHandle(m);
    }
    out_char('\n');
  }
  CloseHandle(h);
}

static void list(const wch *pattern) {
  static unsigned char fd[592];
  static struct { char name[64]; int64_t size; int dir; } e[32], t;
  int n = 0;
  void *f = FindFirstFileW(pattern, fd);
  out_w(pattern); out_str(":");
  if (f == INVALID) { out_str(" nothing\n"); return; }
  do {
    if (n == 32) break;
    const wch *w = (const wch *)(fd + 44);
    int k = 0;
    for (; w[k] && k < 63; k++) e[n].name[k] = (char)w[k];
    e[n].name[k] = 0; e[n].dir = (u32at(fd) & 0x10) != 0; e[n].size = (int64_t)((uint64_t)u32at(fd + 28) << 32 | u32at(fd + 32));
    n++;
  } while (FindNextFileW(f, fd));
  FindClose(f);
  for (int i = 1; i < n; i++)                                   /* the order a folder is listed in is not defined: sorted here */
    for (int j = i; j > 0; j--) {
      int c = 0;
      for (int k = 0;; k++) { if (e[j - 1].name[k] != e[j].name[k]) { c = (unsigned char)e[j - 1].name[k] > (unsigned char)e[j].name[k]; break; } if (!e[j].name[k]) break; }
      if (!c) break;
      t = e[j]; e[j] = e[j - 1]; e[j - 1] = t;
    }
  for (int i = 0; i < n; i++) { out_char(' '); out_str(e[i].name); out_char(e[i].dir ? '/' : '='); if (!e[i].dir) out_i64(e[i].size); }
  out_char('\n');
}

int test_main(void) {
  list(L"C:\\game\\*");
  list(L"C:\\game\\*.scs");
  list(L"C:\\game\\sub\\*.*");
  one(L"C:\\game\\def.scs");
  one(L"C:\\game\\DEF.SCS");
  one(L"C:\\game\\sub\\beta.bin");
  one(L"C:\\game\\empty.bin");
  one(L"C:\\game\\base.scs");
  one(L"C:\\game\\missing.scs");
  one(L"..\\..\\base.scs");
  return 0;
}
