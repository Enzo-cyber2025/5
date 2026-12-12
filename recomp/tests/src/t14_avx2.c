/* AVX and AVX2 on 256-bit registers, the AVX instructions that have no SSE form (broadcasts, permutes, blends,
 * gathers, masked moves), and the BMI2 shifts. See vcase.h for how a case is run and what is compared.
 * needs-cpu: avx2 fma bmi2 */
#include "vcase.h"

#define RUN(insn) { register void *t_ __asm__("r10") = &tab[32]; __asm__ volatile( \
    "vmovdqu (%%rdi),%%ymm0\n vmovdqu 64(%%rdi),%%ymm1\n vmovdqu 128(%%rdi),%%ymm2\n" \
    "movq (%%rsi),%%r8\n movq 32(%%rsi),%%rdx\n xorl %%r9d,%%r9d\n" \
    insn "\n" \
    "pushfq\n popq %%r9\n movq %%r8,8(%%rsi)\n movq %%r9,16(%%rsi)\n" \
    "vmovdqu %%ymm0,192(%%rdi)\n vmovdqu %%ymm1,256(%%rdi)\n vzeroupper\n" \
    : : "D"(io), "S"(g), "b"(&io[2]), "r"(t_) : "rax", "rcx", "rdx", "r8", "r9", "xmm0", "xmm1", "xmm2", "xmm3", "memory", "cc"); }

#define X0 "%%xmm0"
#define X1 "%%xmm1"
#define X2 "%%xmm2"
#define Y0 "%%ymm0"
#define Y1 "%%ymm1"
#define Y2 "%%ymm2"
#define M "(%%rbx)"

#define Y3(T, op) T(op##_r, #op " " Y2 "," Y1 "," Y0) T(op##_m, #op " " M "," Y1 "," Y0) T(op##_a, #op " " Y0 "," Y1 "," Y0)
#define Y2U(T, op) T(op##_r, #op " " Y1 "," Y0) T(op##_m, #op " " M "," Y0)
#define YI1(T, op, n) T(op##_##n, #op " $" #n "," Y1 "," Y0) T(op##_##n##m, #op " $" #n "," M "," Y0)
#define YI2(T, op, n) T(op##_##n, #op " $" #n "," Y2 "," Y1 "," Y0) T(op##_##n##m, #op " $" #n "," M "," Y1 "," Y0)
#define XI2(T, op, n) T(op##_x##n, #op " $" #n "," X2 "," X1 "," X0) T(op##_x##n##m, #op " $" #n "," M "," X1 "," X0)
#define FMA1(T, op) T(op##_r, #op " " Y2 "," Y1 "," Y0) T(op##_m, #op " " M "," Y1 "," Y0) T(op##_a, #op " " Y0 "," Y1 "," Y0)
#define FMA(T, k) FMA1(T, vfmadd132##k) FMA1(T, vfmadd213##k) FMA1(T, vfmadd231##k) FMA1(T, vfmsub132##k) FMA1(T, vfmsub213##k) FMA1(T, vfmsub231##k) \
                  FMA1(T, vfnmadd132##k) FMA1(T, vfnmadd213##k) FMA1(T, vfnmadd231##k) FMA1(T, vfnmsub132##k) FMA1(T, vfnmsub213##k) FMA1(T, vfnmsub231##k)
#define WIDEN(T, op, sz) T(op##_r, #op " " X1 "," Y0) T(op##_m, #op " " M "," Y0)
/* dot products: which of several NaN operands comes out, and in which element, is left to the processor by the
 * manual (Intel and AMD differ), so NaNs are taken out of the inputs first; NaNs made by the sum itself stay */
#define NONAN(cmp) cmp " " Y1 "," Y1 ",%%ymm3\n vandps %%ymm3," Y1 "," Y1 "\n" cmp " " Y2 "," Y2 ",%%ymm3\n vandps %%ymm3," Y2 "," Y2 "\n vmovups " Y2 "," M "\n"
#define DPS(T, n) T(vdpps_##n, NONAN("vcmpordps") "vdpps $" #n "," Y2 "," Y1 "," Y0) T(vdpps_##n##m, NONAN("vcmpordps") "vdpps $" #n "," M "," Y1 "," Y0) \
                  T(vdpps_x##n, NONAN("vcmpordps") "vdpps $" #n "," X2 "," X1 "," X0) T(vdpps_x##n##m, NONAN("vcmpordps") "vdpps $" #n "," M "," X1 "," X0)
#define DPD(T, n) T(vdppd_x##n, NONAN("vcmpordpd") "vdppd $" #n "," X2 "," X1 "," X0) T(vdppd_x##n##m, NONAN("vcmpordpd") "vdppd $" #n "," M "," X1 "," X0)
/* gathers: the index register is cut down to -16..15 first, the mask is ymm1 (its top bits), the table is at r10 */
#define IDXD "vpsrad $27," Y2 "," Y2 "\n"
#define IDXQ "vpsrad $27," X2 "," X2 "\n vpmovsxdq " X2 "," Y2 "\n"

#define TESTS(T) \
  Y3(T, vaddps) Y3(T, vsubps) Y3(T, vmulps) Y3(T, vdivps) Y3(T, vminps) Y3(T, vmaxps) Y3(T, vaddpd) Y3(T, vsubpd) Y3(T, vmulpd) Y3(T, vdivpd) Y3(T, vminpd) Y3(T, vmaxpd) \
  Y3(T, vandps) Y3(T, vandnps) Y3(T, vorps) Y3(T, vxorps) Y3(T, vandpd) Y3(T, vandnpd) Y3(T, vorpd) Y3(T, vxorpd) \
  Y3(T, vhaddps) Y3(T, vhaddpd) Y3(T, vhsubps) Y3(T, vaddsubps) Y3(T, vaddsubpd) Y3(T, vunpcklps) Y3(T, vunpckhps) Y3(T, vunpcklpd) Y3(T, vunpckhpd) \
  Y3(T, vpand) Y3(T, vpandn) Y3(T, vpor) Y3(T, vpxor) Y3(T, vpaddb) Y3(T, vpaddw) Y3(T, vpaddd) Y3(T, vpaddq) Y3(T, vpsubb) Y3(T, vpsubw) Y3(T, vpsubd) Y3(T, vpsubq) \
  Y3(T, vpaddsb) Y3(T, vpaddusw) Y3(T, vpsubusb) Y3(T, vpsubsw) Y3(T, vpcmpeqb) Y3(T, vpcmpeqw) Y3(T, vpcmpeqd) Y3(T, vpcmpeqq) Y3(T, vpcmpgtb) Y3(T, vpcmpgtw) Y3(T, vpcmpgtd) Y3(T, vpcmpgtq) \
  Y3(T, vpunpcklbw) Y3(T, vpunpckhbw) Y3(T, vpunpcklwd) Y3(T, vpunpckhwd) Y3(T, vpunpckldq) Y3(T, vpunpckhdq) Y3(T, vpunpcklqdq) Y3(T, vpunpckhqdq) \
  Y3(T, vpmullw) Y3(T, vpmulhw) Y3(T, vpmulhuw) Y3(T, vpmulld) Y3(T, vpmuludq) Y3(T, vpmuldq) Y3(T, vpminub) Y3(T, vpmaxub) Y3(T, vpminsw) Y3(T, vpmaxsw) Y3(T, vpminsd) Y3(T, vpmaxud) \
  Y3(T, vpshufb) Y3(T, vpacksswb) Y3(T, vpackuswb) Y3(T, vpackssdw) Y3(T, vpackusdw) Y3(T, vpsadbw) Y3(T, vpmaddwd) Y3(T, vpavgb) Y3(T, vpavgw) \
  Y2U(T, vsqrtps) Y2U(T, vsqrtpd) Y2U(T, vcvtdq2ps) Y2U(T, vcvttps2dq) Y2U(T, vcvtps2dq) \
  T(vcvtdq2pd_r, "vcvtdq2pd " X1 "," Y0) T(vcvtdq2pd_m, "vcvtdq2pd " M "," Y0) T(vcvtps2pd_r, "vcvtps2pd " X1 "," Y0) T(vcvtps2pd_m, "vcvtps2pd " M "," Y0) \
  T(vcvtpd2ps_r, "vcvtpd2ps " Y1 "," X0) T(vcvtpd2ps_m, "vcvtpd2psy " M "," X0) T(vcvttpd2dq_r, "vcvttpd2dq " Y1 "," X0) T(vcvttpd2dq_m, "vcvttpd2dqy " M "," X0) T(vcvtpd2dq_r, "vcvtpd2dq " Y1 "," X0) \
  YI1(T, vpsllw, 3) YI1(T, vpslld, 7) YI1(T, vpsllq, 33) YI1(T, vpsrlw, 15) YI1(T, vpsrld, 1) YI1(T, vpsrlq, 52) YI1(T, vpsraw, 4) YI1(T, vpsrad, 31) YI1(T, vpsrld, 32) \
  T(vpslldq_5, "vpslldq $5," Y1 "," Y0) T(vpsrldq_9, "vpsrldq $9," Y1 "," Y0) \
  T(vpsllq_x, "vpsllq " X2 "," Y1 "," Y0) T(vpsrld_x, "vpsrld " X2 "," Y1 "," Y0) T(vpsraw_x, "vpsraw " X2 "," Y1 "," Y0) T(vpsrlw_xm, "vpsrlw " M "," Y1 "," Y0) \
  YI1(T, vpshufd, 0x4e) YI1(T, vpshuflw, 0x1b) YI1(T, vpshufhw, 0xb1) \
  YI2(T, vshufps, 0x1b) YI2(T, vshufpd, 0x5) YI2(T, vshufpd, 0xa) YI2(T, vshufpd, 0x6) YI2(T, vpalignr, 5) YI2(T, vpalignr, 19) \
  YI2(T, vcmpps, 0) YI2(T, vcmpps, 1) YI2(T, vcmpps, 6) YI2(T, vcmpps, 0x0e) YI2(T, vcmpps, 0x1d) YI2(T, vcmppd, 2) YI2(T, vcmppd, 4) YI2(T, vcmppd, 0x09) YI2(T, vcmppd, 0x13) \
  DPS(T, 0xf1) DPS(T, 0x7f) DPS(T, 0x55) DPS(T, 0xa2) DPS(T, 0xff) DPS(T, 0x31) DPD(T, 0x31) DPD(T, 0x13) DPD(T, 0x22) \
  FMA(T, ps) FMA(T, pd) \
  /* broadcasts */ \
  T(vbroadcastss_ym, "vbroadcastss " M "," Y0) T(vbroadcastss_yr, "vbroadcastss " X1 "," Y0) T(vbroadcastss_xm, "vbroadcastss " M "," X0) T(vbroadcastss_xr, "vbroadcastss " X1 "," X0) \
  T(vbroadcastsd_ym, "vbroadcastsd " M "," Y0) T(vbroadcastsd_yr, "vbroadcastsd " X1 "," Y0) T(vbroadcastf128, "vbroadcastf128 " M "," Y0) T(vbroadcasti128, "vbroadcasti128 " M "," Y0) \
  T(vpbroadcastb_y, "vpbroadcastb " X1 "," Y0) T(vpbroadcastb_xm, "vpbroadcastb " M "," X0) T(vpbroadcastw_y, "vpbroadcastw " X1 "," Y0) T(vpbroadcastw_ym, "vpbroadcastw " M "," Y0) \
  T(vpbroadcastd_y, "vpbroadcastd " X1 "," Y0) T(vpbroadcastd_ym, "vpbroadcastd " M "," Y0) T(vpbroadcastd_x, "vpbroadcastd " X1 "," X0) \
  T(vpbroadcastq_y, "vpbroadcastq " X1 "," Y0) T(vpbroadcastq_ym, "vpbroadcastq " M "," Y0) T(vpbroadcastq_x, "vpbroadcastq " X1 "," X0) \
  /* whole 128-bit halves */ \
  YI2(T, vperm2f128, 0x00) YI2(T, vperm2f128, 0x01) YI2(T, vperm2f128, 0x20) YI2(T, vperm2f128, 0x31) YI2(T, vperm2f128, 0x13) YI2(T, vperm2f128, 0x08) YI2(T, vperm2f128, 0x82) YI2(T, vperm2i128, 0x21) YI2(T, vperm2i128, 0x30) \
  T(vinsertf128_0, "vinsertf128 $0," X2 "," Y1 "," Y0) T(vinsertf128_1, "vinsertf128 $1," X2 "," Y1 "," Y0) T(vinsertf128_1m, "vinsertf128 $1," M "," Y1 "," Y0) T(vinsertf128_0m, "vinsertf128 $0," M "," Y1 "," Y0) \
  T(vinserti128_0, "vinserti128 $0," X2 "," Y1 "," Y0) T(vinserti128_1, "vinserti128 $1," X2 "," Y1 "," Y0) T(vinserti128_same, "vinserti128 $1," X0 "," Y0 "," Y0) \
  T(vextractf128_0, "vextractf128 $0," Y1 "," X0) T(vextractf128_1, "vextractf128 $1," Y1 "," X0) T(vextractf128_1m, "vextractf128 $1," Y1 "," M) T(vextractf128_0m, "vextractf128 $0," Y1 "," M) \
  T(vextracti128_1, "vextracti128 $1," Y1 "," X0) T(vextracti128_0, "vextracti128 $0," Y0 "," X0) T(vextracti128_1m, "vextracti128 $1," Y0 "," M) \
  /* permutes */ \
  Y3(T, vpermps) Y3(T, vpermd) YI1(T, vpermq, 0x1b) YI1(T, vpermq, 0x4e) YI1(T, vpermpd, 0x93) YI1(T, vpermpd, 0x00) \
  Y3(T, vpermilps) YI1(T, vpermilps, 0x1b) YI1(T, vpermilps, 0xd8) Y3(T, vpermilpd) YI1(T, vpermilpd, 0x5) YI1(T, vpermilpd, 0xa) YI1(T, vpermilpd, 0x6) \
  T(vpermilps_x, "vpermilps " X2 "," X1 "," X0) T(vpermilps_xi, "vpermilps $0x39," X1 "," X0) T(vpermilpd_x, "vpermilpd " X2 "," X1 "," X0) T(vpermilpd_xi, "vpermilpd $2," M "," X0) \
  /* widening moves */ \
  WIDEN(T, vpmovsxbw, 16) WIDEN(T, vpmovsxbd, 8) WIDEN(T, vpmovsxbq, 4) WIDEN(T, vpmovsxwd, 16) WIDEN(T, vpmovsxwq, 8) WIDEN(T, vpmovsxdq, 16) \
  WIDEN(T, vpmovzxbw, 16) WIDEN(T, vpmovzxbd, 8) WIDEN(T, vpmovzxbq, 4) WIDEN(T, vpmovzxwd, 16) WIDEN(T, vpmovzxwq, 8) WIDEN(T, vpmovzxdq, 16) \
  /* blends */ \
  YI2(T, vblendps, 0x00) YI2(T, vblendps, 0xa5) YI2(T, vblendps, 0xff) YI2(T, vblendpd, 0x5) YI2(T, vblendpd, 0xa) YI2(T, vpblendw, 0x3c) YI2(T, vpblendw, 0x81) YI2(T, vpblendd, 0x5a) YI2(T, vpblendd, 0xf0) \
  XI2(T, vpblendd, 0x6) XI2(T, vpblendd, 0x9) XI2(T, vblendps, 0x3) XI2(T, vblendpd, 0x2) XI2(T, vpblendw, 0xc3) \
  T(vblendvps_y, "vblendvps " Y2 "," Y1 "," Y0 "," Y0) T(vblendvpd_y, "vblendvpd " Y2 "," M "," Y1 "," Y0) T(vpblendvb_y, "vpblendvb " Y0 "," Y2 "," Y1 "," Y0) \
  T(vblendvps_x, "vblendvps " X2 "," X1 "," X0 "," X0) T(vblendvpd_x, "vblendvpd " X0 "," X2 "," X1 "," X0) T(vpblendvb_x, "vpblendvb " X2 "," M "," X1 "," X0) \
  /* gathers */ \
  T(vgatherdps_y, IDXD "vgatherdps " Y1 ",(%%r10," Y2 ",4)," Y0) T(vgatherdps_yd, IDXD "vgatherdps " Y1 ",24(%%r10," Y2 ",8)," Y0) T(vgatherdps_x, IDXD "vgatherdps " X1 ",(%%r10," X2 ",4)," X0) \
  T(vgatherdpd_y, IDXD "vgatherdpd " Y1 ",(%%r10," X2 ",8)," Y0) T(vgatherdpd_x, IDXD "vgatherdpd " X1 ",-8(%%r10," X2 ",8)," X0) \
  T(vgatherqps_y, IDXQ "vgatherqps " X1 ",(%%r10," Y2 ",4)," X0) T(vgatherqps_x, IDXQ "vgatherqps " X1 ",(%%r10," X2 ",8)," X0) \
  T(vgatherqpd_y, IDXQ "vgatherqpd " Y1 ",(%%r10," Y2 ",8)," Y0) T(vgatherqpd_x, IDXQ "vgatherqpd " X1 ",(%%r10," X2 ",2)," X0) \
  T(vpgatherdd_y, IDXD "vpgatherdd " Y1 ",(%%r10," Y2 ",4)," Y0) T(vpgatherdd_x, IDXD "vpgatherdd " X1 ",4(%%r10," X2 ",1)," X0) T(vpgatherdq_y, IDXD "vpgatherdq " Y1 ",(%%r10," X2 ",8)," Y0) \
  T(vpgatherqd_y, IDXQ "vpgatherqd " X1 ",(%%r10," Y2 ",4)," X0) T(vpgatherqq_y, IDXQ "vpgatherqq " Y1 ",(%%r10," Y2 ",8)," Y0) T(vpgatherqq_x, IDXQ "vpgatherqq " X1 ",(%%r10," X2 ",8)," X0) \
  /* masked loads and stores */ \
  T(vmaskmovps_l, "vmaskmovps " M "," Y1 "," Y0) T(vmaskmovps_s, "vmaskmovps " Y0 "," Y1 "," M) T(vmaskmovpd_l, "vmaskmovpd " M "," Y1 "," Y0) T(vmaskmovpd_s, "vmaskmovpd " Y0 "," Y1 "," M) \
  T(vmaskmovps_xl, "vmaskmovps " M "," X1 "," X0) T(vmaskmovps_xs, "vmaskmovps " X0 "," X1 "," M) T(vpmaskmovd_l, "vpmaskmovd " M "," Y1 "," Y0) T(vpmaskmovd_s, "vpmaskmovd " Y0 "," Y1 "," M) \
  T(vpmaskmovq_l, "vpmaskmovq " M "," Y1 "," Y0) T(vpmaskmovq_s, "vpmaskmovq " Y0 "," Y1 "," M) T(vpmaskmovq_xl, "vpmaskmovq " M "," X1 "," X0) \
  /* to integer registers, moves */ \
  T(vpmovmskb_y, "vpmovmskb " Y1 ",%%r8d") T(vmovmskps_y, "vmovmskps " Y1 ",%%r8d") T(vmovmskpd_y, "vmovmskpd " Y1 ",%%r8d") \
  Y2U(T, vmovaps) Y2U(T, vmovups) Y2U(T, vmovapd) Y2U(T, vmovdqa) Y2U(T, vmovdqu) T(vmovaps_s, "vmovaps " Y1 "," M) T(vmovdqu_s, "vmovdqu " Y0 "," M) T(vmovupd_s, "vmovupd " Y1 "," M) \
  T(mix_sse_avx, "vaddps " Y2 "," Y1 "," Y0 "\n addps " X2 "," X0 "\n vmulps " Y0 "," Y1 "," Y1) T(mix_zero, "vpcmpeqd " Y1 "," Y1 "," Y1 "\n vpxor " X0 "," X0 "," X0 "\n vpsubd " Y1 "," Y0 "," Y0) \
  /* BMI2 shifts: no flags change */ \
  T(shlx64, "shlxq %%rdx,%%r8,%%r8") T(shrx64, "shrxq %%rdx,%%r8,%%r8") T(sarx64, "sarxq %%rdx,%%r8,%%r8") T(shlx32, "shlxl %%edx,%%r8d,%%r8d") T(shrx32, "shrxl %%edx,%%r8d,%%r8d") \
  T(sarx32, "sarxl %%edx,%%r8d,%%r8d") T(shlx64m, "shlxq %%rdx," M ",%%r8") T(sarx32m, "sarxl %%r8d," M ",%%r8d") T(shrx64m, "shrxq %%r8," M ",%%rdx\n movq %%rdx,%%r8") T(sarx_cnt, "movq %%r8,%%rcx\n sarxq %%rcx,%%rdx,%%r8")

#define DEF(name, insn) static NOINLINE void t_##name(void) RUN(insn)
TESTS(DEF)
#define ENT(name, insn) { #name, t_##name },
static const struct vcase tests[] = { TESTS(ENT) };

int test_main(void) { return run_cases(tests, (int)(sizeof(tests) / sizeof(tests[0]))); }
