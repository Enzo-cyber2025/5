/* integer arithmetic at every width: add/sub with carries, mul/div, shifts, comparisons */
#include "mini.h"

static NOINLINE uint64_t mix8(uint8_t a, uint8_t b) {
  uint8_t s = a + b, d = a - b, m = a * b, q = b ? a / b : 0xEE, r = b ? a % b : 0xDD;
  int8_t sa = (int8_t)a, sb = (int8_t)b;
  int8_t sq = sb && !(sa == -128 && sb == -1) ? sa / sb : 0x55, sr = sb && !(sa == -128 && sb == -1) ? sa % sb : 0x44;
  return s | ((uint64_t)d << 8) | ((uint64_t)m << 16) | ((uint64_t)q << 24) | ((uint64_t)r << 32) | ((uint64_t)(uint8_t)sq << 40) | ((uint64_t)(uint8_t)sr << 48) | ((uint64_t)(sa < sb) << 56) | ((uint64_t)(a < b) << 57);
}
static NOINLINE uint64_t mix16(uint16_t a, uint16_t b) {
  uint16_t s = a + b, d = a - b, m = a * b, q = b ? a / b : 0xEEEE;
  int16_t sa = (int16_t)a, sb = (int16_t)b;
  int16_t sq = sb && !(sa == -32768 && sb == -1) ? sa / sb : 0x5555;
  return s ^ ((uint64_t)d << 16) ^ ((uint64_t)m << 32) ^ ((uint64_t)q << 48) ^ (uint16_t)sq ^ ((uint64_t)(sa <= sb) << 63);
}
static NOINLINE uint64_t mix32(uint32_t a, uint32_t b) {
  uint32_t s = a + b, d = a - b, m = a * b, q = b ? a / b : 0xEEEEEEEE, r = b ? a % b : 0xDDDDDDDD;
  int32_t sa = (int32_t)a, sb = (int32_t)b;
  int32_t sq = sb && !(sa == INT32_MIN && sb == -1) ? sa / sb : 0x55555555, sr = sb && !(sa == INT32_MIN && sb == -1) ? sa % sb : 0x44444444;
  uint64_t wide = (uint64_t)a * b;
  int64_t swide = (int64_t)sa * sb;
  return s ^ ((uint64_t)d << 7) ^ ((uint64_t)m << 13) ^ ((uint64_t)q << 19) ^ ((uint64_t)r << 29) ^ ((uint64_t)(uint32_t)sq << 3) ^ ((uint64_t)(uint32_t)sr << 31) ^ wide ^ (uint64_t)swide ^ ((uint64_t)(sa > sb) << 62);
}
static NOINLINE uint64_t mix64(uint64_t a, uint64_t b) {
  uint64_t s = a + b, d = a - b, m = a * b, q = b ? a / b : 0xEEEEEEEEEEEEEEEEull, r = b ? a % b : 0xDDDDDDDDDDDDDDDDull;
  int64_t sa = (int64_t)a, sb = (int64_t)b;
  int64_t sq = sb && !(sa == INT64_MIN && sb == -1) ? sa / sb : 0x5555555555555555ll, sr = sb && !(sa == INT64_MIN && sb == -1) ? sa % sb : 0x4444444444444444ll;
  unsigned __int128 w = (unsigned __int128)a * b;
  __int128 sw = (__int128)sa * sb;
  return s ^ (d << 1 | d >> 63) ^ m ^ q ^ (r << 5) ^ (uint64_t)sq ^ (uint64_t)sr ^ (uint64_t)(w >> 64) ^ (uint64_t)(sw >> 64) ^ ((uint64_t)(sa >= sb) << 61);
}
/* 256-bit add/sub: exercises adc/sbb chains */
static NOINLINE void add256(uint64_t *r, const uint64_t *a, const uint64_t *b) {
  unsigned __int128 c = 0;
  for (int i = 0; i < 4; i++) { c += (unsigned __int128)a[i] + b[i]; r[i] = (uint64_t)c; c >>= 64; }
}
static NOINLINE void sub256(uint64_t *r, const uint64_t *a, const uint64_t *b) {
  uint64_t borrow = 0;
  for (int i = 0; i < 4; i++) {
    uint64_t t = a[i] - b[i], t2 = t - borrow;
    borrow = (a[i] < b[i]) | (t < borrow);
    r[i] = t2;
  }
}
static NOINLINE void mul256(uint64_t *r, const uint64_t *a, uint64_t k) {
  unsigned __int128 c = 0;
  for (int i = 0; i < 4; i++) { c += (unsigned __int128)a[i] * k; r[i] = (uint64_t)c; c >>= 64; }
}
static NOINLINE uint64_t shifts(uint64_t v, unsigned n) {
  uint64_t a = v << (n & 63), b = v >> (n & 63), c = (uint64_t)((int64_t)v >> (n & 63));
  uint32_t d = (uint32_t)v << (n & 31), e = (uint32_t)v >> (n & 31), f = (uint32_t)((int32_t)v >> (n & 31));
  uint16_t g = (uint16_t)((uint16_t)v << (n & 15)), h = (uint16_t)((int16_t)v >> (n & 15));
  uint8_t i = (uint8_t)((uint8_t)v << (n & 7)), j = (uint8_t)((int8_t)v >> (n & 7));
  return a ^ b ^ c ^ d ^ ((uint64_t)e << 32) ^ f ^ ((uint64_t)g << 16) ^ ((uint64_t)h << 40) ^ ((uint64_t)i << 8) ^ ((uint64_t)j << 56);
}

int test_main(void) {
  uint64_t s = 0x9E3779B97F4A7C15ull, acc8 = 0, acc16 = 0, acc32 = 0, acc64 = 0, accs = 0;
  static const uint64_t edge[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000ull, 0xFFFFFFFFull,
                                  0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 3, 10, 0x100};
  int ne = sizeof edge / sizeof edge[0];
  for (int i = 0; i < ne; i++)
    for (int j = 0; j < ne; j++) {
      uint64_t a = edge[i], b = edge[j];
      acc8 = acc8 * 31 + mix8((uint8_t)a, (uint8_t)b);
      acc16 = acc16 * 31 + mix16((uint16_t)a, (uint16_t)b);
      acc32 = acc32 * 31 + mix32((uint32_t)a, (uint32_t)b);
      acc64 = acc64 * 31 + mix64(a, b);
    }
  pf("edge  %016llx %016llx %016llx %016llx\n", acc8, acc16, acc32, acc64);
  for (int i = 0; i < 20000; i++) {
    uint64_t a = rng_next(&s), b = rng_next(&s);
    if ((i & 7) == 0) b &= 0xFF;
    if ((i & 15) == 3) a = b;
    acc8 = acc8 * 1099511628211ull + mix8((uint8_t)a, (uint8_t)b);
    acc16 = acc16 * 1099511628211ull + mix16((uint16_t)a, (uint16_t)b);
    acc32 = acc32 * 1099511628211ull + mix32((uint32_t)a, (uint32_t)b);
    acc64 = acc64 * 1099511628211ull + mix64(a, b);
    accs = accs * 1099511628211ull + shifts(a, (unsigned)b);
    if (i % 2500 == 0) pf("step %5d %016llx %016llx %016llx %016llx %016llx\n", i, acc8, acc16, acc32, acc64, accs);
  }
  pf("final %016llx %016llx %016llx %016llx %016llx\n", acc8, acc16, acc32, acc64, accs);
  uint64_t x[4] = {0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull, 1, 0}, y[4] = {1, 0, 0xFFFFFFFFFFFFFFFFull, 0x7FFFFFFFFFFFFFFFull}, z[4];
  for (int i = 0; i < 6; i++) {
    add256(z, x, y); pf("add256 %016llx%016llx%016llx%016llx\n", z[3], z[2], z[1], z[0]);
    sub256(x, z, x); pf("sub256 %016llx%016llx%016llx%016llx\n", x[3], x[2], x[1], x[0]);
    mul256(y, z, 0x100000001B3ull + (uint64_t)i); pf("mul256 %016llx%016llx%016llx%016llx\n", y[3], y[2], y[1], y[0]);
  }
  /* factorials and a collatz walk: plain loops and branches */
  uint64_t f = 1;
  for (int i = 1; i <= 20; i++) { f *= (uint64_t)i; if (i % 5 == 0) pf("%d! = %llu\n", i, f); }
  uint64_t n = 837799, steps = 0, peak = 0;
  while (n != 1) { n = (n & 1) ? 3 * n + 1 : n / 2; steps++; if (n > peak) peak = n; }
  pf("collatz steps=%llu peak=%llu\n", steps, peak);
  int64_t neg = -1234567890123ll;
  pf("signed %lld %lld %lld %d %d\n", neg / 1000, neg % 1000, neg >> 7, (int)(neg < 0), -2147483647 - 1);
  return 0;
}
