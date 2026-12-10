/* packed SSE2: integer and floating-point vectors through compiler intrinsics */
#include <emmintrin.h>
#include "mini.h"

static void dump(const char *label, __m128i v) {
  uint64_t q[2];
  _mm_storeu_si128((__m128i *)q, v);
  pf("%s %016llx%016llx\n", label, q[1], q[0]);
}
static void dumpf(const char *label, __m128 v) { dump(label, _mm_castps_si128(v)); }
static void dumpd(const char *label, __m128d v) { dump(label, _mm_castpd_si128(v)); }

static NOINLINE void int_ops(const uint8_t *pa, const uint8_t *pb, int sh) {
  __m128i a = _mm_loadu_si128((const __m128i *)pa), b = _mm_loadu_si128((const __m128i *)pb);
  dump("add8 ", _mm_add_epi8(a, b));     dump("add16", _mm_add_epi16(a, b));   dump("add32", _mm_add_epi32(a, b));   dump("add64", _mm_add_epi64(a, b));
  dump("sub8 ", _mm_sub_epi8(a, b));     dump("sub16", _mm_sub_epi16(a, b));   dump("sub32", _mm_sub_epi32(a, b));   dump("sub64", _mm_sub_epi64(a, b));
  dump("adds8", _mm_adds_epi8(a, b));    dump("addsw", _mm_adds_epi16(a, b));  dump("addu8", _mm_adds_epu8(a, b));   dump("adduw", _mm_adds_epu16(a, b));
  dump("subs8", _mm_subs_epi8(a, b));    dump("subsw", _mm_subs_epi16(a, b));  dump("subu8", _mm_subs_epu8(a, b));   dump("subuw", _mm_subs_epu16(a, b));
  dump("mullo", _mm_mullo_epi16(a, b));  dump("mulhi", _mm_mulhi_epi16(a, b)); dump("mulhu", _mm_mulhi_epu16(a, b)); dump("mulu ", _mm_mul_epu32(a, b));
  dump("madd ", _mm_madd_epi16(a, b));   dump("sad  ", _mm_sad_epu8(a, b));    dump("avg8 ", _mm_avg_epu8(a, b));    dump("avg16", _mm_avg_epu16(a, b));
  dump("min8 ", _mm_min_epu8(a, b));     dump("max8 ", _mm_max_epu8(a, b));    dump("min16", _mm_min_epi16(a, b));   dump("max16", _mm_max_epi16(a, b));
  dump("ceq8 ", _mm_cmpeq_epi8(a, b));   dump("ceq16", _mm_cmpeq_epi16(a, b)); dump("ceq32", _mm_cmpeq_epi32(a, b));
  dump("cgt8 ", _mm_cmpgt_epi8(a, b));   dump("cgt16", _mm_cmpgt_epi16(a, b)); dump("cgt32", _mm_cmpgt_epi32(a, b));
  dump("and  ", _mm_and_si128(a, b));    dump("andn ", _mm_andnot_si128(a, b)); dump("or   ", _mm_or_si128(a, b));   dump("xor  ", _mm_xor_si128(a, b));
  dump("ulo8 ", _mm_unpacklo_epi8(a, b)); dump("uhi8 ", _mm_unpackhi_epi8(a, b)); dump("ulo16", _mm_unpacklo_epi16(a, b)); dump("uhi16", _mm_unpackhi_epi16(a, b));
  dump("ulo32", _mm_unpacklo_epi32(a, b)); dump("uhi32", _mm_unpackhi_epi32(a, b)); dump("ulo64", _mm_unpacklo_epi64(a, b)); dump("uhi64", _mm_unpackhi_epi64(a, b));
  dump("pkss8", _mm_packs_epi16(a, b));  dump("pkus8", _mm_packus_epi16(a, b)); dump("pkssw", _mm_packs_epi32(a, b));
  dump("shufd", _mm_shuffle_epi32(a, 0x1B)); dump("shufl", _mm_shufflelo_epi16(a, 0x93)); dump("shufh", _mm_shufflehi_epi16(b, 0x4E));
  dump("slli ", _mm_slli_epi32(a, 5));   dump("srli ", _mm_srli_epi16(a, 3));  dump("srai ", _mm_srai_epi32(a, 9));  dump("sllq ", _mm_slli_epi64(a, 17));
  dump("bsll ", _mm_slli_si128(a, 5));   dump("bsrl ", _mm_srli_si128(b, 11));
  __m128i cnt = _mm_cvtsi32_si128(sh);
  dump("sllv ", _mm_sll_epi32(a, cnt));  dump("srlv ", _mm_srl_epi64(a, cnt)); dump("srav ", _mm_sra_epi16(a, cnt)); dump("sllw ", _mm_sll_epi16(b, cnt));
  pf("mask=%04x ext=%04x cvt=%08x cvt64=%016llx\n", _mm_movemask_epi8(a), _mm_extract_epi16(b, 5), (unsigned)_mm_cvtsi128_si32(a), (uint64_t)_mm_cvtsi128_si64(b));
  dump("ins  ", _mm_insert_epi16(a, sh * 257, 6)); dump("set64", _mm_cvtsi64_si128((int64_t)0x0123456789ABCDEFll + sh)); dump("movq ", _mm_move_epi64(b));
}
static NOINLINE void float_ops(const float *pa, const float *pb) {
  __m128 a = _mm_loadu_ps(pa), b = _mm_loadu_ps(pb);
  dumpf("addps", _mm_add_ps(a, b)); dumpf("subps", _mm_sub_ps(a, b)); dumpf("mulps", _mm_mul_ps(a, b)); dumpf("divps", _mm_div_ps(a, b));
  dumpf("minps", _mm_min_ps(a, b)); dumpf("maxps", _mm_max_ps(a, b)); dumpf("sqrt ", _mm_sqrt_ps(a));
  dumpf("andps", _mm_and_ps(a, b)); dumpf("andn ", _mm_andnot_ps(a, b)); dumpf("orps ", _mm_or_ps(a, b)); dumpf("xorps", _mm_xor_ps(a, b));
  dumpf("cmpeq", _mm_cmpeq_ps(a, b)); dumpf("cmplt", _mm_cmplt_ps(a, b)); dumpf("cmple", _mm_cmple_ps(a, b)); dumpf("cmpun", _mm_cmpunord_ps(a, b));
  dumpf("cmpne", _mm_cmpneq_ps(a, b)); dumpf("cmpnl", _mm_cmpnlt_ps(a, b)); dumpf("cmpng", _mm_cmpnle_ps(a, b)); dumpf("cmpor", _mm_cmpord_ps(a, b));
  dumpf("shuf ", _mm_shuffle_ps(a, b, 0x9C)); dumpf("unpl ", _mm_unpacklo_ps(a, b)); dumpf("unph ", _mm_unpackhi_ps(a, b));
  dumpf("mvlh ", _mm_movelh_ps(a, b)); dumpf("mvhl ", _mm_movehl_ps(a, b)); dumpf("addss", _mm_add_ss(a, b)); dumpf("sqrss", _mm_sqrt_ss(b));
  dump("cvtt ", _mm_cvttps_epi32(a)); dump("cvt  ", _mm_cvtps_epi32(a)); dumpf("i2ps ", _mm_cvtepi32_ps(_mm_castps_si128(b)));
  dumpd("ps2pd", _mm_cvtps_pd(a));
  pf("mask=%x comi=%d%d%d%d%d%d ss2si=%d %d\n", _mm_movemask_ps(a), _mm_comieq_ss(a, b), _mm_comilt_ss(a, b), _mm_comile_ss(a, b), _mm_comigt_ss(a, b), _mm_comige_ss(a, b), _mm_comineq_ss(a, b), _mm_cvtss_si32(a), _mm_cvttss_si32(b));
}
static NOINLINE void double_ops(const double *pa, const double *pb) {
  __m128d a = _mm_loadu_pd(pa), b = _mm_loadu_pd(pb);
  dumpd("addpd", _mm_add_pd(a, b)); dumpd("subpd", _mm_sub_pd(a, b)); dumpd("mulpd", _mm_mul_pd(a, b)); dumpd("divpd", _mm_div_pd(a, b));
  dumpd("minpd", _mm_min_pd(a, b)); dumpd("maxpd", _mm_max_pd(a, b)); dumpd("sqrt ", _mm_sqrt_pd(a));
  dumpd("cmplt", _mm_cmplt_pd(a, b)); dumpd("cmpeq", _mm_cmpeq_pd(a, b)); dumpd("cmpun", _mm_cmpunord_pd(a, b)); dumpd("cmpnl", _mm_cmpnlt_pd(a, b));
  dumpd("shuf ", _mm_shuffle_pd(a, b, 1)); dumpd("unpl ", _mm_unpacklo_pd(a, b)); dumpd("unph ", _mm_unpackhi_pd(a, b));
  dumpf("pd2ps", _mm_cvtpd_ps(a)); dump("pd2dq", _mm_cvtpd_epi32(a)); dump("tpd2d", _mm_cvttpd_epi32(b)); dumpd("dq2pd", _mm_cvtepi32_pd(_mm_castpd_si128(a)));
  dumpd("addsd", _mm_add_sd(a, b)); dumpd("sqrsd", _mm_sqrt_sd(a, b));
  pf("mask=%x sd2si=%d %lld tsd=%d\n", _mm_movemask_pd(a), _mm_cvtsd_si32(a), (long long)_mm_cvtsd_si64(b), _mm_cvttsd_si32(b));
}
/* a plain loop the compiler is free to auto-vectorise */
static NOINLINE uint32_t dot(const int16_t *x, const int16_t *y, int n) { uint32_t s = 0; for (int i = 0; i < n; i++) s += (uint32_t)(x[i] * y[i]); return s; }
static NOINLINE float fsum(const float *x, int n, float k) { float s = 0; for (int i = 0; i < n; i++) s += x[i] * k + 1.0f; return s; }
static NOINLINE void saxpy(float *y, const float *x, float a, int n) { for (int i = 0; i < n; i++) y[i] = a * x[i] + y[i]; }
static NOINLINE void bytes_add(uint8_t *d, const uint8_t *s, int n) { for (int i = 0; i < n; i++) d[i] = (uint8_t)(d[i] + s[i] * 3); }

int test_main(void) {
  uint64_t s = 0xC0FFEE;
  uint8_t a[16], b[16];
  for (int round = 0; round < 4; round++) {
    for (int i = 0; i < 16; i++) { a[i] = (uint8_t)rng_next(&s); b[i] = (uint8_t)rng_next(&s); }
    if (round == 1) { memcpy(b, a, 8); a[15] = 0x80; b[15] = 0x7F; }
    if (round == 3) { memset(a, 0xFF, 16); memset(b + 8, 0x80, 8); }
    pf("-- int round %d\n", round);
    int_ops(a, b, round * 5 + 1);
  }
  static const float fa[4][4] = {{1.5f, -2.25f, 1e10f, 0.0f}, {3.0f, 3.0f, -0.0f, 1e-20f}, {123456.7f, -0.5f, 2147483648.0f, -7.5f}, {0.5f, 1.5f, 2.5f, -3.5f}};
  static const float fb[4][4] = {{2.5f, 4.0f, -1e10f, 0.0f}, {3.0f, -3.0f, 0.0f, 1e20f}, {0.001f, 0.5f, 1.0f, 2.0f}, {16.0f, 81.0f, 0.25f, 2.0f}};
  for (int i = 0; i < 4; i++) { pf("-- float round %d\n", i); float_ops(fa[i], fb[i]); }
  float nanv[4], infv[4] = {1.0f, 2.0f, 3.0f, 4.0f};
  uint32_t nb[4] = {0x7FC00000u, 0x7F800000u, 0xFF800000u, 0x7FA00001u};
  memcpy(nanv, nb, 16);
  pf("-- float specials\n"); float_ops(nanv, infv); float_ops(infv, nanv);
  static const double da[3][2] = {{1.5, -2.25}, {1e300, 4.0}, {2147483647.5, -0.5}}, db[3][2] = {{0.1, 0.2}, {1e300, -9.0}, {3.5, 2.5}};
  for (int i = 0; i < 3; i++) { pf("-- double round %d\n", i); double_ops(da[i], db[i]); }
  static int16_t x[257], y[257]; static float f[257], g[257]; static uint8_t u[300], v[300];
  for (int i = 0; i < 257; i++) { x[i] = (int16_t)rng_next(&s); y[i] = (int16_t)rng_next(&s); f[i] = (float)(int)(rng_next(&s) % 2001) / 8.0f - 100.0f; g[i] = (float)i * 0.25f; }
  for (int i = 0; i < 300; i++) { u[i] = (uint8_t)rng_next(&s); v[i] = (uint8_t)rng_next(&s); }
  saxpy(g, f, 1.75f, 257); bytes_add(u, v, 300);
  uint64_t h = 0; for (int i = 0; i < 300; i++) h = h * 131 + u[i];
  pf("dot=%08x ", dot(x, y, 257)); out_f32(fsum(f, 257, 0.5f)); out_char(' '); out_f32(g[100]); out_char(' '); out_f32(g[256]); pf(" bytes=%016llx\n", h);
  return 0;
}
