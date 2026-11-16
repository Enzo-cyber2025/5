/* x87: the few forms 64-bit programs still use (loads, stores, 80-bit conversion, integer conversion, stack bookkeeping) */
#include "mini.h"

static NOINLINE void d2t(const double *in, unsigned char *out) { __asm__ volatile("fldl (%0)\n\tfstpt (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void t2d(const unsigned char *in, double *out) { __asm__ volatile("fldt (%0)\n\tfstpl (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void f2d(const float *in, double *out) { __asm__ volatile("flds (%0)\n\tfstpl (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void d2f(const double *in, float *out) { __asm__ volatile("fldl (%0)\n\tfstps (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void i2d(const int64_t *in, double *out) { __asm__ volatile("fildll (%0)\n\tfstpl (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void d2i(const double *in, int64_t *out) { __asm__ volatile("fldl (%0)\n\tfistpll (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void d2i32(const double *in, int32_t *out) { __asm__ volatile("fldl (%0)\n\tfistpl (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE void d2it(const double *in, int64_t *out) { __asm__ volatile("fldl (%0)\n\tfisttpll (%1)" : : "r"(in), "r"(out) : "memory", "st"); }
static NOINLINE unsigned juggle(const double *a, const double *b, double *o) {
  unsigned short sw = 0;
  __asm__ volatile("fldl (%1)\n\tfldl (%2)\n\tfld %%st(1)\n\tfxch %%st(2)\n\tfstpl (%3)\n\tfstpl 8(%3)\n\tfchs\n\tfabs\n\tfchs\n\tfstl 16(%3)\n\tfstp %%st(0)\n\tfldz\n\tfld1\n\tfstpl 24(%3)\n\tfstpl 32(%3)\n\t"
                   "ffree %%st(0)\n\tffree %%st(7)\n\tfnclex\n\tfnstsw %%ax"
                   : "=a"(sw) : "r"(a), "r"(b), "r"(o) : "memory", "st", "st(1)", "st(2)");
  return sw & 0x3F;
}
/* the loop the C library's fmod uses: repeat fprem while the status word says "not finished" */
static NOINLINE void rem(const double *x, const double *y, double *o) {
  __asm__ volatile("fldl (%1)\n\tfldl (%0)\n\tfnclex\n1:\tfprem\n\tfnstsw %%ax\n\tandw $0x400, %%ax\n\tcmpw $0x400, %%ax\n\tje 1b\n\tfstpl (%2)\n\tfstp %%st(0)"
                   : : "r"(x), "r"(y), "r"(o) : "memory", "ax", "cc", "st", "st(1)");
}
static NOINLINE unsigned remq(const double *x, const double *y, double *o) {   /* quotient bits of a one-step fprem */
  unsigned short sw = 0;
  __asm__ volatile("fldl (%2)\n\tfldl (%1)\n\tfnclex\n\tfprem\n\tfnstsw %%ax\n\tfstpl (%3)\n\tfstp %%st(0)"
                   : "=a"(sw) : "r"(x), "r"(y), "r"(o) : "memory", "cc", "st", "st(1)");
  return sw & 0x4700;
}
/* SSE4.1 widening moves and a variable blend, written as instructions so the build needs no extra flags */
static NOINLINE void widen(const void *in, uint64_t *o) {
  __asm__ volatile("movdqu (%0), %%xmm1\n\tpmovsxdq %%xmm1, %%xmm0\n\tmovdqu %%xmm0, (%1)\n\tpmovzxwd %%xmm1, %%xmm0\n\tmovdqu %%xmm0, 16(%1)\n\t"
                   "pmovzxbd 5(%0), %%xmm0\n\tmovdqu %%xmm0, 32(%1)\n\tpmovsxwd 6(%0), %%xmm0\n\tmovdqu %%xmm0, 48(%1)\n\tpmovsxbw %%xmm1, %%xmm0\n\tmovdqu %%xmm0, 64(%1)\n\t"
                   "pmovzxdq 4(%0), %%xmm0\n\tmovdqu %%xmm0, 80(%1)\n\tmovdqu 8(%0), %%xmm0\n\tmovdqu (%0), %%xmm2\n\tmovdqu 16(%0), %%xmm3\n\tblendvpd %%xmm0, %%xmm3, %%xmm2\n\tmovdqu %%xmm2, 96(%1)"
                   : : "r"(in), "r"(o) : "memory", "xmm0", "xmm1", "xmm2", "xmm3");
}
/* fxsave / fxrstor the way a sound mixer uses them: save the state, change MXCSR and registers, put it all back.
 * Plus the two SSE3 moves that duplicate every other float. */
static unsigned char fx_area[512] __attribute__((aligned(16)));
static NOINLINE void fxs(const void *in, uint32_t *o) {
  __asm__ volatile("movdqu (%0), %%xmm5\n\tmovdqu 16(%0), %%xmm14\n\tfxsave (%2)\n\tpxor %%xmm5, %%xmm5\n\tpxor %%xmm14, %%xmm14\n\t"
                   "ldmxcsr 32(%0)\n\tstmxcsr (%1)\n\tfxrstor (%2)\n\tstmxcsr 4(%1)\n\tmovdqu %%xmm5, 8(%1)\n\tmovdqu %%xmm14, 24(%1)\n\t"
                   "movsldup (%0), %%xmm5\n\tmovdqu %%xmm5, 40(%1)\n\tmovdqu 16(%0), %%xmm14\n\tmovshdup %%xmm14, %%xmm5\n\tmovdqu %%xmm5, 56(%1)"
                   : : "r"(in), "r"(o), "r"(fx_area) : "memory", "xmm5", "xmm14");
}
/* SSE3 sums of neighbours and the SSE4.1 signed 32x32 -> 64 multiply */
static NOINLINE void hsum(const void *in, uint32_t *o) {
  __asm__ volatile("movups (%0), %%xmm1\n\tmovups 16(%0), %%xmm2\n\tmovaps %%xmm1, %%xmm0\n\thaddps %%xmm2, %%xmm0\n\tmovups %%xmm0, (%1)\n\t"
                   "movaps %%xmm1, %%xmm0\n\thsubps %%xmm2, %%xmm0\n\tmovups %%xmm0, 16(%1)\n\tmovaps %%xmm1, %%xmm0\n\taddsubps %%xmm2, %%xmm0\n\tmovups %%xmm0, 32(%1)\n\t"
                   "movdqu 32(%0), %%xmm0\n\tmovdqu 48(%0), %%xmm3\n\tpmuldq %%xmm3, %%xmm0\n\tmovdqu %%xmm0, 48(%1)\n\t"
                   "movupd 64(%0), %%xmm0\n\tmovupd 80(%0), %%xmm3\n\thaddpd %%xmm3, %%xmm0\n\tmovupd %%xmm0, 64(%1)\n\t"
                   "movupd 64(%0), %%xmm0\n\thsubpd %%xmm3, %%xmm0\n\tmovupd %%xmm0, 80(%1)\n\tmovupd 64(%0), %%xmm0\n\taddsubpd %%xmm3, %%xmm0\n\tmovupd %%xmm0, 96(%1)"
                   : : "r"(in), "r"(o) : "memory", "xmm0", "xmm1", "xmm2", "xmm3");
}
static uint64_t bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static double from(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

int test_main(void) {
  static const uint64_t ds[] = {0, 0x8000000000000000ull, 0x3FF0000000000000ull, 0xBFF8000000000000ull, 0x400921FB54442D18ull, 0x7FEFFFFFFFFFFFFFull,
                                0x0010000000000000ull, 0x000FFFFFFFFFFFFFull, 0x0000000000000001ull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
                                0x7FF8000000000000ull, 0x41DFFFFFFFC00000ull, 0xC1E0000000000000ull, 0x43E0000000000000ull, 0x3FE0000000000000ull,
                                0x4004000000000000ull, 0x400C000000000000ull, 0xC004000000000000ull, 0x3FDFFFFFFFFFFFFFull, 0x47EFFFFFE0000000ull, 0x36A0000000000000ull};
  for (unsigned i = 0; i < sizeof ds / sizeof ds[0]; i++) {
    double v = from(ds[i]), back = 0; unsigned char t[10]; float f = 0; int64_t n = 0, nt = 0; int32_t n32 = 0;
    d2t(&v, t); t2d(t, &back); d2f(&v, &f); d2i(&v, &n); d2it(&v, &nt); d2i32(&v, &n32);
    uint32_t fu; memcpy(&fu, &f, 4);
    uint64_t m; uint16_t se; memcpy(&m, t, 8); memcpy(&se, t + 8, 2);
    pf("%016llx ext=%04x:%016llx back=%016llx f=%08x i=%016llx it=%016llx i32=%08x\n", ds[i], (unsigned)se, m, bits(back), fu, (uint64_t)n, (uint64_t)nt, (uint32_t)n32);
  }
  /* 80-bit values that do not fit a double: rounding to nearest even, overflow, underflow */
  static const struct { uint16_t se; uint64_t m; } ts[] = {
    {0x3FFF, 0x8000000000000400ull}, {0x3FFF, 0x8000000000000401ull}, {0x3FFF, 0x8000000000000C00ull}, {0x3FFF, 0x80000000000003FFull},
    {0x3FFF, 0xFFFFFFFFFFFFFFFFull}, {0xBFFE, 0xAAAAAAAAAAAAAAABull}, {0x4000, 0xC90FDAA22168C235ull}, {0x43FF, 0x8000000000000000ull},
    {0x7FFE, 0xFFFFFFFFFFFFFFFFull}, {0x7FFF, 0x8000000000000000ull}, {0xFFFF, 0x8000000000000000ull}, {0x7FFF, 0xC000000000000001ull},
    {0x0000, 0x0000000000000000ull}, {0x8000, 0x0000000000000000ull}, {0x3C01, 0x8000000000000000ull}, {0x4033, 0x8000000000000800ull}};
  for (unsigned i = 0; i < sizeof ts / sizeof ts[0]; i++) {
    unsigned char t[10]; double d = 0;
    memcpy(t, &ts[i].m, 8); memcpy(t + 8, &ts[i].se, 2);
    t2d(t, &d);
    pf("ext %04x:%016llx -> %016llx\n", (unsigned)ts[i].se, ts[i].m, bits(d));
  }
  static const uint32_t fs[] = {0, 0x80000000u, 0x3F800000u, 0x40490FDBu, 0x7F7FFFFFu, 0x00800000u, 0x00000001u, 0x7F800000u, 0xFF800000u, 0xC2F70000u};
  for (unsigned i = 0; i < sizeof fs / sizeof fs[0]; i++) {
    float f; double d = 0; memcpy(&f, &fs[i], 4);
    f2d(&f, &d);
    pf("f %08x -> %016llx\n", fs[i], bits(d));
  }
  static const int64_t is[] = {0, 1, -1, 1234567890123ll, -9007199254740993ll, 9007199254740993ll, 0x7FFFFFFFFFFFFFFFll, INT64_MIN, 4611686018427387905ll};
  for (unsigned i = 0; i < sizeof is / sizeof is[0]; i++) {
    double d = 0;
    i2d(&is[i], &d);
    pf("i %016llx -> %016llx\n", (uint64_t)is[i], bits(d));
  }
  double a = 1.5, b = -2.25, o[5] = {0, 0, 0, 0, 0};
  unsigned sw = juggle(&a, &b, o);
  pf("juggle %016llx %016llx %016llx %016llx %016llx flags=%x\n", bits(o[0]), bits(o[1]), bits(o[2]), bits(o[3]), bits(o[4]), sw);
  static const double rs[][2] = {{10.5, 3.0}, {-10.5, 3.0}, {10.5, -3.0}, {1e15, 7.0}, {5.0, 0.3}, {0.1, 3.0}, {123456789.125, 0.001}, {7.0, 7.0},
                                 {6.283185307179586, 1.5707963267948966}, {-0.0, 2.0}, {1e300, 3.5}, {1.7976931348623157e308, 1e-300}, {3.0, 1e308}, {27.0, 4.0}};
  for (unsigned i = 0; i < sizeof rs / sizeof rs[0]; i++) {
    double r = 0; rem(&rs[i][0], &rs[i][1], &r);
    pf("rem %016llx %016llx -> %016llx\n", bits(rs[i][0]), bits(rs[i][1]), bits(r));
  }
  for (unsigned i = 0; i < 10; i++) {
    double r = 0; unsigned q = remq(&rs[i][0], &rs[i][1], &r);
    pf("remq %u -> %016llx q=%04x\n", i, bits(r), q);
  }
  static const unsigned char wi[32] = {0x01, 0x80, 0xFE, 0x7F, 0xF0, 0xFF, 0xFF, 0x8F, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0,
                                       0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00};
  uint64_t wo[14]; memset(wo, 0, sizeof wo);
  widen(wi, wo);
  for (unsigned i = 0; i < 14; i += 2) pf("widen %u: %016llx %016llx\n", i / 2, wo[i + 1], wo[i]);
  {
    static const uint32_t in[9] = {0x11111111, 0x22222222, 0x33333333, 0x44444444, 0x55555555, 0x66666666, 0x77777777, 0x88888888, 0x9FC0};
    uint32_t o[18]; uint32_t mx, m5[4], m14[4];
    memset(o, 0, sizeof o);
    fxs(in, o);
    memcpy(&mx, fx_area + 24, 4); memcpy(m5, fx_area + 160 + 16 * 5, 16); memcpy(m14, fx_area + 160 + 16 * 14, 16);
    pf("fxsave: mxcsr inside %04x, after restore %04x, record %04x, xmm5 %08x %08x %08x %08x, xmm14 %08x %08x %08x %08x\n", o[0], o[1], mx, m5[0], m5[1], m5[2], m5[3], m14[0], m14[1], m14[2], m14[3]);
    pf("fxrstor: xmm5 %08x %08x %08x %08x, xmm14 %08x %08x %08x %08x\n", o[2], o[3], o[4], o[5], o[6], o[7], o[8], o[9]);
    pf("movsldup %08x %08x %08x %08x movshdup %08x %08x %08x %08x\n", o[10], o[11], o[12], o[13], o[14], o[15], o[16], o[17]);
  }
  {
    struct { float a[4], b[4]; int32_t m[4], n[4]; double d[2], e[2]; } in = {{1.5f, 2.25f, -3.0f, 1e10f}, {0.125f, -7.5f, 1e-3f, 4.0f},
      {-123456789, 7, 2000000000, -1}, {987654321, 9, -2000000000, 5}, {1.5, -2.75}, {1e100, 3.0}};
    uint32_t o[28];
    memset(o, 0, sizeof o);
    hsum(&in, o);
    pf("haddps %08x %08x %08x %08x hsubps %08x %08x %08x %08x addsubps %08x %08x %08x %08x\n", o[0], o[1], o[2], o[3], o[4], o[5], o[6], o[7], o[8], o[9], o[10], o[11]);
    pf("pmuldq %08x%08x %08x%08x\n", o[13], o[12], o[15], o[14]);
    pf("haddpd %08x%08x %08x%08x hsubpd %08x%08x %08x%08x addsubpd %08x%08x %08x%08x\n", o[17], o[16], o[19], o[18], o[21], o[20], o[23], o[22], o[25], o[24], o[27], o[26]);
  }
  return 0;
}
