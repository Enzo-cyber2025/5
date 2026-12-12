/* byte-level work: copies at every size and alignment, overlapping moves, encoders */
#include "mini.h"

static NOINLINE char *my_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
static NOINLINE int my_strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
static NOINLINE void reverse(char *s) { size_t n = strlen(s); for (size_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; } }
static NOINLINE size_t base64(const uint8_t *in, size_t n, char *out) {
  static const char al[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = al[v >> 18]; out[o++] = al[(v >> 12) & 63];
    out[o++] = i + 1 < n ? al[(v >> 6) & 63] : '='; out[o++] = i + 2 < n ? al[v & 63] : '=';
  }
  out[o] = 0;
  return o;
}
static NOINLINE size_t rle_pack(const uint8_t *in, size_t n, uint8_t *out) {
  size_t o = 0;
  for (size_t i = 0; i < n;) { size_t j = i; while (j < n && in[j] == in[i] && j - i < 255) j++; out[o++] = (uint8_t)(j - i); out[o++] = in[i]; i = j; }
  return o;
}
static NOINLINE size_t rle_unpack(const uint8_t *in, size_t n, uint8_t *out) {
  size_t o = 0;
  for (size_t i = 0; i + 1 < n; i += 2) { memset(out + o, in[i + 1], in[i]); o += in[i]; }
  return o;
}
static NOINLINE int count_words(const char *s, int *longest) {
  int n = 0, cur = 0; *longest = 0;
  for (;; s++) {
    int alpha = (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z');
    if (alpha) cur++; else { if (cur) { n++; if (cur > *longest) *longest = cur; } cur = 0; }
    if (!*s) break;
  }
  return n;
}
static NOINLINE uint64_t sum(const uint8_t *p, size_t n) { uint64_t h = 5381; while (n--) h = h * 33 ^ *p++; return h; }
static NOINLINE void atoi_test(const char *s) {
  int64_t v = 0; int neg = 0;
  while (*s == ' ') s++;
  if (*s == '-') { neg = 1; s++; }
  while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
  pf("[%lld]", neg ? -v : v);
}

static uint8_t a[1024], b[1024], c[2048];
int test_main(void) {
  uint64_t s = 3;
  for (int i = 0; i < 1024; i++) a[i] = (uint8_t)rng_next(&s);
  uint64_t h = 0;
  for (size_t n = 0; n <= 300; n++)
    for (size_t off = 0; off < 9; off += (n < 40 ? 1 : 4)) {
      memset(b, 0xAA, sizeof b);
      memcpy(b + off + 3, a + off, n);
      h = h * 1099511628211ull ^ sum(b, n + 24);
    }
  pf("memcpy sweep %016llx\n", h);
  h = 0;
  for (size_t n = 1; n <= 200; n += 3)
    for (int d = -17; d <= 17; d += 2) {
      memcpy(b, a, 512);
      memmove(b + 100 + d, b + 100, n);
      h = h * 1099511628211ull ^ sum(b, 512);
    }
  pf("memmove sweep %016llx\n", h);
  char buf[128], out[256];
  my_strcpy(buf, "The quick brown fox jumps over the lazy dog");
  int longest, words = count_words(buf, &longest);
  pf("len=%u words=%d longest=%d cmp=%d %d %d\n", (unsigned)strlen(buf), words, longest, my_strcmp(buf, "The quick"), my_strcmp("abc", "abd"), my_strcmp("same", "same"));
  reverse(buf); pf("%s\n", buf);
  for (size_t n = 0; n < 8; n++) { base64((const uint8_t *)"recompiler", n + 3, out); pf("%s ", out); }
  pf("\n");
  base64(a, 150, out); pf("%s\n", out);
  for (int i = 0; i < 600; i++) b[i] = (uint8_t)("aaaabbbcccccccccd"[(i / 7) % 17] + (i > 400));
  size_t pn = rle_pack(b, 600, c), un = rle_unpack(c, pn, c + 1024);
  pf("rle packed=%u unpacked=%u same=%d sum=%016llx\n", (unsigned)pn, (unsigned)un, memcmp(b, c + 1024, 600) == 0, sum(c, pn));
  atoi_test("12345"); atoi_test("  -987654321012"); atoi_test("0"); atoi_test("77abc"); pf("\n");
  pf("%5d|%d|%05u|%x|%X|%8s|%c|%%\n", -42, 7, 99u, 0xBEEFu, 0xbeefu, "pad", 'z');
  return 0;
}
