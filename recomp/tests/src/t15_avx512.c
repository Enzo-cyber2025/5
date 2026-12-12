/* AVX-512 (F, VL, DQ, BW): 512-bit registers, zmm16..31, write masks with merging and zeroing, broadcast memory
 * operands, the mask registers, compares into masks, gathers. See vcase.h for how a case is run.
 * Few machines have these instructions, so the output of the original is also kept in tests/ref.
 * needs-cpu: avx512f avx512vl avx512dq avx512bw fma */
#include "vcase.h"

#define RUN(insn) { register void *t_ __asm__("r10") = &tab[32]; __asm__ volatile( \
    "vmovdqu64 (%%rdi),%%zmm0\n vmovdqu64 64(%%rdi),%%zmm1\n vmovdqu64 128(%%rdi),%%zmm2\n" \
    "movq (%%rsi),%%r8\n movq 32(%%rsi),%%rdx\n kmovq 24(%%rsi),%%k1\n kmovq 32(%%rsi),%%k2\n kmovq (%%rsi),%%k3\n xorl %%r9d,%%r9d\n" \
    insn "\n" \
    "pushfq\n popq %%r9\n movq %%r8,8(%%rsi)\n movq %%r9,16(%%rsi)\n kmovq %%k1,40(%%rsi)\n kmovq %%k2,48(%%rsi)\n kmovq %%k3,56(%%rsi)\n" \
    "vmovdqu64 %%zmm0,192(%%rdi)\n vmovdqu64 %%zmm1,256(%%rdi)\n vzeroupper\n" \
    : : "D"(io), "S"(g), "b"(&io[2]), "r"(t_) : "rax", "rcx", "rdx", "r8", "r9", "xmm0", "xmm1", "xmm2", "xmm3", "memory", "cc"); }

#define X0 "%%xmm0"
#define X1 "%%xmm1"
#define X2 "%%xmm2"
#define Y0 "%%ymm0"
#define Y1 "%%ymm1"
#define Y2 "%%ymm2"
#define Z0 "%%zmm0"
#define Z1 "%%zmm1"
#define Z2 "%%zmm2"
#define M "(%%rbx)"
#define K1 "%{%%k1%}"
#define K1Z "%{%%k1%}%{z%}"
#define K2 "%{%%k2%}"
#define B16 "%{1to16%}"
#define B8 "%{1to8%}"

/* op src2, src1, dst: plain, memory, merging mask, zeroing mask, masked memory, and the 256- and 128-bit masked forms */
#define Z3(T, op) T(op##_r, #op " " Z2 "," Z1 "," Z0) T(op##_m, #op " " M "," Z1 "," Z0) T(op##_k, #op " " Z2 "," Z1 "," Z0 K1) T(op##_kz, #op " " Z2 "," Z1 "," Z0 K1Z) \
                  T(op##_mk, #op " " M "," Z1 "," Z0 K2) T(op##_yk, #op " " Y2 "," Y1 "," Y0 K1) T(op##_xkz, #op " " X2 "," X1 "," X0 K1Z) T(op##_a, #op " " Z0 "," Z1 "," Z0 K1)
#define Z3P(T, op) T(op##_r, #op " " Z2 "," Z1 "," Z0) T(op##_m, #op " " M "," Z1 "," Z0) T(op##_k, #op " " Z2 "," Z1 "," Z0 K1) T(op##_kz, #op " " Z2 "," Z1 "," Z0 K1Z) \
                   T(op##_mk, #op " " M "," Z1 "," Z0 K2) T(op##_yk, #op " " Y2 "," Y1 "," Y0 K1) T(op##_a, #op " " Z0 "," Z1 "," Z0 K1)
#define ZB(T, op, bc) T(op##_b, #op " " M bc "," Z1 "," Z0) T(op##_bk, #op " " M bc "," Z1 "," Z0 K1Z)
#define Z2U(T, op) T(op##_r, #op " " Z1 "," Z0) T(op##_m, #op " " M "," Z0) T(op##_k, #op " " Z1 "," Z0 K1) T(op##_kz, #op " " Z1 "," Z0 K1Z)
#define ZI1(T, op, n) T(op##_##n, #op " $" #n "," Z1 "," Z0) T(op##_##n##m, #op " $" #n "," M "," Z0) T(op##_##n##k, #op " $" #n "," Z1 "," Z0 K1)
#define ZI2(T, op, n) T(op##_##n, #op " $" #n "," Z2 "," Z1 "," Z0) T(op##_##n##m, #op " $" #n "," M "," Z1 "," Z0) T(op##_##n##k, #op " $" #n "," Z2 "," Z1 "," Z0 K1Z)
#define CMPK(T, op, n) T(op##_##n, #op " $" #n "," Z2 "," Z1 ",%%k1") T(op##_##n##m, #op " $" #n "," M "," Z1 ",%%k2") T(op##_##n##k, #op " $" #n "," Z2 "," Z1 ",%%k2" K1) T(op##_##n##y, #op " $" #n "," Y2 "," Y1 ",%%k3")
#define KOP(T, op) T(op##w, #op "w %%k2,%%k1,%%k3") T(op##b, #op "b %%k2,%%k1,%%k3") T(op##d, #op "d %%k2,%%k1,%%k3") T(op##q, #op "q %%k1,%%k2,%%k1")
#define IDXD "vpsrad $27," Z2 "," Z2 "\n"
#define IDXQ "vpsrad $27," Y2 "," Y2 "\n vpmovsxdq " Y2 "," Z2 "\n"

#define TESTS(T) \
  Z3(T, vaddps) Z3(T, vsubps) Z3(T, vmulps) Z3(T, vdivps) Z3(T, vminps) Z3(T, vmaxps) Z3(T, vaddpd) Z3(T, vsubpd) Z3(T, vmulpd) Z3(T, vdivpd) \
  Z3(T, vpaddd) Z3(T, vpaddq) Z3(T, vpsubd) Z3(T, vpsubq) Z3(T, vpandd) Z3(T, vpandq) Z3(T, vpord) Z3(T, vporq) Z3(T, vpxord) Z3(T, vpxorq) Z3(T, vpandnd) Z3(T, vpandnq) \
  Z3(T, vpmulld) Z3(T, vpmuludq) Z3(T, vpunpckldq) Z3(T, vpunpckhqdq) Z3(T, vunpcklps) Z3(T, vunpckhpd) Z3(T, vpminsd) Z3(T, vpmaxud) Z3(T, vpaddb) Z3(T, vpsubw) Z3(T, vpshufb) \
  ZB(T, vaddps, B16) ZB(T, vmulps, B16) ZB(T, vsubpd, B8) ZB(T, vpaddd, B16) ZB(T, vpaddq, B8) ZB(T, vpandd, B16) ZB(T, vpxorq, B8) ZB(T, vdivps, B16) \
  Z2U(T, vmovups) Z2U(T, vmovaps) Z2U(T, vmovupd) Z2U(T, vmovdqu32) Z2U(T, vmovdqa32) Z2U(T, vmovdqu64) Z2U(T, vmovdqa64) Z2U(T, vmovdqu8) Z2U(T, vmovdqu16) \
  T(vmovups_s, "vmovups " Z1 "," M) T(vmovdqu32_s, "vmovdqu32 " Z0 "," M) T(vmovdqa64_s, "vmovdqa64 " Z1 "," M) T(vmovaps_yk, "vmovaps " Y1 "," Y0 K1) T(vmovdqu32_xkz, "vmovdqu32 " X1 "," X0 K1Z) \
  Z2U(T, vsqrtps) Z2U(T, vsqrtpd) Z2U(T, vcvtdq2ps) Z2U(T, vcvttps2dq) Z2U(T, vcvtps2dq) \
  T(vcvtdq2pd_z, "vcvtdq2pd " Y1 "," Z0) T(vcvtdq2pd_zk, "vcvtdq2pd " Y1 "," Z0 K1) T(vcvtps2pd_z, "vcvtps2pd " Y1 "," Z0) T(vcvtps2pd_zm, "vcvtps2pd " M "," Z0) \
  T(vcvtpd2ps_z, "vcvtpd2ps " Z1 "," Y0) T(vcvtpd2ps_zk, "vcvtpd2ps " Z1 "," Y0 K1Z) T(vcvttpd2dq_z, "vcvttpd2dq " Z1 "," Y0) T(vcvtpd2dq_zm, "vcvtpd2dq " M "," Y0) \
  ZI1(T, vpsrld, 5) ZI1(T, vpslld, 9) ZI1(T, vpsrad, 3) ZI1(T, vpsllq, 21) ZI1(T, vpsrlq, 40) ZI1(T, vpshufd, 0x1b) ZI1(T, vpermilps, 0x93) ZI1(T, vpermq, 0x4e) ZI1(T, vpermpd, 0x39) ZI1(T, vpermilpd, 0xa5) \
  T(vpsrld_x, "vpsrld " X2 "," Z1 "," Z0) T(vpsllq_xk, "vpsllq " X2 "," Z1 "," Z0 K1) \
  ZI2(T, vshufps, 0x1b) ZI2(T, vshufpd, 0x5a) ZI2(T, vpalignr, 7) \
  Z3P(T, vpermd) Z3P(T, vpermps) Z3P(T, vpermq) Z3P(T, vpermpd) Z3(T, vpermilps) Z3(T, vpermilpd) \
  Z3(T, vfmadd231ps) Z3(T, vfmadd213ps) Z3(T, vfmadd132pd) Z3(T, vfmsub231ps) Z3(T, vfnmadd213pd) Z3(T, vfnmsub132ps) ZB(T, vfmadd231ps, B16) ZB(T, vfmsub213pd, B8) \
  /* broadcasts, inserts, extracts */ \
  T(vpbroadcastd_r, "vpbroadcastd %%r8d," Z0) T(vpbroadcastq_r, "vpbroadcastq %%r8," Z0) T(vpbroadcastd_rk, "vpbroadcastd %%r8d," Z0 K1) T(vpbroadcastq_rkz, "vpbroadcastq %%r8," Z0 K1Z) \
  T(vpbroadcastd_ry, "vpbroadcastd %%r8d," Y0) T(vpbroadcastb_r, "vpbroadcastb %%r8d," Z0) T(vpbroadcastw_r, "vpbroadcastw %%r8d," Z0) \
  T(vpbroadcastd_x, "vpbroadcastd " X1 "," Z0) T(vpbroadcastq_x, "vpbroadcastq " X1 "," Z0) T(vpbroadcastd_m, "vpbroadcastd " M "," Z0) T(vpbroadcastq_mk, "vpbroadcastq " M "," Z0 K1) \
  T(vpbroadcastb_x, "vpbroadcastb " X1 "," Z0) T(vpbroadcastw_x, "vpbroadcastw " X1 "," Z0) \
  T(vbroadcastss_x, "vbroadcastss " X1 "," Z0) T(vbroadcastss_m, "vbroadcastss " M "," Z0) T(vbroadcastss_xk, "vbroadcastss " X1 "," Z0 K1Z) T(vbroadcastsd_x, "vbroadcastsd " X1 "," Z0) T(vbroadcastsd_mk, "vbroadcastsd " M "," Z0 K1) \
  T(vbroadcastf32x4, "vbroadcastf32x4 " M "," Z0) T(vbroadcasti32x4_k, "vbroadcasti32x4 " M "," Z0 K1) T(vbroadcastf64x4, "vbroadcastf64x4 " M "," Z0) T(vbroadcasti64x4_k, "vbroadcasti64x4 " M "," Z0 K1Z) T(vbroadcasti64x2, "vbroadcasti64x2 " M "," Z0) \
  T(vinserti64x4_0, "vinserti64x4 $0," Y2 "," Z1 "," Z0) T(vinserti64x4_1, "vinserti64x4 $1," Y2 "," Z1 "," Z0) T(vinserti64x4_1m, "vinserti64x4 $1," M "," Z1 "," Z0) T(vinsertf64x4_1k, "vinsertf64x4 $1," Y2 "," Z1 "," Z0 K1) \
  T(vinserti32x4_0, "vinserti32x4 $0," X2 "," Z1 "," Z0) T(vinserti32x4_1, "vinserti32x4 $1," X2 "," Z1 "," Z0) T(vinserti32x4_2, "vinserti32x4 $2," X2 "," Z1 "," Z0) T(vinserti32x4_3m, "vinserti32x4 $3," M "," Z1 "," Z0) \
  T(vinsertf32x4_2k, "vinsertf32x4 $2," X2 "," Z1 "," Z0 K1Z) T(vinserti32x4_y, "vinserti32x4 $1," X2 "," Y1 "," Y0 K1) T(vinsertf64x2_3, "vinsertf64x2 $3," X2 "," Z1 "," Z0) \
  T(vextracti64x4_0, "vextracti64x4 $0," Z1 "," Y0) T(vextracti64x4_1, "vextracti64x4 $1," Z1 "," Y0) T(vextracti64x4_1m, "vextracti64x4 $1," Z1 "," M) T(vextractf64x4_1k, "vextractf64x4 $1," Z1 "," Y0 K1) \
  T(vextracti32x4_0, "vextracti32x4 $0," Z1 "," X0) T(vextracti32x4_1, "vextracti32x4 $1," Z1 "," X0) T(vextracti32x4_2, "vextracti32x4 $2," Z1 "," X0) T(vextracti32x4_3, "vextracti32x4 $3," Z1 "," X0) \
  T(vextractf32x4_3m, "vextractf32x4 $3," Z1 "," M) T(vextracti32x4_2kz, "vextracti32x4 $2," Z1 "," X0 K1Z) T(vextractf64x2_1, "vextractf64x2 $1," Z1 "," X0) T(vextracti32x4_y, "vextracti32x4 $1," Y1 "," X0) \
  T(vpmovzxbd_z, "vpmovzxbd " X1 "," Z0) T(vpmovsxwd_z, "vpmovsxwd " Y1 "," Z0) T(vpmovsxdq_z, "vpmovsxdq " Y1 "," Z0) T(vpmovzxwq_zm, "vpmovzxwq " M "," Z0) T(vpmovsxbq_zk, "vpmovsxbq " X1 "," Z0 K1) T(vpmovzxbw_z, "vpmovzxbw " Y1 "," Z0) \
  /* compares into mask registers */ \
  CMPK(T, vcmpps, 0) CMPK(T, vcmpps, 1) CMPK(T, vcmpps, 2) CMPK(T, vcmpps, 5) CMPK(T, vcmpps, 14) CMPK(T, vcmpps, 0x1d) CMPK(T, vcmppd, 3) CMPK(T, vcmppd, 6) CMPK(T, vcmppd, 13) CMPK(T, vcmppd, 0x18) \
  CMPK(T, vpcmpd, 0) CMPK(T, vpcmpd, 1) CMPK(T, vpcmpd, 2) CMPK(T, vpcmpd, 4) CMPK(T, vpcmpd, 5) CMPK(T, vpcmpd, 6) CMPK(T, vpcmpud, 1) CMPK(T, vpcmpud, 6) CMPK(T, vpcmpq, 2) CMPK(T, vpcmpuq, 5) CMPK(T, vpcmpb, 1) CMPK(T, vpcmpuw, 6) \
  T(vpcmpeqd_k, "vpcmpeqd " Z2 "," Z1 ",%%k1") T(vpcmpeqq_k, "vpcmpeqq " M "," Z1 ",%%k2") T(vpcmpgtd_k, "vpcmpgtd " Z2 "," Z1 ",%%k3") T(vpcmpgtq_kk, "vpcmpgtq " Z2 "," Z1 ",%%k2" K1) T(vpcmpeqb_k, "vpcmpeqb " Z2 "," Z1 ",%%k1") \
  T(vcmpps_b, "vcmpps $2," M B16 "," Z1 ",%%k1") T(vpcmpeqd_b, "vpcmpeqd " M B16 "," Z1 ",%%k2") \
  /* mask registers */ \
  KOP(T, kand) KOP(T, kor) KOP(T, kxor) KOP(T, kxnor) KOP(T, kandn) \
  T(knotw, "knotw %%k1,%%k2") T(knotq, "knotq %%k2,%%k3") T(knotb, "knotb %%k1,%%k1") T(kxnor_all, "kxnorw %%k1,%%k1,%%k1") \
  T(kmovw_kk, "kmovw %%k1,%%k2") T(kmovq_kk, "kmovq %%k2,%%k3") T(kmovw_kr, "kmovw %%k1,%%r8d") T(kmovd_kr, "kmovd %%k2,%%r8d") T(kmovq_kr, "kmovq %%k1,%%r8") T(kmovb_kr, "kmovb %%k2,%%r8d") \
  T(kmovw_rk, "kmovw %%r8d,%%k1") T(kmovd_rk, "kmovd %%r8d,%%k2") T(kmovq_rk, "kmovq %%r8,%%k3") T(kmovb_rk, "kmovb %%r8d,%%k1") \
  T(kmovw_mk, "kmovw " M ",%%k1") T(kmovq_mk, "kmovq " M ",%%k2") T(kmovw_km, "kmovw %%k1," M) T(kmovd_km, "kmovd %%k2," M) T(kmovq_km, "kmovq %%k1," M) T(kmovb_km, "kmovb %%k2," M) \
  T(kortestw, "kortestw %%k2,%%k1") T(kortestb, "kortestb %%k1,%%k1") T(kortestq, "kortestq %%k2,%%k1") T(kortestw_0, "kxorw %%k1,%%k1,%%k1\n kortestw %%k1,%%k1") T(kortestw_1, "kxnorw %%k1,%%k1,%%k1\n kortestw %%k1,%%k1") \
  /* gathers under a mask register: the table is at r10, indexes -16..15 */ \
  T(vgatherdps_z, IDXD "vgatherdps (%%r10," Z2 ",4)," Z0 K1) T(vgatherdps_zd, IDXD "vgatherdps 16(%%r10," Z2 ",8)," Z0 K2) T(vgatherdps_y, IDXD "vgatherdps (%%r10," Y2 ",4)," Y0 K1) \
  T(vgatherdpd_z, IDXD "vgatherdpd (%%r10," Y2 ",8)," Z0 K1) T(vgatherqps_z, IDXQ "vgatherqps (%%r10," Z2 ",4)," Y0 K1) T(vgatherqpd_z, IDXQ "vgatherqpd (%%r10," Z2 ",8)," Z0 K2) \
  T(vpgatherdd_z, IDXD "vpgatherdd (%%r10," Z2 ",4)," Z0 K1) T(vpgatherdq_z, IDXD "vpgatherdq (%%r10," Y2 ",8)," Z0 K1) T(vpgatherqq_z, IDXQ "vpgatherqq -8(%%r10," Z2 ",8)," Z0 K1) T(vpgatherqd_z, IDXQ "vpgatherqd (%%r10," Z2 ",2)," Y0 K2) \
  T(vgather_all, "kxnorw %%k1,%%k1,%%k1\n" IDXD "vgatherdps (%%r10," Z2 ",4)," Z0 K1) \
  /* registers 16..31, and what the three encodings do above their operand size */ \
  T(hi_regs, "vmovdqa64 " Z2 ",%%zmm17\n vmovdqa64 " Z1 ",%%zmm31\n vpaddd %%zmm17,%%zmm31,%%zmm24\n vpsubq %%zmm24,%%zmm17,%%zmm16\n vmovdqa64 %%zmm16," Z0 "\n vmovdqa64 %%zmm24," Z1) \
  T(hi_xmm, "vmovdqa64 " Z2 ",%%zmm20\n vmovdqa64 " Z1 ",%%zmm21\n vaddps %%xmm20,%%xmm21,%%xmm22\n vmulps %%ymm22,%%ymm21,%%ymm23\n vmovdqa64 %%zmm22," Z0 "\n vmovdqa64 %%zmm23," Z1) \
  T(hi_k, "vpcmpgtd %%zmm1,%%zmm2,%%k5\n kmovw %%k5,%%k1\n vmovdqa32 " Z2 ",%%zmm19\n vpaddd %%zmm19,%%zmm1,%%zmm0%{%%k5%}") \
  T(up_vex128, "vpaddd " X2 "," X1 "," X0) T(up_vex256, "vpaddd " Y2 "," Y1 "," Y0) T(up_sse, "paddd " X2 "," X0) T(up_evex128, "vpaddd " X2 "," X1 "," X0 K1) T(up_evex256, "vpaddd " Y2 "," Y1 "," Y0 K1Z) \
  T(up_scalar, "vaddsd " X2 "," X1 "," X0) T(up_fma, "vfmadd231sd " X2 "," X1 "," X0) T(up_zeroupper, "vzeroupper") T(up_zeroall, "vzeroall") T(up_movd, "vmovd %%r8d," X0) T(up_sse_mov, "movaps " X1 "," X0)

#define DEF(name, insn) static NOINLINE void t_##name(void) RUN(insn)
TESTS(DEF)
#define ENT(name, insn) { #name, t_##name },
static const struct vcase tests[] = { TESTS(ENT) };

int test_main(void) { return run_cases(tests, (int)(sizeof(tests) / sizeof(tests[0]))); }
