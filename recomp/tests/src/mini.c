#include "mini.h"

void *memcpy(void *d, const void *s, size_t n) {
  unsigned char *dp = d; const unsigned char *sp = s;
  while (n--) *dp++ = *sp++;
  return d;
}
void *memmove(void *d, const void *s, size_t n) {
  unsigned char *dp = d; const unsigned char *sp = s;
  if (dp < sp) { while (n--) *dp++ = *sp++; }
  else { dp += n; sp += n; while (n--) *--dp = *--sp; }
  return d;
}
void *memset(void *d, int c, size_t n) {
  unsigned char *dp = d;
  while (n--) *dp++ = (unsigned char)c;
  return d;
}
int memcmp(const void *a, const void *b, size_t n) {
  const unsigned char *x = a, *y = b;
  for (; n; n--, x++, y++) if (*x != *y) return *x < *y ? -1 : 1;
  return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static char g_buf[4096];
static uint32_t g_len;
void out_flush(void) {
  uint32_t w = 0;
  if (g_len) WriteFile(GetStdHandle((uint32_t)-11), g_buf, g_len, &w, 0);
  g_len = 0;
}
void out_char(char c) { if (g_len == sizeof g_buf) out_flush(); g_buf[g_len++] = c; }
void out_str(const char *s) { while (*s) out_char(*s++); }
static void out_num(uint64_t v, unsigned base, int width, char pad, int upper) {
  char t[24]; int n = 0;
  const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  do { t[n++] = dig[v % base]; v /= base; } while (v);
  while (n < width) t[n++] = pad;
  while (n) out_char(t[--n]);
}
void out_u64(uint64_t v) { out_num(v, 10, 0, ' ', 0); }
void out_i64(int64_t v) { if (v < 0) { out_char('-'); out_num(0 - (uint64_t)v, 10, 0, ' ', 0); } else out_num((uint64_t)v, 10, 0, ' ', 0); }
void out_hex(uint64_t v, int digits) { out_num(v, 16, digits, '0', 0); }

void pf(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  for (; *fmt; fmt++) {
    if (*fmt != '%') { out_char(*fmt); continue; }
    fmt++;
    char pad = ' '; int width = 0, lng = 0;
    if (*fmt == '0') { pad = '0'; fmt++; }
    while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
    while (*fmt == 'l') { lng++; fmt++; }
    switch (*fmt) {
      case 'd': {
        int64_t v = lng ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
        if (v < 0) { out_char('-'); out_num(0 - (uint64_t)v, 10, width ? width - 1 : 0, pad, 0); }
        else out_num((uint64_t)v, 10, width, pad, 0);
        break;
      }
      case 'u': out_num(lng ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned), 10, width, pad, 0); break;
      case 'x': out_num(lng ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned), 16, width, pad, 0); break;
      case 'X': out_num(lng ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned), 16, width, pad, 1); break;
      case 's': { const char *s = va_arg(ap, const char *); int n = (int)strlen(s); out_str(s); while (n++ < width) out_char(' '); break; }
      case 'c': out_char((char)va_arg(ap, int)); break;
      case '%': out_char('%'); break;
      default: out_char('?'); break;
    }
  }
  va_end(ap);
}

static void out_dec(double v) {
  if (v != v) { out_str("nan"); return; }
  if (v < 0) { out_char('-'); v = -v; }
  if (v > 1e18) { out_str("big"); return; }
  uint64_t ip = (uint64_t)v;
  double fr = v - (double)ip;
  uint64_t fp = (uint64_t)(fr * 1000000.0);
  out_u64(ip); out_char('.'); out_num(fp, 10, 6, '0', 0);
}
void out_f64(double v) {
  uint64_t b; memcpy(&b, &v, 8);
  out_hex(b, 16); out_char('('); out_dec(v); out_char(')');
}
void out_f32(float v) {
  uint32_t b; memcpy(&b, &v, 4);
  out_hex(b, 8); out_char('('); out_dec((double)v); out_char(')');
}

uint64_t rng_next(uint64_t *s) {
  uint64_t x = *s;
  x ^= x << 13; x ^= x >> 7; x ^= x << 17;
  *s = x;
  return x * 0x2545F4914F6CDD1Dull;
}

void entry(void) {
  int r = test_main();
  out_flush();
  ExitProcess((uint32_t)r);
}

/* referenced by some toolchains' runtime support objects even when no thread_local is used */
uint32_t _tls_index;
