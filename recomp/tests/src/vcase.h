/* Shared by t14_avx2.c and t15_avx512.c: one instruction (or a short sequence) per case, run over a table of
 * inputs; one line per case with a digest of everything it left behind. -DVCASE_VERBOSE prints every run. */
#ifndef VCASE_H
#define VCASE_H
#include "mini.h"

typedef struct { uint64_t q[8]; } V;
static V io[5] __attribute__((aligned(64)));   /* in: vector registers 0 1 2 (io[2] is also the memory operand); out: registers 0 and 1 */
static uint64_t g[8];                          /* in: [0] r8, [3] [4] two more integers; out: [1] r8, [2] flags, [5..7] case-specific */
static uint64_t tab[64] __attribute__((aligned(64)));   /* what the gathers read; r10 points at its middle */

#define QN1 0x7FF8000000000111ull
#define QN2 0xFFF8000000000222ull
#define QN3 0x7FFC000000000333ull
#define SN1 0x7FF0000000000444ull
#define SN2 0xFFF4000000000555ull
#define SN3 0x7FF0000000000666ull
#define INF 0x7FF0000000000000ull
#define NINF 0xFFF0000000000000ull
#define ONE 0x3FF0000000000000ull
#define NZERO 0x8000000000000000ull
static const uint64_t DT[][3] = {
  { 0x3FF8000000000000ull, 0x4004000000000000ull, 0xC00C000000000000ull },
  { 0x3FF0000000000001ull, 0x3FEFFFFFFFFFFFFFull, 0xBFF0000000000000ull },
  { 0x3FB999999999999Aull, 0x4024000000000000ull, 0xBFF0000000000000ull },
  { QN1, QN2, QN3 }, { SN1, QN2, ONE }, { ONE, SN2, QN3 }, { ONE, 0x4000000000000000ull, SN3 }, { SN1, SN2, SN3 },
  { INF, 0, QN3 }, { 0, INF, SN3 }, { INF, 0, ONE }, { INF, ONE, NINF }, { NINF, ONE, NINF },
  { 0, NZERO, 0 }, { NZERO, 0, NZERO }, { NZERO, NZERO, 0 },
  { 0x0000000000000001ull, 0x3FE0000000000000ull, 0x0000000000000001ull },
  { 0x000FFFFFFFFFFFFFull, 0x4000000000000000ull, 0x8000000000000003ull },
  { 0x7FEFFFFFFFFFFFFFull, 0x4000000000000000ull, 0xFFEFFFFFFFFFFFFFull },
  { 0x41DFFFFFFFC00000ull, 0xC1E0000000000000ull, 0x43E0000000000000ull },
  { 0x4004000000000000ull, 0x400C000000000000ull, 0xBFE0000000000000ull },
};
static uint32_t d2f(uint64_t d) {              /* the same special value as a float */
  switch (d) {
    case QN1: return 0x7FC00111u; case QN2: return 0xFFC00222u; case QN3: return 0x7FE00333u;
    case SN1: return 0x7F800444u; case SN2: return 0xFFA00555u; case SN3: return 0x7F800666u;
    case INF: return 0x7F800000u; case NINF: return 0xFF800000u; case 0: return 0; case NZERO: return 0x80000000u;
    case ONE: return 0x3F800000u; case 0x4000000000000000ull: return 0x40000000u;
    case 0x3FF0000000000001ull: return 0x3F800001u; case 0x3FEFFFFFFFFFFFFFull: return 0x3F7FFFFFu; case 0xBFF0000000000000ull: return 0xBF800000u;
    case 0x0000000000000001ull: return 0x00000001u; case 0x000FFFFFFFFFFFFFull: return 0x007FFFFFu; case 0x8000000000000003ull: return 0x80000003u;
    case 0x7FEFFFFFFFFFFFFFull: return 0x7F7FFFFFu; case 0xFFEFFFFFFFFFFFFFull: return 0xFF7FFFFFu;
    case 0x41DFFFFFFFC00000ull: return 0x4F000000u; case 0xC1E0000000000000ull: return 0xCF000000u; case 0x43E0000000000000ull: return 0x5F000000u;
    case 0x4004000000000000ull: return 0x40200000u; case 0x400C000000000000ull: return 0x40600000u; case 0xBFE0000000000000ull: return 0xBF000000u;
    case 0x3FF8000000000000ull: return 0x3FC00000u; case 0xC00C000000000000ull: return 0xC0600000u;
    case 0x3FB999999999999Aull: return 0x3DCCCCCDu; case 0x4024000000000000ull: return 0x41200000u;
    case 0x3FE0000000000000ull: return 0x3F000000u;
    default: return 0x4B800001u;
  }
}
#define ND ((int)(sizeof(DT) / sizeof(DT[0])))
#define NR 6
#define NIN (2 * ND + NR)

static void make_input(int k, uint64_t *seed) {
  static const uint64_t gv[] = { 0, 1, 0xFFFFFFFFFFFFFFFFull, 0x7FFFFFFFull, 0x80000000ull, 0x0020000000000001ull, 0x8000000000000000ull, 0x7FFFFFFFFFFFFFFFull, 0xFFFFFFFF00000005ull };
  for (int r = 0; r < 3; r++) for (int i = 0; i < 8; i++) io[r].q[i] = rng_next(seed);
  if (k < ND) {
    for (int r = 0; r < 3; r++) for (int i = 0; i < 8; i++) io[r].q[i] = DT[(k * (2 * i + 1) + 3 * i) % ND][(r + i) % 3];
  } else if (k < 2 * ND) {
    int j = k - ND;
    for (int r = 0; r < 3; r++) for (int i = 0; i < 8; i++)
      io[r].q[i] = d2f(DT[(j * (2 * i + 1) + i) % ND][(r + i) % 3]) | ((uint64_t)d2f(DT[(j * (2 * i + 3) + 5 * i + 1) % ND][(r + 2 * i + 2) % 3]) << 32);
  }
  g[0] = gv[k % 9] ^ (k >= 9 ? (uint64_t)k << 20 : 0);
  g[3] = rng_next(seed);
  g[4] = rng_next(seed);
  if (k % 7 == 3) g[3] = ~0ull;
  if (k % 7 == 5) g[4] = 0;
  g[1] = g[2] = g[5] = g[6] = g[7] = 0;
  for (int i = 0; i < 8; i++) { io[3].q[i] = 0; io[4].q[i] = 0; }
  for (int i = 0; i < 64; i++) tab[i] = 0x0101010101010101ull * (uint64_t)(i + 1) ^ 0x8040201008040201ull ^ ((uint64_t)i << 56);
}

static uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}

struct vcase { const char *name; void (*fn)(void); };

static int run_cases(const struct vcase *tests, int nt) {
  pf("cases=%d inputs=%d\n", nt, NIN);
  for (int t = 0; t < nt; t++) {
    uint64_t seed = 0x243F6A8885A308D3ull, h = 0x6A09E667F3BCC908ull;
    for (int k = 0; k < NIN; k++) {
      make_input(k, &seed);
      tests[t].fn();
#ifdef VCASE_VERBOSE
      pf("%s %d", tests[t].name, k);
      for (int i = 7; i >= 0; i--) pf("%c%016llx", i == 7 ? ' ' : '.', io[3].q[i]);
      pf(" |");
      for (int i = 7; i >= 0; i--) pf("%c%016llx", i == 7 ? ' ' : '.', io[4].q[i]);
      pf(" m=%016llx.%016llx.%016llx.%016llx r8=%016llx f=%03x g=%llx,%llx,%llx\n", io[2].q[3], io[2].q[2], io[2].q[1], io[2].q[0], g[1], (unsigned)(g[2] & 0x8D5), g[5], g[6], g[7]);
#endif
      for (int i = 0; i < 8; i++) { h = mix(h, io[3].q[i]); h = mix(h, io[4].q[i]); h = mix(h, io[2].q[i]); }
      h = mix(h, g[1]); h = mix(h, g[2] & 0x8D5); h = mix(h, g[5]); h = mix(h, g[6]); h = mix(h, g[7]);
    }
    pf("%s %016llx\n", tests[t].name, h);
  }
  return 0;
}
#endif
