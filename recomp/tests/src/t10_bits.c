/* bit manipulation: scans, counts, byte swaps, rotates, shifts by every count, bit-fields */
#include "mini.h"

static NOINLINE unsigned ctz64(uint64_t v) { return v ? (unsigned)__builtin_ctzll(v) : 64; }
static NOINLINE unsigned clz64(uint64_t v) { return v ? (unsigned)__builtin_clzll(v) : 64; }
static NOINLINE unsigned ctz32(uint32_t v) { return v ? (unsigned)__builtin_ctz(v) : 32; }
static NOINLINE unsigned clz32(uint32_t v) { return v ? (unsigned)__builtin_clz(v) : 32; }
static NOINLINE unsigned pop64(uint64_t v) { return (unsigned)__builtin_popcountll(v); }
static NOINLINE uint64_t rotl64(uint64_t v, unsigned n) { n &= 63; return n ? (v << n) | (v >> (64 - n)) : v; }
static NOINLINE uint64_t rotr64(uint64_t v, unsigned n) { n &= 63; return n ? (v >> n) | (v << (64 - n)) : v; }
static NOINLINE uint32_t rotl32(uint32_t v, unsigned n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
static NOINLINE uint16_t rotl16(uint16_t v, unsigned n) { n &= 15; return (uint16_t)(n ? (v << n) | (v >> (16 - n)) : v); }
static NOINLINE uint8_t rotr8(uint8_t v, unsigned n) { n &= 7; return (uint8_t)(n ? (v >> n) | (v << (8 - n)) : v); }
static NOINLINE uint64_t sh(uint64_t v, unsigned n, int kind) {
  switch (kind) {
    case 0: return v << n;
    case 1: return v >> n;
    case 2: return (uint64_t)((int64_t)v >> n);
    case 3: return (uint32_t)v << (n & 31);
    case 4: return (uint32_t)v >> (n & 31);
    default: return (uint64_t)(int64_t)((int32_t)v >> (n & 31));
  }
}
static NOINLINE int test_bit(const uint32_t *map, unsigned i) { return (map[i >> 5] >> (i & 31)) & 1; }
static NOINLINE void set_bit(uint32_t *map, unsigned i) { map[i >> 5] |= 1u << (i & 31); }
static NOINLINE void flip_bit(uint32_t *map, unsigned i) { map[i >> 5] ^= 1u << (i & 31); }
static NOINLINE uint64_t mulhi(uint64_t a, uint64_t b) { return (uint64_t)(((unsigned __int128)a * b) >> 64); }
static NOINLINE int64_t smulhi(int64_t a, int64_t b) { return (int64_t)(((__int128)a * b) >> 64); }
static NOINLINE uint64_t sext(uint64_t v, int kind) {
  switch (kind) { case 0: return (uint64_t)(int64_t)(int8_t)v; case 1: return (uint64_t)(int64_t)(int16_t)v; case 2: return (uint64_t)(int64_t)(int32_t)v;
                  case 3: return (uint8_t)v; case 4: return (uint16_t)v; default: return (uint32_t)v; }
}
static NOINLINE unsigned select3(unsigned a, unsigned b, unsigned c) { unsigned m = a < b ? a : b; return m < c ? m : c; }
static NOINLINE int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static NOINLINE unsigned absdiff(int a, int b) { return a > b ? (unsigned)a - (unsigned)b : (unsigned)b - (unsigned)a; }
typedef struct Packed { unsigned a : 3; unsigned b : 11; int c : 7; unsigned d : 1; unsigned long long e : 37; int f : 5; } Packed;
static NOINLINE uint64_t fields(Packed *p, uint64_t v) {
  p->a = (unsigned)v; p->b = (unsigned)(v >> 3); p->c = (int)(v >> 14); p->d = (unsigned)(v >> 21); p->e = v >> 22; p->f = (int)(v >> 59);
  p->b += 5; p->c -= 3; p->e ^= 0x155555555ull;
  return (uint64_t)p->a + p->b * 8u + (uint64_t)(int64_t)p->c * 1000 + p->d * 77u + p->e + (uint64_t)(int64_t)p->f * 12345;
}
static NOINLINE uint64_t gray(uint64_t v) { return v ^ (v >> 1); }
static NOINLINE uint64_t morton(uint32_t x, uint32_t y) {
  uint64_t a = x, b = y;
  a = (a | (a << 16)) & 0x0000FFFF0000FFFFull; a = (a | (a << 8)) & 0x00FF00FF00FF00FFull; a = (a | (a << 4)) & 0x0F0F0F0F0F0F0F0Full; a = (a | (a << 2)) & 0x3333333333333333ull; a = (a | (a << 1)) & 0x5555555555555555ull;
  b = (b | (b << 16)) & 0x0000FFFF0000FFFFull; b = (b | (b << 8)) & 0x00FF00FF00FF00FFull; b = (b | (b << 4)) & 0x0F0F0F0F0F0F0F0Full; b = (b | (b << 2)) & 0x3333333333333333ull; b = (b | (b << 1)) & 0x5555555555555555ull;
  return a | (b << 1);
}

int test_main(void) {
  static const uint64_t vals[] = {0, 1, 2, 0x80, 0x8000, 0x80000000ull, 0x100000000ull, 0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 0x00F0000000000F00ull, 0x123456789ABCDEF0ull};
  int nv = sizeof vals / sizeof vals[0];
  for (int i = 0; i < nv; i++) {
    uint64_t v = vals[i];
    pf("%016llx ctz=%u clz=%u ctz32=%u clz32=%u pop=%u bswap=%016llx %08x %04x gray=%016llx\n", v, ctz64(v), clz64(v), ctz32((uint32_t)v), clz32((uint32_t)v), pop64(v),
       __builtin_bswap64(v), __builtin_bswap32((uint32_t)v), __builtin_bswap16((uint16_t)v), gray(v));
  }
  uint64_t h = 0, s = 5;
  for (int k = 0; k < 6; k++) {
    for (unsigned n = 0; n < 64; n++)
      for (int i = 0; i < nv; i++) h = h * 1099511628211ull ^ sh(vals[i] ^ 0x5A5A5A5AA5A5A5A5ull, n, k);
    pf("shift kind %d %016llx\n", k, h);
  }
  h = 0;
  for (unsigned n = 0; n < 70; n++)
    for (int i = 0; i < nv; i++) {
      uint64_t v = vals[i] * 0x9E3779B97F4A7C15ull + 1;
      h = h * 31 + rotl64(v, n) + rotr64(v, n) + rotl32((uint32_t)v, n) + rotl16((uint16_t)v, n) + rotr8((uint8_t)v, n);
    }
  pf("rotates %016llx\n", h);
  static uint32_t map[64];
  for (int i = 0; i < 3000; i++) { unsigned b = (unsigned)(rng_next(&s) % 2048); if (i % 3) set_bit(map, b); else flip_bit(map, b); }
  unsigned on = 0; uint64_t mh = 0;
  for (unsigned i = 0; i < 2048; i++) on += (unsigned)test_bit(map, i);
  for (int i = 0; i < 64; i++) mh = mh * 131 + map[i];
  pf("bitmap on=%u hash=%016llx\n", on, mh);
  h = 0;
  for (int i = 0; i < 5000; i++) {
    uint64_t a = rng_next(&s), b = rng_next(&s);
    h = h * 1099511628211ull ^ mulhi(a, b) ^ (uint64_t)smulhi((int64_t)a, (int64_t)b) ^ sext(a, i % 6) ^ morton((uint32_t)a, (uint32_t)b);
    h += select3((unsigned)a, (unsigned)b, (unsigned)(a >> 32)) + (unsigned)clamp((int)a, -1000, 1000) + absdiff((int)(a >> 40), (int)(b >> 40));
  }
  pf("mixed %016llx\n", h);
  Packed p; h = 0;
  for (int i = 0; i < 2000; i++) h = h * 131 + fields(&p, rng_next(&s));
  pf("bitfields %016llx size=%u\n", h, (unsigned)sizeof(Packed));
  return 0;
}
