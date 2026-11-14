#include "a64_emit.h"

/* sf selects the register width: 1 for X (64-bit), 0 for W (32-bit). Every pair
 * of encoders below goes through one of these, so the 32-bit form is by
 * construction the 64-bit form with sf cleared rather than a second constant that
 * could disagree with the first. */
#define SF(sf) ((sf) ? 0x80000000u : 0u)

uint32_t a64_movz_x(unsigned rd, uint16_t imm16) { return a64_movz_w(rd, imm16) | SF(1); }

uint32_t a64_movz_w(unsigned rd, uint16_t imm16)
{
    /* sf=0 opc=10 hw=00 -> 0x52800000, imm16 at bits 20:5, Rd at 4:0 */
    return 0x52800000u | ((uint32_t)imm16 << 5) | (uint32_t)(rd & 31u);
}

static uint32_t addsub_imm(uint32_t base, unsigned rd, unsigned rn, uint16_t imm12)
{
    return base | ((uint32_t)imm12 << 10) |
           ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rd & 31u);
}

uint32_t a64_add_x_imm(unsigned rd, unsigned rn, uint16_t imm12)
{
    /* sf=1 op=0 S=0 shift=00 -> 0x91000000, imm12 at 21:10, Rn 9:5, Rd 4:0 */
    return addsub_imm(0x91000000u, rd, rn, imm12);
}

uint32_t a64_add_w_imm(unsigned rd, unsigned rn, uint16_t imm12)
{ return addsub_imm(0x11000000u, rd, rn, imm12); }

uint32_t a64_sub_w_imm(unsigned rd, unsigned rn, uint16_t imm12)
{ return addsub_imm(0x51000000u, rd, rn, imm12); }

uint32_t a64_subs_w_imm(unsigned rd, unsigned rn, uint16_t imm12)
{ return addsub_imm(0x71000000u, rd, rn, imm12); }

uint32_t a64_adds_w_imm(unsigned rd, unsigned rn, uint16_t imm12)
{ return addsub_imm(0x31000000u, rd, rn, imm12); }

uint32_t a64_ret(void)
{
    /* RET X30: 0xD65F03C0 */
    return 0xD65F03C0u;
}

uint32_t a64_movk_x(unsigned rd, uint16_t imm16, unsigned shift)
{ return a64_movk_w(rd, imm16, shift) | SF(1); }

uint32_t a64_movk_w(unsigned rd, uint16_t imm16, unsigned shift)
{
    /* sf=0 opc=11 -> 0x72800000, hw (shift/16) at bits 22:21 */
    unsigned hw = (shift / 16u) & 3u;
    return 0x72800000u | (hw << 21) | ((uint32_t)imm16 << 5) |
           (uint32_t)(rd & 31u);
}

uint32_t a64_mov_reg(unsigned rd, unsigned rm) { return a64_mov_reg_w(rd, rm) | SF(1); }

uint32_t a64_mov_reg_w(unsigned rd, unsigned rm)
{
    /* ORR (shifted register): sf=0 opc=010 shift=00 N=0 Rm imm6=0 Rn=ZR Rd,
     * the canonical encoding of MOV Wd, Wm. */
    return 0x2A0003E0u | ((uint32_t)(rm & 31u) << 16) | (uint32_t)(rd & 31u);
}

uint32_t a64_sub_x_imm(unsigned rd, unsigned rn, uint16_t imm12)
{
    /* sf=1 op=1 S=0 shift=00 -> 0xD1000000 */
    return addsub_imm(0xD1000000u, rd, rn, imm12);
}

uint32_t a64_blr(unsigned rn)
{
    /* BLR Rn: 0xD63F0000 | Rn<<5 */
    return 0xD63F0000u | ((uint32_t)(rn & 31u) << 5);
}

uint32_t a64_brk(uint16_t imm16)
{ return 0xD4200000u | ((uint32_t)(imm16 & 0xFFFFu) << 5); }

/* Derived from the STP/LDP pre- and post-indexed forms, then decomposed field by
 * field to check: opc=10 (64-bit), 101, V=0, L, imm7 as a signed multiple of 8,
 * Rt2, Rn, Rt.
 *   STP X29,X30,[SP,#-16]! : L=0, imm7 = -2 (0b1111110), Rt2=30, Rn=31, Rt=29
 *   LDP X29,X30,[SP],#16   : L=1, imm7 = +2,               Rt2=30, Rn=31, Rt=29
 * Both words are asserted in the test suite against these values. */
uint32_t a64_stp_frame_push(void) { return a64_stp_pre(29u, 30u, 31u, -16); }
uint32_t a64_ldp_frame_pop(void)  { return a64_ldp_post(29u, 30u, 31u, 16); }

/* ---- the shared load/store derivation ------------------------------------
 *
 * One field layout, six instructions. Writing them as six independent constants
 * is how a wrong one survives review; writing them once and pinning the result
 * against the two words already executed on hardware means a mistake in the
 * layout breaks a named assertion instead of producing plausible garbage.
 *
 *   STP/LDP : opc[31:30]=10 (64-bit) 101[29:27] V=0[26] mode[25:23] L[22]
 *             imm7[21:15] (signed, scaled by 8) Rt2[14:10] Rn[9:5] Rt[4:0]
 *             mode 011 = pre-index, 001 = post-index
 *   STR/LDR : size=11[31:30] 111[29:27] V=0[26] 00[25:24] opc[23:22]
 *             imm9[20:12] (signed bytes) mode[11:10] Rn[9:5] Rt[4:0]
 *             STR opc=00, LDR opc=01; mode 11 = pre-index, 01 = post-index,
 *             00 = unscaled offset (STUR/LDUR)
 */
int a64_pair_range_ok(int off)
{
    return (off % 8) == 0 && off >= -512 && off <= 504;
}

int a64_imm9_range_ok(int off)
{
    return off >= -256 && off <= 255;
}

uint32_t a64_stp_pre(unsigned rt, unsigned rt2, unsigned rn, int off)
{
    uint32_t imm7 = (uint32_t)((off / 8) & 0x7F);
    return (0x80000000u | 0x28000000u)          /* opc=10, 101 */
         | (0x01800000u)                        /* V=0, mode=011 pre-index */
         | (imm7 << 15) | ((uint32_t)(rt2 & 31u) << 10)
         | ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rt & 31u);
}

uint32_t a64_ldp_post(unsigned rt, unsigned rt2, unsigned rn, int off)
{
    uint32_t imm7 = (uint32_t)((off / 8) & 0x7F);
    return (0x80000000u | 0x28000000u)          /* opc=10, 101 */
         | (0x00800000u)                        /* V=0, mode=001 post-index */
         | (0x00400000u)                        /* L=1 */
         | (imm7 << 15) | ((uint32_t)(rt2 & 31u) << 10)
         | ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rt & 31u);
}

uint32_t a64_str_pre(unsigned rt, unsigned rn, int off)
{
    uint32_t imm9 = (uint32_t)(off & 0x1FF);
    return 0xF8000000u                          /* size=11,111,V=0,00,STR */
         | (imm9 << 12) | (0xC00u)              /* mode=11 pre-index */
         | ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rt & 31u);
}

uint32_t a64_ldr_post(unsigned rt, unsigned rn, int off)
{
    uint32_t imm9 = (uint32_t)(off & 0x1FF);
    return 0xF8400000u                          /* size=11,111,V=0,00,LDR */
         | (imm9 << 12) | (0x400u)              /* mode=01 post-index */
         | ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rt & 31u);
}

/* Unscaled-offset load and store: one derivation for every width.
 *
 *   size[31:30] 111[29:27] V=0[26] 00[25:24] opc[23:22] imm9[21:12] 00[11:10] Rn[9:5] Rt[4:0]
 *
 * opc=00 stores, opc=01 loads zero-extending, opc=11 loads sign-extending into a
 * 64-bit Rt. size is the access width: 00 byte, 01 half, 10 word, 11 doubleword.
 * The four 64/32-bit forms this replaces were written out by hand and agreed with
 * each other only by inspection; a single base plus the field positions makes the
 * narrow forms follow from the wide ones that are already pinned by execution.
 */
static uint32_t ls_uns(uint32_t base, unsigned rt, unsigned rn, int off)
{
    uint32_t imm9 = (uint32_t)(off & 0x1FF);
    return base | (imm9 << 12) | ((uint32_t)(rn & 31u) << 5) | (uint32_t)(rt & 31u);
}

uint32_t a64_stur(unsigned rt, unsigned rn, int off)
{ return ls_uns(0xF8000000u, rt, rn, off); }

uint32_t a64_ldur(unsigned rt, unsigned rn, int off)
{ return ls_uns(0xF8400000u, rt, rn, off); }

uint32_t a64_stur_w(unsigned rt, unsigned rn, int off)
{ return ls_uns(0xB8000000u, rt, rn, off); }

uint32_t a64_ldur_w(unsigned rt, unsigned rn, int off)
{ return ls_uns(0xB8400000u, rt, rn, off); }

/* Byte and half. x86-64 has no narrow register file - a byte write leaves the rest
 * of the register alone - while an AArch64 W write zeroes the upper half, so these
 * are only correct for accesses whose destination IS the narrow value: a movzx, a
 * read-modify-write that stores the same width it loaded, and a bounds-checked
 * byte store. They are not a general substitute for a byte write to a wide guest
 * register, which needs a mask and an insert. */
uint32_t a64_sturb(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x38000000u, rt, rn, off); }

uint32_t a64_ldurb(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x38400000u, rt, rn, off); }

uint32_t a64_sturh(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x78000000u, rt, rn, off); }

uint32_t a64_ldurh(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x78400000u, rt, rn, off); }

/* ---- logical shifts and extracts, the whole family as one encoder ----
 *
 * UBFM/SBFM share their layout, so one function covers every logical-shift and
 * bit-extract alias the width conversions need:
 *
 *   sf | opc | 100110 | N | immr | imms | Rn | Rd
 *
 * with N=1 for the 64-bit form and N=0 for the 32-bit one, and opc=10 zeroing the
 * bits outside the field while opc=00 sign-extends from the top of it. Which alias
 * the machine reports is a function of immr and imms, and the ones that matter here
 * are pinned by tests and disassembled:
 *
 *   UBFM Xd,Xn,#0,#7    = UXTB  - movzx from a byte, the low 8 bits kept
 *   UBFM Xd,Xn,#0,#15   = UXTH  - movzx from a half
 *   SBFM Xd,Xn,#0,#7    = SXTB  - movsx from a byte
 *   SBFM Xd,Xn,#0,#15   = SXTH  - movsx from a half
 *   SBFM Xd,Xn,#32,#63  = SXTW  - movsxd
 *   UBFM Xd,Xn,#56,#63  = the byte extracted from bits 56..63, which is how a
 *                         byte-sized arithmetic result gets its flags right: shift
 *                         it to the top of the register, operate there, and every
 *                         flag AArch64 sets is the one x86 would have set for the
 *                         8-bit operation.
 *
 * sf=1 and N=1 are the 64-bit form; the W variants are the same word with both
 * cleared, which zero-extends into the X register exactly as a 32-bit x86 write does.
 */
uint32_t a64_ubfm_x(unsigned rd, unsigned rn, unsigned immr, unsigned imms)
{
    return 0xD3400000u | ((uint32_t)(immr & 63u) << 16) |
           ((uint32_t)(imms & 63u) << 10) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rd & 31u);
}

uint32_t a64_sbfm_x(unsigned rd, unsigned rn, unsigned immr, unsigned imms)
{
    return 0x93400000u | ((uint32_t)(immr & 63u) << 16) |
           ((uint32_t)(imms & 63u) << 10) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rd & 31u);
}

uint32_t a64_ubfm_w(unsigned rd, unsigned rn, unsigned immr, unsigned imms)
{
    return 0x53000000u | ((uint32_t)(immr & 63u) << 16) |
           ((uint32_t)(imms & 63u) << 10) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rd & 31u);
}

uint32_t a64_sbfm_w(unsigned rd, unsigned rn, unsigned immr, unsigned imms)
{
    return 0x13000000u | ((uint32_t)(immr & 63u) << 16) |
           ((uint32_t)(imms & 63u) << 10) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rd & 31u);
}

/* Sign-extending loads into a 64-bit register, which is what movsx and movsxd need.
 * opc is 10 here and NOT 11: opc=11 is the same load with a 32-bit destination, and at
 * size=10 and size=11 it is not an instruction at all. Both mistakes were made once and
 * caught by execution - the 32-bit variant sign-extends into W and leaves the upper half
 * zero, so a test expecting all ones would have failed, and the undefined one SIGILLed
 * the harness outright. The field table is size[31:30] and opc[23:22] with opc=00 store,
 * 01 zero-extending load, 10 sign-extending load into Xt, 11 sign-extending load into Wt. */
uint32_t a64_ldursb(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x38800000u, rt, rn, off); }

uint32_t a64_ldursh(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x78800000u, rt, rn, off); }

uint32_t a64_ldursw(unsigned rt, unsigned rn, int off)
{ return ls_uns(0xB8800000u, rt, rn, off); }

/* The sign-extending loads with a 32-bit destination, opc=11. These exist ONLY for
 * size=00 and size=01: at size=10 the encoding is not an instruction, and at size=11
 * it is a prefetch. A movsx into a 32-bit register has to use these rather than the Xt
 * forms, because an x86 32-bit write zeroes the upper half of the destination and the
 * Xt form would leave the sign extension there. */
uint32_t a64_ldursb_w(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x38C00000u, rt, rn, off); }

uint32_t a64_ldursh_w(unsigned rt, unsigned rn, int off)
{ return ls_uns(0x78C00000u, rt, rn, off); }

uint32_t a64_stp_gstack_push(void) { return a64_stp_pre(14u, 15u, 31u, -16); }
uint32_t a64_ldp_gstack_pop(void)  { return a64_ldp_post(14u, 15u, 31u, 16); }

uint32_t a64_stp_imgbase_push(void) { return a64_stp_pre(19u, 20u, 31u, -16); }
uint32_t a64_ldp_imgbase_pop(void)  { return a64_ldp_post(19u, 20u, 31u, 16); }

/* One derivation for all four, differing only in the size and opc fields, so a
 * 32-bit access cannot silently use a 64-bit encoding. */
static uint32_t ls_reg(uint32_t base, unsigned rt, unsigned rn, unsigned rm)
{
    return base | ((uint32_t)(rm & 31u) << 16) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rt & 31u);
}

uint32_t a64_ldr_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0xF8606800u, rt, rn, rm); }

uint32_t a64_str_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0xF8206800u, rt, rn, rm); }

uint32_t a64_ldr_reg_w(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0xB8606800u, rt, rn, rm); }

uint32_t a64_str_reg_w(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0xB8206800u, rt, rn, rm); }

/* The same size and opc substitution on the register-offset form, so a narrow
 * access can reach a global through X19 + an RVA exactly as a wide one does.
 *   ldrb w0,[x1,x2] = 0x38626820    strb w0,[x1,x2] = 0x38226820
 *   ldrh w0,[x1,x2] = 0x78626820    strh w0,[x1,x2] = 0x78226820
 * against the four wide words already recorded in the header, which differ from
 * these in nothing but the two size bits. */
uint32_t a64_ldrb_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x38606800u, rt, rn, rm); }

uint32_t a64_strb_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x38206800u, rt, rn, rm); }

uint32_t a64_ldrh_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x78606800u, rt, rn, rm); }

uint32_t a64_strh_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x78206800u, rt, rn, rm); }

uint32_t a64_ldrsb_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x38A06800u, rt, rn, rm); }

uint32_t a64_ldrsh_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x78A06800u, rt, rn, rm); }

uint32_t a64_ldrsw_reg(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0xB8A06800u, rt, rn, rm); }

/* The register-offset sign-extending loads with a 32-bit destination, for the reason
 * recorded on the unscaled ones. */
uint32_t a64_ldrsb_reg_w(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x38E06800u, rt, rn, rm); }

uint32_t a64_ldrsh_reg_w(unsigned rt, unsigned rn, unsigned rm)
{ return ls_reg(0x78E06800u, rt, rn, rm); }

/* Shifted-register data processing: sf=1, then opc, then 01011 for ADD/SUB or
 * 01010 for the logical group, shift=00, N, Rm, imm6=0, Rn, Rd.
 *   ADD  op=0 S=0 -> 0x8B000000      SUB  op=1 S=0 -> 0xCB000000
 *   SUBS op=1 S=1 -> 0xEB000000      ANDS opc=11   -> 0xEA000000
 */
static uint32_t dp_reg(uint32_t base, unsigned rd, unsigned rn, unsigned rm)
{
    return base | ((uint32_t)(rm & 31u) << 16) | ((uint32_t)(rn & 31u) << 5) |
           (uint32_t)(rd & 31u);
}

uint32_t a64_add_reg(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0x8B000000u, rd, rn, rm); }

uint32_t a64_sub_reg(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0xCB000000u, rd, rn, rm); }

uint32_t a64_subs_reg(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0xEB000000u, rd, rn, rm); }

uint32_t a64_ands_reg(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0xEA000000u, rd, rn, rm); }

/* The W forms of the same four, differing only in sf. */
uint32_t a64_add_reg_w(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0x0B000000u, rd, rn, rm); }

uint32_t a64_sub_reg_w(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0x4B000000u, rd, rn, rm); }

uint32_t a64_subs_reg_w(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0x6B000000u, rd, rn, rm); }

uint32_t a64_ands_reg_w(unsigned rd, unsigned rn, unsigned rm)
{ return dp_reg(0x6A000000u, rd, rn, rm); }

uint32_t a64_subs_imm(unsigned rd, unsigned rn, uint16_t imm12)
{
    /* sf=1 op=1 S=1 shift=00 -> 0xF1000000 */
    return addsub_imm(0xF1000000u, rd, rn, imm12);
}

uint32_t a64_adds_imm(unsigned rd, unsigned rn, uint16_t imm12)
{
    /* sf=1 op=0 S=1 shift=00 -> 0xB1000000 */
    return addsub_imm(0xB1000000u, rd, rn, imm12);
}

int a64_cond_range_ok(int32_t words)
{
    return words >= -262144 && words <= 262143;   /* signed 19 bits */
}

int a64_b_range_ok(int32_t words)
{
    return words >= -33554432 && words <= 33554431;   /* signed 26 bits */
}

uint32_t a64_b_cond(unsigned cond, int32_t words)
{
    /* 0101 0100 imm19 0 cond -> 0x54000000 */
    return 0x54000000u | (((uint32_t)words & 0x7FFFFu) << 5) | (cond & 0xFu);
}

uint32_t a64_b(int32_t words)
{
    return 0x14000000u | ((uint32_t)words & 0x3FFFFFFu);
}

uint32_t a64_bl(int32_t words)
{
    return 0x94000000u | ((uint32_t)words & 0x3FFFFFFu);
}

int a64_emit(uint32_t *buf, size_t cap, size_t *len, uint32_t insn)
{
    if (!buf || !len || *len + 1u > cap) return 0;
    buf[(*len)++] = insn;
    return 1;
}
