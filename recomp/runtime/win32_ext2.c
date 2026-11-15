/* Larger Win32 layer, part 2: strings and locale, and the parts of user32, advapi32,
 * shell32 and ole32 that a program touches while starting. One window, no real GUI. */
#include "win32_ext.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------------------------------------------------------------- code pages */
static int is_utf8(uint64_t cp) { return (uint32_t)cp == 65001; }
API(KERNEL32, GetACP) { RET(1252); }
API(KERNEL32, GetOEMCP) { RET(437); }
API(KERNEL32, IsValidCodePage) { RET(1); }
API(KERNEL32, GetCPInfo) { unsigned char *p = P(A1); memset(p, 0, 20); *(u32u *)p = is_utf8(A0) ? 4 : 1; p[4] = '?'; RET(1); }
API(KERNEL32, IsDBCSLeadByte) { RET(0); }
API(KERNEL32, IsDBCSLeadByteEx) { RET(0); }
API(KERNEL32, MultiByteToWideChar) {
  const unsigned char *src = P(A2); long sn = (int32_t)A3; wch *dst = P(A4); long dn = (int32_t)A5;
  if (sn < 0) sn = (long)strlen((const char *)src) + 1;
  long o = 0;
  for (long i = 0; i < sn;) {
    uint32_t ch = src[i++];
    if (is_utf8(A0) && ch >= 0x80) {
      int k = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : ch >= 0xC0 ? 1 : 0;
      if (k && i + k <= sn) { ch &= (0x3Fu >> k); for (int j = 0; j < k; j++) ch = (ch << 6) | (src[i++] & 63); } else ch = 0xFFFD;
    }
    int units = ch >= 0x10000 ? 2 : 1;
    if (dn) {
      if (o + units > dn) { x_seterr(122); RET(0); }
      if (units == 2) { ch -= 0x10000; dst[o] = (uint16_t)(0xD800 + (ch >> 10)); dst[o + 1] = (uint16_t)(0xDC00 + (ch & 0x3FF)); } else dst[o] = (uint16_t)ch;
    }
    o += units;
  }
  RET(o);
}
API(KERNEL32, WideCharToMultiByte) {
  const wch *src = P(A2); long sn = (int32_t)A3; unsigned char *dst = P(A4); long dn = (int32_t)A5;
  if (sn < 0) sn = (long)x_wlen(src) + 1;
  if (A7) *(u32u *)P(A7) = 0;
  long o = 0;
  for (long i = 0; i < sn; i++) {
    uint32_t ch = src[i];
    unsigned char b[4]; int k = 1;
    if (is_utf8(A0)) {
      if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < sn) { ch = 0x10000 + ((ch - 0xD800) << 10) + (src[++i] - 0xDC00); }
      if (ch < 0x80) b[0] = (unsigned char)ch;
      else if (ch < 0x800) { b[0] = (unsigned char)(0xC0 | (ch >> 6)); b[1] = (unsigned char)(0x80 | (ch & 63)); k = 2; }
      else if (ch < 0x10000) { b[0] = (unsigned char)(0xE0 | (ch >> 12)); b[1] = (unsigned char)(0x80 | ((ch >> 6) & 63)); b[2] = (unsigned char)(0x80 | (ch & 63)); k = 3; }
      else { b[0] = (unsigned char)(0xF0 | (ch >> 18)); b[1] = (unsigned char)(0x80 | ((ch >> 12) & 63)); b[2] = (unsigned char)(0x80 | ((ch >> 6) & 63)); b[3] = (unsigned char)(0x80 | (ch & 63)); k = 4; }
    } else b[0] = ch < 0x100 ? (unsigned char)ch : '?';
    if (dn) { if (o + k > dn) { x_seterr(122); RET(0); } memcpy(dst + o, b, (size_t)k); }
    o += k;
  }
  RET(o);
}
/* character classes for the Latin-1 range; everything above counts as a letter */
static uint16_t ctype1(uint32_t ch) {
  uint16_t t = 0x200;
  if (ch < 0x80) {
    t = 0;
    if (isupper((int)ch)) t |= 1 | 0x100; if (islower((int)ch)) t |= 2 | 0x100; if (isdigit((int)ch)) t |= 4;
    if (isspace((int)ch)) t |= 8; if (ispunct((int)ch)) t |= 0x10; if (iscntrl((int)ch)) t |= 0x20;
    if (ch == ' ' || ch == '\t') t |= 0x40; if (isxdigit((int)ch)) t |= 0x80; if (ch >= 0x20 && ch < 0x7F) t |= 0x200;
  } else if (ch == 0xA0) t = 8 | 0x40 | 0x200;
  else if (ch >= 0xC0 && ch != 0xD7 && ch != 0xF7) t = 0x100 | 0x200 | (ch < 0xDF ? 1 : 2);
  else if (ch < 0xC0) t = 0x10 | 0x200;
  else t = 0x10 | 0x200;
  return t;
}
API(KERNEL32, GetStringTypeW) {
  const wch *s = P(A1); long n = (int32_t)A2; u16u *out = P(A3);
  if (n < 0) n = (long)x_wlen(s) + 1;
  for (long i = 0; i < n; i++) out[i] = A0 == 1 ? ctype1(s[i]) : 0;
  RET(1);
}
API(KERNEL32, GetStringTypeExW) { c->r[RCX] = A1; c->r[RDX] = A2; c->r[R8] = A3; c->r[R9] = A4; imp_KERNEL32_GetStringTypeW(c); }
static uint32_t wlower(uint32_t ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) ? ch + 32 : ch; }
static uint32_t wupper(uint32_t ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7) ? ch - 32 : ch; }
static uint64_t lcmap(uint64_t flags, uint64_t srcp, uint64_t snp, uint64_t dstp, uint64_t dnp) {
  const wch *src = P(srcp); long sn = (int32_t)snp; wch *dst = P(dstp); long dn = (int32_t)dnp;
  if (sn < 0) sn = (long)x_wlen(src) + 1;
  if (flags & 0x400) {                                         /* sort key: the lower-cased text as bytes */
    if (!dn) return (uint64_t)sn + 1;
    unsigned char *d = (unsigned char *)dst;
    if (dn < sn + 1) { x_seterr(122); return 0; }
    for (long i = 0; i < sn; i++) d[i] = (unsigned char)wlower(src[i]);
    d[sn] = 0;
    return (uint64_t)sn + 1;
  }
  if (!dn) return (uint64_t)sn;
  if (dn < sn) { x_seterr(122); return 0; }
  for (long i = 0; i < sn; i++) dst[i] = (uint16_t)((flags & 0x100) ? wlower(src[i]) : (flags & 0x200) ? wupper(src[i]) : src[i]);
  return (uint64_t)sn;
}
API(KERNEL32, LCMapStringW) { RET(lcmap(A1, A2, A3, A4, A5)); }
API(KERNEL32, LCMapStringEx) { RET(lcmap(A1, A2, A3, A4, A5)); }
static uint64_t compare_w(uint64_t flags, uint64_t ap, uint64_t anp, uint64_t bp, uint64_t bnp) {
  const wch *a = P(ap), *b = P(bp); long an = (int32_t)anp, bn = (int32_t)bnp;
  if (an < 0) an = (long)x_wlen(a);
  if (bn < 0) bn = (long)x_wlen(b);
  for (long i = 0; i < an && i < bn; i++) {
    uint32_t x = a[i], y = b[i];
    if (flags & 1) { x = wlower(x); y = wlower(y); }
    if (x != y) return x < y ? 1 : 3;
  }
  return an == bn ? 2 : an < bn ? 1 : 3;
}
API(KERNEL32, CompareStringW) { RET(compare_w(A1, A2, A3, A4, A5)); }
API(KERNEL32, CompareStringEx) { RET(compare_w(A1, A2, A3, A4, A5)); }
API(KERNEL32, CompareStringOrdinal) { RET(compare_w((uint32_t)A4 ? 1 : 0, A0, A1, A2, A3)); }
static uint64_t locale_info(uint64_t type, uint64_t buf, uint64_t n) {
  if (type & 0x20000000u) {                                    /* LOCALE_RETURN_NUMBER */
    if (!n) return 2;
    uint32_t t = type & 0xFFFF, v = t == 0x1004 ? 1252 : t == 0x0B ? 437 : t == 0x0D ? 1 : t == 0x1 ? 0x409 : 0;
    *(u32u *)P(buf) = v;
    return 2;
  }
  const char *s = "";
  switch (type & 0xFFFF) {
    case 0x1004: s = "1252"; break; case 0x0B: s = "437"; break; case 0x59: s = "en"; break; case 0x5A: s = "US"; break;
    case 0x1001: s = "English"; break; case 0x1002: s = "United States"; break; case 0x5C: s = "en-US"; break;
    case 0x0E: s = "."; break; case 0x0F: s = ","; break; case 0x02: s = "English (United States)"; break; case 0x03: s = "ENU"; break;
    case 0x1D: s = "/"; break; case 0x1E: s = ":"; break; case 0x1F: s = "M/d/yyyy"; break; case 0x20: s = "dddd, MMMM d, yyyy"; break; case 0x1003: s = "h:mm:ss tt"; break;
    case 0x28: s = "AM"; break; case 0x29: s = "PM"; break; case 0x14: s = "$"; break; case 0x10: s = "3;0"; break;
  }
  size_t need = strlen(s) + 1;
  if (!n) return need;
  if (n < need) { x_seterr(122); return 0; }
  x_u2w(s, P(buf), n);
  return need;
}
API(KERNEL32, GetLocaleInfoW) { RET(locale_info(A1, A2, A3)); }
API(KERNEL32, GetLocaleInfoEx) { RET(locale_info(A1, A2, A3)); }
API(KERNEL32, GetLocaleInfoA) { if (A3) *(char *)P(A2) = 0; RET(1); }
API(KERNEL32, GetUserDefaultLCID) { RET(0x409); }
API(KERNEL32, GetSystemDefaultLCID) { RET(0x409); }
API(KERNEL32, GetThreadLocale) { RET(0x409); }
API(KERNEL32, GetUserDefaultLangID) { RET(0x409); }
API(KERNEL32, GetSystemDefaultLangID) { RET(0x409); }
API(KERNEL32, GetUserDefaultUILanguage) { RET(0x409); }
API(KERNEL32, GetSystemDefaultUILanguage) { RET(0x409); }
API(KERNEL32, GetUserDefaultLocaleName) { if (A1 < 6) RET(0); x_u2w("en-US", P(A0), A1); RET(6); }
API(KERNEL32, GetSystemDefaultLocaleName) { if (A1 < 6) RET(0); x_u2w("en-US", P(A0), A1); RET(6); }
API(KERNEL32, LCIDToLocaleName) { if (A2 < 6) RET(A2 ? 0 : 6); x_u2w("en-US", P(A1), A2); RET(6); }
API(KERNEL32, LocaleNameToLCID) { RET(0x409); }
API(KERNEL32, IsValidLocale) { RET(1); }
API(KERNEL32, IsValidLocaleName) { RET(1); }
API(KERNEL32, EnumSystemLocalesW) { RET(1); }
API(KERNEL32, EnumSystemLocalesEx) { RET(1); }
API(KERNEL32, EnumSystemLocalesA) { RET(1); }
API(KERNEL32, GetUserGeoID) { RET(244); }
API(KERNEL32, GetDateFormatW) { if ((uint32_t)A5) *(wch *)P(A4) = 0; RET(1); }
API(KERNEL32, GetTimeFormatW) { if ((uint32_t)A5) *(wch *)P(A4) = 0; RET(1); }
API(KERNEL32, FormatMessageW) { if ((uint32_t)A5 && !(A0 & 0x100)) *(wch *)P(A4) = 0; RET(0); }
API(KERNEL32, FormatMessageA) { if ((uint32_t)A5 && !(A0 & 0x100)) *(char *)P(A4) = 0; RET(0); }
API(KERNEL32, lstrlenA) { RET(A0 ? strlen(P(A0)) : 0); }
API(KERNEL32, lstrlenW) { RET(A0 ? x_wlen(P(A0)) : 0); }
API(KERNEL32, lstrcpyA) { strcpy(P(A0), P(A1)); RET(A0); }
API(KERNEL32, lstrcpyW) { memcpy(P(A0), P(A1), (x_wlen(P(A1)) + 1) * 2); RET(A0); }
API(KERNEL32, lstrcpynA) { if ((int32_t)A2 > 0) { strncpy(P(A0), P(A1), A2 - 1); ((char *)P(A0))[A2 - 1] = 0; } RET(A0); }
API(KERNEL32, lstrcpynW) { long n = (int32_t)A2; wch *d = P(A0); const wch *s = P(A1); long i = 0; for (; i + 1 < n && s[i]; i++) d[i] = s[i]; if (n > 0) d[i] = 0; RET(A0); }
API(KERNEL32, lstrcatA) { strcat(P(A0), P(A1)); RET(A0); }
API(KERNEL32, lstrcatW) { wch *d = P(A0); memcpy(d + x_wlen(d), P(A1), (x_wlen(P(A1)) + 1) * 2); RET(A0); }
API(KERNEL32, lstrcmpA) { int r = strcmp(P(A0), P(A1)); RET((uint32_t)(r < 0 ? -1 : r > 0)); }
API(KERNEL32, lstrcmpiA) { int r = strcasecmp(P(A0), P(A1)); RET((uint32_t)(r < 0 ? -1 : r > 0)); }
API(KERNEL32, lstrcmpW) { uint64_t r = compare_w(0, A0, (uint64_t)-1, A1, (uint64_t)-1); RET((uint32_t)((int)r - 2)); }
API(KERNEL32, lstrcmpiW) { uint64_t r = compare_w(1, A0, (uint64_t)-1, A1, (uint64_t)-1); RET((uint32_t)((int)r - 2)); }

/* ---------------------------------------------------------------- advapi32 */
API(ADVAPI32, RegOpenKeyExW) { x_log("registry: open %s -> not found", x_wtmp(A1)); RET(2); }
API(ADVAPI32, RegOpenKeyExA) { x_log("registry: open %s -> not found", (const char *)P(A1)); RET(2); }
API(ADVAPI32, RegOpenKeyW) { RET(2); }
API(ADVAPI32, RegCreateKeyExW) { RET(5); }
API(ADVAPI32, RegCreateKeyExA) { RET(5); }
API(ADVAPI32, RegQueryValueExW) { RET(2); }
API(ADVAPI32, RegQueryValueExA) { RET(2); }
API(ADVAPI32, RegSetValueExW) { RET(5); }
API(ADVAPI32, RegSetValueExA) { RET(5); }
API(ADVAPI32, RegEnumKeyExW) { RET(259); }
API(ADVAPI32, RegEnumValueW) { RET(259); }
API(ADVAPI32, RegDeleteValueW) { RET(2); }
API(ADVAPI32, RegCloseKey) { RET(0); }
API(ADVAPI32, GetUserNameW) { if (*(u32u *)P(A1) < 7) { *(u32u *)P(A1) = 7; x_seterr(122); RET(0); } x_u2w("player", P(A0), 7); *(u32u *)P(A1) = 7; RET(1); }
API(ADVAPI32, GetUserNameA) { if (*(u32u *)P(A1) < 7) { *(u32u *)P(A1) = 7; x_seterr(122); RET(0); } memcpy(P(A0), "player", 7); *(u32u *)P(A1) = 7; RET(1); }
static void random_bytes(void *p, size_t n) { FILE *f = fopen("/dev/urandom", "rb"); if (f) { if (fread(p, 1, n, f) != n) memset(p, 0x5A, n); fclose(f); } }
API(ADVAPI32, CryptAcquireContextW) { *(u64u *)P(A0) = 0xC0DE0001; RET(1); }
API(ADVAPI32, CryptAcquireContextA) { *(u64u *)P(A0) = 0xC0DE0001; RET(1); }
API(ADVAPI32, CryptGenRandom) { random_bytes(P(A2), (uint32_t)A1); RET(1); }
API(ADVAPI32, CryptReleaseContext) { RET(1); }
API(ADVAPI32, SystemFunction036) { random_bytes(P(A0), (uint32_t)A1); RET(1); }
API(ADVAPI32, OpenProcessToken) { x_seterr(5); RET(0); }

/* ---------------------------------------------------------------- shell32, ole32 */
static const char *folder(uint64_t csidl) {
  switch (csidl & 0xFF) {
    case 0x05: return "C:\\Users\\player\\Documents";
    case 0x1A: return "C:\\Users\\player\\AppData\\Roaming";
    case 0x1C: return "C:\\Users\\player\\AppData\\Local";
    case 0x23: return "C:\\ProgramData";
    case 0x00: case 0x10: return "C:\\Users\\player\\Desktop";
    case 0x27: return "C:\\Users\\player\\Pictures";
  }
  return "C:\\Users\\player";
}
static void mkdirs(const char *win) {
  char host[1800];
  x_hostpath(win, host, sizeof host);
  for (char *p = host + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(host, 0755); *p = '/'; }
  mkdir(host, 0755);
}
API(SHELL32, SHGetFolderPathW) { const char *f = folder(A1); mkdirs(f); x_u2w(f, P(A4), 260); x_log("SHGetFolderPath(%#x) -> %s", (unsigned)A1, f); RET(0); }
API(SHELL32, SHGetFolderPathA) { const char *f = folder(A1); mkdirs(f); strcpy(P(A4), f); RET(0); }
API(SHELL32, SHGetSpecialFolderPathW) { const char *f = folder(A2); mkdirs(f); x_u2w(f, P(A1), 260); RET(1); }
API(SHELL32, SHGetSpecialFolderPathA) { const char *f = folder(A2); mkdirs(f); strcpy(P(A1), f); RET(1); }
API(SHELL32, SHGetKnownFolderPath) {
  const unsigned char *g = P(A0);
  /* FOLDERID_Documents starts FDD39AD0, RoamingAppData 3EB685DB, LocalAppData F1B32785 (little endian in memory) */
  uint32_t d1 = *(u32u *)g;
  const char *f = d1 == 0xFDD39AD0u ? folder(5) : d1 == 0x3EB685DBu ? folder(0x1A) : d1 == 0xF1B32785u ? folder(0x1C) : folder(0x28);
  mkdirs(f);
  size_t n = x_u2w(f, 0, 0);
  wch *w = x_alloc((n + 1) * 2, 1);
  x_u2w(f, w, n + 1);
  *(u64u *)P(A3) = (uint64_t)w;
  x_log("SHGetKnownFolderPath(%08X) -> %s", d1, f);
  RET(0);
}
API(SHELL32, SHCreateDirectoryExW) { char w[1400]; x_winpath(x_wtmp(A1), w, sizeof w); mkdirs(w); RET(0); }
API(SHELL32, ShellExecuteW) { x_log("ShellExecute %s", x_wtmp(A2)); RET(33); }
API(SHELL32, ShellExecuteA) { x_log("ShellExecute %s", (const char *)P(A2)); RET(33); }
API(SHELL32, ShellExecuteExW) { RET(0); }
API(SHELL32, CommandLineToArgvW) {
  const wch *s = P(A0);
  size_t len = x_wlen(s);
  u64u *argv = x_alloc(64 * 8 + (len + 2) * 2, 1);
  wch *d = (wch *)(argv + 64);
  int argc = 0;
  while (*s && argc < 63) {
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) break;
    argv[argc++] = (uint64_t)d;
    int q = 0;
    for (; *s && (q || (*s != ' ' && *s != '\t')); s++) { if (*s == '"') q = !q; else *d++ = *s; }
    *d++ = 0;
  }
  *(u32u *)P(A1) = (uint32_t)argc;
  RET(argv);
}
API(OLE32, CoInitializeEx) { RET(0); }
API(OLE32, CoInitialize) { RET(0); }
API(OLE32, OleInitialize) { RET(0); }
API(OLE32, CoUninitialize) { RET(0); }
API(OLE32, OleUninitialize) { RET(0); }
API(OLE32, CoInitializeSecurity) { RET(0); }
API(OLE32, CoCreateInstance) { if (A4) *(u64u *)P(A4) = 0; x_log("CoCreateInstance: class %08X not provided", *(u32u *)P(A0)); RET(0x80040154u); }
API(OLE32, CoTaskMemAlloc) { RET(x_alloc(A0, 0)); }
API(OLE32, CoTaskMemRealloc) { RET(x_realloc(P(A0), A1, 0, 0)); }
API(OLE32, CoTaskMemFree) { x_free(P(A0)); RET(0); }
API(OLE32, CoCreateGuid) { random_bytes(P(A0), 16); RET(0); }

/* ---------------------------------------------------------------- user32: a single window, no real GUI */
#define SCREEN_W 1280
#define SCREEN_H 720
API(USER32, MessageBoxW) { fprintf(stderr, "[message-box] %s: %s\n", x_wtmp(A2), x_wtmp(A1)); if (getenv("RECOMP_TAIL_ON_MESSAGE")) rt_api_tail(); RET(1); }
API(USER32, MessageBoxA) { fprintf(stderr, "[message-box] %s: %s\n", A2 ? (const char *)P(A2) : "", A1 ? (const char *)P(A1) : ""); RET(1); }
API(USER32, GetSystemMetrics) { int i = (int32_t)A0; RET(i == 0 || i == 78 ? SCREEN_W : i == 1 || i == 79 ? SCREEN_H : i == 80 ? 1 : i == 43 ? 3 : i == 19 ? 1 : 0); }
API(USER32, LoadCursorW) { RET(0xC0500001); }
API(USER32, LoadCursorA) { RET(0xC0500001); }
API(USER32, LoadIconW) { RET(0x1C0A0001); }
API(USER32, LoadIconA) { RET(0x1C0A0001); }
API(USER32, LoadImageW) { RET(0x1C0A0003); }
API(USER32, UpdateWindow) { RET(1); }
API(USER32, SetWindowTextW) { RET(1); }
API(USER32, SetWindowTextA) { RET(1); }
API(USER32, GetDesktopWindow) { RET(0x10010); }
API(USER32, IsIconic) { RET(0); }
API(USER32, IsZoomed) { RET(0); }
static void rect(uint64_t p, int l, int t, int r, int b) { u32u *q = P(p); q[0] = (uint32_t)l; q[1] = (uint32_t)t; q[2] = (uint32_t)r; q[3] = (uint32_t)b; }
API(USER32, AdjustWindowRect) { RET(1); }
API(USER32, AdjustWindowRectEx) { RET(1); }
API(USER32, ClientToScreen) { RET(1); }
API(USER32, ScreenToClient) { RET(1); }
API(USER32, GetCursorPos) { rect(A0, SCREEN_W / 2, SCREEN_H / 2, 0, 0); RET(1); }
API(USER32, SetCursorPos) { RET(1); }
API(USER32, SetCursor) { RET(0); }
API(USER32, ShowCursor) { RET(0); }
API(USER32, ClipCursor) { RET(1); }
API(USER32, SetCapture) { RET(0); }
API(USER32, ReleaseCapture) { RET(1); }
API(USER32, GetKeyState) { RET(0); }
API(USER32, GetAsyncKeyState) { RET(0); }
API(USER32, GetKeyboardState) { memset(P(A0), 0, 256); RET(1); }
API(USER32, GetKeyboardLayout) { RET(0x04090409); }
API(USER32, MapVirtualKeyW) { RET(0); }
API(USER32, GetDC) { RET(0xDC000001); }
API(USER32, ReleaseDC) { RET(1); }
API(USER32, MonitorFromWindow) { RET(0x30010001); }
API(USER32, MonitorFromPoint) { RET(0x30010001); }
API(USER32, MonitorFromRect) { RET(0x30010001); }
API(USER32, GetMonitorInfoW) { u32u *m = P(A1); rect(A1 + 4, 0, 0, SCREEN_W, SCREEN_H); rect(A1 + 20, 0, 0, SCREEN_W, SCREEN_H); m[9] = 1; if (m[0] >= 104) x_u2w("\\\\.\\DISPLAY1", (wch *)(m + 10), 32); RET(1); }
/* One display adapter with one monitor, one video mode (the screen size). */
API(USER32, EnumDisplayMonitors) {
  static uint32_t r[4];
  r[0] = r[1] = 0; r[2] = SCREEN_W; r[3] = SCREEN_H;
  if (A2) w32_host_call(A2, 0x30010001, A0, (uint64_t)(uintptr_t)r, A3);
  RET(1);
}
static int display_device(uint64_t dev_name_is_set, const char *dev, uint32_t index, const char **name, const char **desc, uint32_t *state, const char **id) {
  if (index) return 0;
  if (!dev_name_is_set) {                        /* the adapter */
    *name = "\\\\.\\DISPLAY1"; *desc = "OpenGL display adapter"; *state = 1 | 4;   /* attached to the desktop, primary */
    *id = "PCI\\VEN_0000&DEV_0000&SUBSYS_00000000&REV_00";
    return 1;
  }
  if (strncasecmp(dev, "\\\\.\\DISPLAY1", 12)) return 0;
  *name = "\\\\.\\DISPLAY1\\Monitor0"; *desc = "Generic PnP Monitor"; *state = 1 | 2;   /* active, attached */
  *id = "MONITOR\\Default_Monitor\\{4d36e96e-e325-11ce-bfc1-08002be10318}\\0000";
  return 1;
}
API(USER32, EnumDisplayDevicesW) {
  const char *name, *desc, *id; uint32_t state;
  if (!display_device(A0, A0 ? x_wtmp(A0) : "", (uint32_t)A1, &name, &desc, &state, &id)) RET(0);
  unsigned char *d = P(A2);
  x_u2w(name, (wch *)(d + 4), 32); x_u2w(desc, (wch *)(d + 68), 128);
  *(u32u *)(d + 324) = state;
  x_u2w(id, (wch *)(d + 328), 128); x_u2w("", (wch *)(d + 584), 128);
  x_log("EnumDisplayDevices -> %s", name);
  RET(1);
}
API(USER32, EnumDisplayDevicesA) {
  const char *name, *desc, *id; uint32_t state;
  if (!display_device(A0, A0 ? (const char *)P(A0) : "", (uint32_t)A1, &name, &desc, &state, &id)) RET(0);
  char *d = P(A2);
  snprintf(d + 4, 32, "%s", name); snprintf(d + 36, 128, "%s", desc);
  *(u32u *)(d + 164) = state;
  snprintf(d + 168, 128, "%s", id); d[296] = 0;
  x_log("EnumDisplayDevices -> %s", name);
  RET(1);
}
API(USER32, EnumDisplaySettingsW) {
  if ((int32_t)A1 > 0) RET(0);
  unsigned char *d = P(A2);
  *(u32u *)(d + 72) |= 0x40000 | 0x80000 | 0x100000 | 0x400000;    /* fields that are valid: depth, width, height, refresh rate */
  *(u32u *)(d + 168) = 32; *(u32u *)(d + 172) = SCREEN_W; *(u32u *)(d + 176) = SCREEN_H; *(u32u *)(d + 180) = 0; *(u32u *)(d + 184) = 60;
  RET(1);
}
API(USER32, EnumDisplaySettingsExW) { imp_USER32_EnumDisplaySettingsW(c); }
API(USER32, ChangeDisplaySettingsW) { RET(0); }
API(USER32, ChangeDisplaySettingsExW) { RET(0); }
API(USER32, SystemParametersInfoW) { RET(1); }
API(USER32, SystemParametersInfoA) { RET(1); }
API(USER32, GetDoubleClickTime) { RET(500); }
API(USER32, RegisterWindowMessageW) { RET(0xC100); }
API(USER32, RegisterWindowMessageA) { RET(0xC100); }
API(USER32, RegisterRawInputDevices) { RET(1); }
API(USER32, GetRawInputDeviceList) { if (A1) *(u32u *)P(A1) = 0; RET(0); }
API(USER32, SetTimer) { RET(1); }
API(USER32, KillTimer) { RET(1); }
API(USER32, CharUpperW) { if (A0 < 0x10000) RET(wupper((uint32_t)A0)); for (wch *p = P(A0); *p; p++) *p = (uint16_t)wupper(*p); RET(A0); }
API(USER32, CharLowerW) { if (A0 < 0x10000) RET(wlower((uint32_t)A0)); for (wch *p = P(A0); *p; p++) *p = (uint16_t)wlower(*p); RET(A0); }
API(USER32, CharNextW) { RET(*(wch *)P(A0) ? A0 + 2 : A0); }
API(USER32, CharNextA) { RET(*(char *)P(A0) ? A0 + 1 : A0); }
API(USER32, IsCharAlphaNumericW) { RET((ctype1((uint32_t)A0 & 0xFFFF) & (0x100 | 4)) != 0); }
API(USER32, GetProcessWindowStation) { RET(0x57530001); }
API(USER32, GetUserObjectInformationW) { RET(0); }
API(USER32, SetProcessDPIAware) { RET(1); }
API(USER32, GetClipboardData) { RET(0); }
API(USER32, OpenClipboard) { RET(0); }
API(USER32, CloseClipboard) { RET(1); }
API(USER32, GetWindowPlacement) { memset((char *)P(A0) + 4, 0, 40); RET(1); }
API(USER32, SetWindowPlacement) { RET(1); }
API(GDI32, GetDeviceCaps) { int i = (int32_t)A1; RET(i == 8 ? SCREEN_W : i == 10 ? SCREEN_H : i == 12 ? 32 : i == 88 || i == 90 ? 96 : i == 116 ? 60 : 0); }
API(GDI32, GetStockObject) { RET(0x570C0001 + A0); }
API(GDI32, DeleteObject) { RET(1); }
API(GDI32, CreateSolidBrush) { RET(0xB2050001); }
API(IMM32, ImmAssociateContext) { RET(0); }
API(IMM32, ImmGetContext) { RET(0); }
API(IMM32, ImmReleaseContext) { RET(1); }
API(IMM32, ImmDisableIME) { RET(1); }
