/* AVX (the VEX encodings of the SSE instructions), FMA3, a few 256-bit forms and the SSE4.2 string compares.
 * Every case is ONE instruction written out in assembly, run on the same table of inputs: special floating-point
 * values (NaNs with payloads, infinities, zeros, denormals), random bits and short strings. Each case prints one
 * line, a digest over all its runs (-DT13_VERBOSE prints every run instead) of: ymm0 (all 256 bits: the VEX forms must clear the top half, the SSE forms must keep it), a fold of ymm1
 * (a source must not change), the memory operand, r8, ecx and the arithmetic flags.
 * needs-cpu: avx2 fma sse4_2 */
#include "mini.h"

typedef struct { uint64_t q[4]; } V;
static V io[5] __attribute__((aligned(32)));   /* in: ymm0 ymm1 ymm2 (io[2] is also the memory operand); out: ymm0 ymm1 */
static uint64_t g[6];                          /* in: r8, -, -, rax, rdx; out: [1] r8, [2] flags, [5] rcx */

#define RUN(insn) __asm__ volatile( \
    "vmovdqu (%%rdi),%%ymm0\n vmovdqu 32(%%rdi),%%ymm1\n vmovdqu 64(%%rdi),%%ymm2\n" \
    "movq (%%rsi),%%r8\n movq 24(%%rsi),%%rax\n movq 32(%%rsi),%%rdx\n movq %%r8,%%rcx\n xorl %%r9d,%%r9d\n" \
    insn "\n" \
    "pushfq\n popq %%r9\n movq %%r8,8(%%rsi)\n movq %%r9,16(%%rsi)\n movq %%rcx,40(%%rsi)\n" \
    "vmovdqu %%ymm0,96(%%rdi)\n vmovdqu %%ymm1,128(%%rdi)\n vzeroupper\n" \
    : : "D"(io), "S"(g), "b"(&io[2]) : "rax", "rcx", "rdx", "r8", "r9", "xmm0", "xmm1", "xmm2", "memory", "cc")

#define X0 "%%xmm0"
#define X1 "%%xmm1"
#define X2 "%%xmm2"
#define Y0 "%%ymm0"
#define Y1 "%%ymm1"
#define Y2 "%%ymm2"
#define M "(%%rbx)"

/* op src2, src1, dst: register and memory source, and the cases where dst is also a source */
#define S3(T, op) T(op##_r, #op " " X2 "," X1 "," X0) T(op##_m, #op " " M "," X1 "," X0)
#define A3(T, op) T(op##_a, #op " " X0 "," X1 "," X0) T(op##_b, #op " " X2 "," X0 "," X0) T(op##_c, #op " " X1 "," X1 "," X1)
#define U2(T, op) T(op##_r, #op " " X1 "," X0) T(op##_m, #op " " M "," X0)
#define U2R(T, op) T(op##_r, #op " " X1 "," X0)
#define I1(T, op, n) T(op##_##n, #op " $" #n "," X1 "," X0)
#define I2(T, op, n) T(op##_##n, #op " $" #n "," X2 "," X1 "," X0) T(op##_##n##m, #op " $" #n "," M "," X1 "," X0)
#define FMA1(T, op) S3(T, op) T(op##_a, #op " " X0 "," X1 "," X0) T(op##_b, #op " " X2 "," X0 "," X0)
#define FMA(T, k) FMA1(T, vfmadd132##k) FMA1(T, vfmadd213##k) FMA1(T, vfmadd231##k) \
                  FMA1(T, vfmsub132##k) FMA1(T, vfmsub213##k) FMA1(T, vfmsub231##k) \
                  FMA1(T, vfnmadd132##k) FMA1(T, vfnmadd213##k) FMA1(T, vfnmadd231##k) \
                  FMA1(T, vfnmsub132##k) FMA1(T, vfnmsub213##k) FMA1(T, vfnmsub231##k)
#define STR(T, n) T(pcmpistri_##n, "pcmpistri $" #n "," X1 "," X0) T(pcmpistri_##n##m, "pcmpistri $" #n "," M "," X0) \
                  T(pcmpistrm_##n, "pcmpistrm $" #n "," X1 "," X2) T(pcmpestri_##n, "pcmpestri $" #n "," X1 "," X0) \
                  T(pcmpestrm_##n, "pcmpestrm $" #n "," M "," X1)

#define TESTS(T) \
  /* scalar arithmetic */ \
  S3(T, vaddsd) S3(T, vsubsd) S3(T, vmulsd) S3(T, vdivsd) S3(T, vminsd) S3(T, vmaxsd) S3(T, vsqrtsd) \
  S3(T, vaddss) S3(T, vsubss) S3(T, vmulss) S3(T, vdivss) S3(T, vminss) S3(T, vmaxss) S3(T, vsqrtss) \
  A3(T, vsubsd) A3(T, vdivsd) A3(T, vsubss) A3(T, vmulsd) A3(T, vsubpd) A3(T, vpsubd) A3(T, vandnpd) \
  S3(T, vcvtsd2ss) S3(T, vcvtss2sd) A3(T, vcvtsd2ss) \
  /* packed floating point */ \
  S3(T, vaddpd) S3(T, vsubpd) S3(T, vmulpd) S3(T, vdivpd) S3(T, vminpd) S3(T, vmaxpd) \
  S3(T, vaddps) S3(T, vsubps) S3(T, vmulps) S3(T, vdivps) S3(T, vminps) S3(T, vmaxps) \
  S3(T, vandpd) S3(T, vandnpd) S3(T, vorpd) S3(T, vxorpd) S3(T, vandps) S3(T, vandnps) S3(T, vorps) S3(T, vxorps) \
  S3(T, vunpcklpd) S3(T, vunpckhpd) S3(T, vunpcklps) S3(T, vunpckhps) S3(T, vhaddpd) S3(T, vhaddps) S3(T, vaddsubpd) \
  U2(T, vsqrtpd) U2(T, vsqrtps) U2(T, vcvtdq2pd) U2(T, vcvtdq2ps) U2(T, vcvtps2pd) U2(T, vcvttps2dq) U2(T, vcvtps2dq) \
  U2R(T, vcvttpd2dq) U2R(T, vcvtpd2dq) U2R(T, vcvtpd2ps) T(vcvttpd2dq_m, "vcvttpd2dqx " M "," X0) T(vcvtpd2dq_m, "vcvtpd2dqx " M "," X0) \
  U2(T, vmovddup) U2(T, vmovshdup) U2(T, vmovsldup) \
  I2(T, vshufps, 0x1b) I2(T, vshufpd, 2) I2(T, vcmpsd, 1) I2(T, vcmpsd, 4) I2(T, vcmpsd, 0x0d) I2(T, vcmpsd, 0x1a) I2(T, vcmpss, 2) I2(T, vcmpss, 0x0c) \
  I2(T, vcmppd, 5) I2(T, vcmppd, 0x09) I2(T, vcmpps, 0) I2(T, vcmpps, 0x1e) I2(T, vcmppd, 3) I2(T, vcmpps, 7) I2(T, vcmpsd, 0x0b) I2(T, vcmpsd, 0x0f) \
  I2(T, vcmpsd, 8) I2(T, vcmpss, 0x0a) I2(T, vcmpss, 0x0e) I2(T, vcmppd, 6) \
  /* packed integers */ \
  S3(T, vpand) S3(T, vpandn) S3(T, vpor) S3(T, vpxor) S3(T, vpaddb) S3(T, vpaddw) S3(T, vpaddd) S3(T, vpaddq) \
  S3(T, vpsubb) S3(T, vpsubw) S3(T, vpsubd) S3(T, vpsubq) S3(T, vpcmpeqb) S3(T, vpcmpeqw) S3(T, vpcmpeqd) S3(T, vpcmpeqq) \
  S3(T, vpcmpgtb) S3(T, vpcmpgtw) S3(T, vpcmpgtd) S3(T, vpcmpgtq) T(pcmpgtq_sse, "pcmpgtq " X2 "," X0) S3(T, vpunpcklbw) S3(T, vpunpckhbw) S3(T, vpunpcklwd) S3(T, vpunpckhwd) \
  S3(T, vpunpckldq) S3(T, vpunpckhdq) S3(T, vpunpcklqdq) S3(T, vpunpckhqdq) S3(T, vpmullw) S3(T, vpmulld) S3(T, vpmuludq) \
  S3(T, vpminub) S3(T, vpmaxub) S3(T, vpshufb) S3(T, vpacksswb) S3(T, vpackuswb) S3(T, vpsadbw) S3(T, vpmaddwd) S3(T, vpavgb) \
  S3(T, vpsllq) S3(T, vpsrld) S3(T, vpsraw) \
  I1(T, vpsllw, 3) I1(T, vpslld, 7) I1(T, vpsllq, 33) I1(T, vpsrlw, 15) I1(T, vpsrld, 1) I1(T, vpsrlq, 52) I1(T, vpsrlq, 64) I1(T, vpsraw, 4) I1(T, vpsrad, 31) \
  I1(T, vpslldq, 5) I1(T, vpsrldq, 8) I1(T, vpshufd, 0x4e) I1(T, vpshuflw, 0x1b) I1(T, vpshufhw, 0xb1) \
  T(vpshufd_m, "vpshufd $0x93," M "," X0) T(vpsrlq_same, "vpsrlq $11," X0 "," X0) \
  U2(T, vpmovsxdq) U2(T, vpmovzxbw) U2(T, vpmovsxbd) U2(T, vpmovzxwd) \
  /* moves */ \
  U2(T, vmovaps) U2(T, vmovapd) U2(T, vmovdqa) U2(T, vmovdqu) U2(T, vmovups) \
  T(vmovaps_s, "vmovaps " X1 "," M) T(vmovdqu_s, "vmovdqu " X0 "," M) T(vmovdqa_s, "vmovdqa " X1 "," M) \
  T(vmovsd_rr, "vmovsd " X2 "," X1 "," X0) T(vmovsd_l, "vmovsd " M "," X0) T(vmovsd_s, "vmovsd " X1 "," M) T(vmovsd_same, "vmovsd " X0 "," X1 "," X0) \
  T(vmovss_rr, "vmovss " X2 "," X1 "," X0) T(vmovss_l, "vmovss " M "," X0) T(vmovss_s, "vmovss " X1 "," M) \
  T(vmovd_rx, "vmovd %%r8d," X0) T(vmovd_xr, "vmovd " X1 ",%%r8d") T(vmovd_l, "vmovd " M "," X0) T(vmovd_s, "vmovd " X1 "," M) \
  T(vmovq_rx, "vmovq %%r8," X0) T(vmovq_xr, "vmovq " X1 ",%%r8") T(vmovq_l, "vmovq " M "," X0) T(vmovq_s, "vmovq " X1 "," M) T(vmovq_xx, "vmovq " X1 "," X0) \
  T(vmovlhps, "vmovlhps " X2 "," X1 "," X0) T(vmovhlps, "vmovhlps " X2 "," X1 "," X0) \
  T(vmovhpd_l, "vmovhpd " M "," X1 "," X0) T(vmovlpd_l, "vmovlpd " M "," X1 "," X0) T(vmovhpd_s, "vmovhpd " X1 "," M) T(vmovlps_s, "vmovlps " X1 "," M) \
  /* integer <-> floating point, compares, extracts */ \
  T(vcvtsi2sd_32, "vcvtsi2sdl %%r8d," X1 "," X0) T(vcvtsi2sd_64, "vcvtsi2sdq %%r8," X1 "," X0) \
  T(vcvtsi2ss_32, "vcvtsi2ssl %%r8d," X1 "," X0) T(vcvtsi2ss_64, "vcvtsi2ssq %%r8," X1 "," X0) T(vcvtsi2sd_same, "vcvtsi2sdl %%r8d," X0 "," X0) \
  T(vcvttsd2si_32, "vcvttsd2si " X1 ",%%r8d") T(vcvttsd2si_64, "vcvttsd2si " X1 ",%%r8") T(vcvtsd2si_32, "vcvtsd2si " X1 ",%%r8d") T(vcvtsd2si_64, "vcvtsd2si " M ",%%r8") \
  T(vcvttss2si_32, "vcvttss2si " X1 ",%%r8d") T(vcvttss2si_64, "vcvttss2si " M ",%%r8") T(vcvtss2si_32, "vcvtss2si " X1 ",%%r8d") T(vcvtss2si_64, "vcvtss2si " X1 ",%%r8") \
  T(vcomisd_r, "vcomisd " X1 "," X0) T(vcomisd_m, "vcomisd " M "," X0) T(vucomisd_r, "vucomisd " X1 "," X0) T(vucomisd_m, "vucomisd " M "," X0) \
  T(vcomiss_r, "vcomiss " X1 "," X0) T(vcomiss_m, "vcomiss " M "," X0) T(vucomiss_r, "vucomiss " X1 "," X0) T(vucomiss_m, "vucomiss " M "," X0) \
  T(vmovmskpd, "vmovmskpd " X1 ",%%r8d") T(vmovmskps, "vmovmskps " X1 ",%%r8d") T(vpmovmskb, "vpmovmskb " X1 ",%%r8d") \
  T(vpextrw, "vpextrw $5," X1 ",%%r8d") T(vpextrd, "vpextrd $2," X1 ",%%r8d") T(vpextrq, "vpextrq $1," X1 ",%%r8") \
  T(vpinsrw, "vpinsrw $3,%%r8d," X1 "," X0) T(vpinsrd, "vpinsrd $1,%%r8d," X1 "," X0) T(vpinsrq, "vpinsrq $1,%%r8," X1 "," X0) \
  T(vmxcsr, "vstmxcsr " M "\n andl $0xFFC0," M "\n vldmxcsr " M) \
  /* FMA3 */ \
  FMA(T, sd) FMA(T, ss) FMA(T, pd) FMA(T, ps) \
  /* 256 bits, and what the two encodings do to the top half */ \
  T(y_pcmpeqb_r, "vpcmpeqb " Y2 "," Y1 "," Y0) T(y_pcmpeqb_m, "vpcmpeqb " M "," Y1 "," Y0) T(y_pcmpeqw_m, "vpcmpeqw " M "," Y1 "," Y0) \
  T(y_pcmpeqd_r, "vpcmpeqd " Y2 "," Y1 "," Y0) T(y_pxor, "vpxor " Y2 "," Y1 "," Y0) T(y_por_m, "vpor " M "," Y1 "," Y0) T(y_pand, "vpand " Y0 "," Y1 "," Y0) \
  T(y_pminub, "vpminub " Y2 "," Y1 "," Y0) T(y_paddb, "vpaddb " Y2 "," Y0 "," Y0) T(y_psubq, "vpsubq " M "," Y1 "," Y0) T(y_unpck, "vpunpcklbw " Y2 "," Y1 "," Y0) \
  T(y_pslld, "vpslld $9," Y1 "," Y0) T(y_psrlq, "vpsrlq $17," Y0 "," Y0) T(y_pshufd, "vpshufd $0x1b," Y1 "," Y0) \
  T(y_pmovmskb, "vpmovmskb " Y1 ",%%r8d") T(y_movmskpd, "vmovmskpd " Y1 ",%%r8d") T(y_movmskps, "vmovmskps " Y1 ",%%r8d") \
  T(y_mov_rr, "vmovdqa " Y1 "," Y0) T(y_mov_l, "vmovdqa " M "," Y0) T(y_mov_s, "vmovdqu " Y1 "," M) T(y_movaps_l, "vmovups " M "," Y0) \
  T(y_zeroupper, "vzeroupper") T(y_zeroall, "vzeroall") \
  T(y_strlen, "vpxor " X0 "," X0 "," X0 "\n vpcmpeqb " M "," Y0 "," Y0 "\n vpmovmskb " Y0 ",%%r8d\n notl %%r8d\n vzeroupper") \
  T(keep_sse_add, "paddb " X2 "," X0) T(keep_sse_mov, "movaps " X1 "," X0) T(keep_sse_sd, "addsd " X1 "," X0) T(keep_sse_load, "movsd " M "," X0) \
  T(clear_vex_mov, "vmovaps " X0 "," X0) T(clear_vex_sd, "vaddsd " X1 "," X0 "," X0) T(clear_vex_fma, "vfmadd213sd " X2 "," X1 "," X0) T(clear_vex_movd, "vmovd %%r8d," X0) \
  /* SSE4.2 string compares: every aggregation, polarity and output selection */ \
  STR(T, 0x00) STR(T, 0x01) STR(T, 0x04) STR(T, 0x05) STR(T, 0x08) STR(T, 0x09) STR(T, 0x0c) STR(T, 0x0d) STR(T, 0x10) STR(T, 0x14) STR(T, 0x18) STR(T, 0x1c) \
  STR(T, 0x30) STR(T, 0x34) STR(T, 0x38) STR(T, 0x3c) STR(T, 0x40) STR(T, 0x44) STR(T, 0x48) STR(T, 0x4c) STR(T, 0x58) STR(T, 0x7c) STR(T, 0x02) STR(T, 0x06) STR(T, 0x47) STR(T, 0x1b) \
  T(vpcmpistri, "vpcmpistri $0x0c," X1 "," X0) T(vpcmpistrm, "vpcmpistrm $0x44," M "," X2) T(vpcmpestri, "vpcmpestri $0x18," X1 "," X0)

#define DEF(name, insn) static NOINLINE void t_##name(void) { RUN(insn); }
TESTS(DEF)
#define ENT(name, insn) { #name, t_##name },
static const struct { const char *name; void (*fn)(void); } tests[] = { TESTS(ENT) };

/* ---- inputs ---- */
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
  { 0x3FF8000000000000ull, 0x4004000000000000ull, 0xC00C000000000000ull },   /* 1.5 2.5 -3.5 */
  { 0x3FF0000000000001ull, 0x3FEFFFFFFFFFFFFFull, 0xBFF0000000000000ull },   /* 1+ulp, 1-ulp, -1: only a fused multiply gets it right */
  { 0x3FB999999999999Aull, 0x4024000000000000ull, 0xBFF0000000000000ull },   /* 0.1 10 -1 */
  { QN1, QN2, QN3 }, { SN1, QN2, ONE }, { ONE, SN2, QN3 }, { ONE, 0x4000000000000000ull, SN3 }, { SN1, SN2, SN3 },
  { QN1, ONE, SN3 }, { ONE, QN2, SN3 }, { SN1, ONE, QN3 },
  { INF, 0, QN3 }, { 0, INF, SN3 }, { INF, 0, ONE }, { INF, ONE, NINF }, { NINF, ONE, NINF }, { INF, NINF, INF },
  { 0, NZERO, 0 }, { NZERO, 0, NZERO }, { NZERO, NZERO, 0 }, { 0, 0, NZERO },
  { 0x0000000000000001ull, 0x3FE0000000000000ull, 0x0000000000000001ull },   /* denormals */
  { 0x000FFFFFFFFFFFFFull, 0x4000000000000000ull, 0x8000000000000003ull },
  { 0x7FEFFFFFFFFFFFFFull, 0x4000000000000000ull, 0xFFEFFFFFFFFFFFFFull },   /* overflow in the product, cancelled or not */
  { 0x7FEFFFFFFFFFFFFFull, 0x3FF0000000000001ull, 0xFFEFFFFFFFFFFFFFull },
  { 0x41DFFFFFFFC00000ull, 0xC1E0000000000000ull, 0x43E0000000000000ull },   /* 2^31-1, -2^31, 2^63: integer conversion limits */
  { 0x4004000000000000ull, 0x400C000000000000ull, 0xBFE0000000000000ull },   /* 2.5 3.5 -0.5: ties */
  { 0x4340000000000001ull, 0x3FF0000000000000ull, 0x3FE0000000000000ull },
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
static const char *const ST[][3] = {
  { "abc", "xxabcxxabcabc", "a-z" }, { "aeiou", "the quick brown", "fox jumps over" }, { "", "empty needle here", "" },
  { "0123456789abcdef", "0123456789abcdef", "0123456789abcdeX" }, { "az09", "Hello, World 42!", "AZ" }, { "sixteen bytes!!!", "sixteen bytes!!", "s" },
  { "ab", "ababababababababab", "ba" }, { "x", "", "x" },
};
#define ND ((int)(sizeof(DT) / sizeof(DT[0])))
#define NS ((int)(sizeof(ST) / sizeof(ST[0])))
#define NR 4
#define NIN (2 * ND + NR + NS)

static void put_str(V *v, const char *s) {
  uint8_t b[32];
  int i = 0;
  for (; i < 32 && s[i]; i++) b[i] = (uint8_t)s[i];
  for (; i < 32; i++) b[i] = 0;
  memcpy(v, b, 32);
}
static void make_input(int k, uint64_t *seed) {
  static const uint64_t gv[] = { 0, 1, 0xFFFFFFFFFFFFFFFFull, 0x7FFFFFFFull, 0x80000000ull, 0x0020000000000001ull, 0x8000000000000000ull, 0x7FFFFFFFFFFFFFFFull, 0xFFFFFFFF00000005ull };
  for (int r = 0; r < 3; r++) for (int i = 0; i < 4; i++) io[r].q[i] = rng_next(seed);
  if (k < ND) {
    for (int r = 0; r < 3; r++) { io[r].q[0] = DT[k][r]; io[r].q[1] = DT[(k * 5 + 3) % ND][(r + 1) % 3]; }
  } else if (k < 2 * ND) {
    int j = k - ND;
    for (int r = 0; r < 3; r++) {
      io[r].q[0] = d2f(DT[j][r]) | ((uint64_t)d2f(DT[(j * 3 + 1) % ND][(r + 2) % 3]) << 32);
      io[r].q[1] = d2f(DT[(j * 7 + 2) % ND][r]) | ((uint64_t)d2f(DT[(j * 5 + 4) % ND][(r + 1) % 3]) << 32);
    }
  } else if (k >= 2 * ND + NR) {
    int j = k - 2 * ND - NR;
    for (int r = 0; r < 3; r++) put_str(&io[r], ST[j][r]);
  }
  g[0] = gv[k % 9] ^ (k >= 9 ? (uint64_t)k << 20 : 0);
  g[3] = (uint64_t)(int64_t)((k * 5) % 23 - 3);
  g[4] = (uint64_t)(int64_t)((k * 11) % 21 - 2);
  g[1] = g[2] = g[5] = 0;
  io[3] = io[0]; io[4] = io[0];
}

/* One line per case: a digest of everything the case left behind over all the inputs.
 * Built with -DT13_VERBOSE it prints every run instead (8 MB), to find which input disagrees. */
static uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}

int test_main(void) {
  int nt = (int)(sizeof(tests) / sizeof(tests[0]));
  pf("cases=%d inputs=%d\n", nt, NIN);
  for (int t = 0; t < nt; t++) {
    uint64_t seed = 0x243F6A8885A308D3ull, h = 0x6A09E667F3BCC908ull;
    for (int k = 0; k < NIN; k++) {
      make_input(k, &seed);
      tests[t].fn();
#ifdef T13_VERBOSE
      pf("%s %d %016llx%016llx%016llx%016llx %016llx m=%016llx%016llx r8=%016llx c=%08x f=%03x\n", tests[t].name, k,
         io[3].q[3], io[3].q[2], io[3].q[1], io[3].q[0], io[4].q[0] ^ (io[4].q[1] * 3) ^ (io[4].q[2] * 5) ^ (io[4].q[3] * 7),
         io[2].q[1], io[2].q[0], g[1], (unsigned)g[5], (unsigned)(g[2] & 0x8D5));
#endif
      for (int i = 0; i < 4; i++) { h = mix(h, io[3].q[i]); h = mix(h, io[4].q[i]); h = mix(h, io[2].q[i]); }
      h = mix(h, g[1]); h = mix(h, (uint32_t)g[5]); h = mix(h, g[2] & 0x8D5);
    }
    pf("%s %016llx\n", tests[t].name, h);
  }
  return 0;
}
