/* MAP_ANONYMOUS lives behind __USE_MISC in glibc, which -std=c11 turns off. On
 * glibc 2.36 it is hidden and this file does not compile; on the aarch64 runner's
 * 2.39 it is exposed and it does, so the failure only ever appeared on one host.
 * Asking for the default feature set removes the dependency. */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

/* Execute machine code this program wrote itself.
 *
 * This is the verification method for the ARM64 emitter, established before the
 * emitter exists: an encoder cannot be validated by inspection alone, because a
 * wrong encoding still looks like a plausible word. What settles it is emitting
 * into an executable page and running it. That needs a real ARM64 host or a
 * user-mode emulator, which is why this test exists and is guarded by ISA.
 *
 * The encodings here are hand-derived from the ARMv8-A encoding tables and
 * pinned by assertion, so this file doubles as the seed of the emitter's encoder
 * and as a record of where each constant came from.
 *
 * On a non-ARM64 host the test reports a skip rather than passing silently: CI
 * greps for the "EXECUTED ON aarch64" line and fails without it, so a job that
 * quietly ran nothing cannot look green.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "a64_emit.h"
#include <stdlib.h>

#if defined(__aarch64__)
#include <sys/mman.h>
#include <unistd.h>
#endif

static int checks, failures;

#define CHECK(cond, ...) do { \
    checks++; \
    if (!(cond)) { failures++; printf("  FAIL line %d: ", __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); } \
} while (0)

/* ---------------------------------------------------------------- encodings
 * MOVZ (64-bit):  sf=1 opc=10 100101 hw imm16 Rd
 *                 -> 0xD2800000 | (imm16 << 5) | Rd
 * ADD  (imm, 64): sf=1 op=0 S=0 100010 sh imm12 Rn Rd
 *                 -> 0x91000000 | (imm12 << 10) | (Rn << 5) | Rd
 * RET:            1101011 0010 11111 000000 Rn(=30)
 *                 -> 0xD65F03C0
 */
static uint32_t enc_movz_x(uint8_t rd, uint16_t imm)
{
    return 0xD2800000u | ((uint32_t)imm << 5) | rd;
}

static uint32_t enc_add_x_imm(uint8_t rd, uint8_t rn, uint16_t imm)
{
    return 0x91000000u | ((uint32_t)imm << 10) | ((uint32_t)rn << 5) | rd;
}

static uint32_t enc_ret(void) { return 0xD65F03C0u; }

static void test_encodings_are_what_the_manual_says(void)
{
    printf("hand-derived encodings\n");
    CHECK(enc_movz_x(0, 42) == 0xD2800540u, "movz x0,#42 = 0x%08X, expected 0xD2800540",
          enc_movz_x(0, 42));
    CHECK(enc_movz_x(0, 1) == 0xD2800020u, "movz x0,#1 = 0x%08X", enc_movz_x(0, 1));
    CHECK(enc_movz_x(1, 0) == 0xD2800001u, "movz x1,#0 = 0x%08X", enc_movz_x(1, 0));
    CHECK(enc_add_x_imm(0, 0, 2) == 0x91000800u, "add x0,x0,#2 = 0x%08X, expected 0x91000800",
          enc_add_x_imm(0, 0, 2));
    CHECK(enc_add_x_imm(2, 1, 0x10) == 0x91004022u,
          "add x2,x1,#0x10 = 0x%08X, expected 0x91004022", enc_add_x_imm(2, 1, 0x10));
    CHECK(enc_ret() == 0xD65F03C0u, "ret = 0x%08X", enc_ret());

    /* BRK #imm16 is 1101_0100_001 | imm16<<5 | 00000, so BRK #0 is 0xD4200000 and
     * the guest-out-of-bounds tag 0x9F1E shifts to 0x13E3C0, giving 0xD433E3C0.
     * Pinned against those literals rather than against a local enc_brk(): the
     * emitter is the thing under test here, and a helper that shares its expression
     * would only prove the function agrees with itself. */
    CHECK(a64_brk(0) == 0xD4200000u, "brk #0 = 0x%08X, expected 0xD4200000",
          a64_brk(0));
    CHECK(a64_brk(A64_BRK_GUEST_OOB) == 0xD433E3C0u,
          "brk #0x9F1E = 0x%08X, expected 0xD433E3C0", a64_brk(A64_BRK_GUEST_OOB));

    /* The narrow unscaled forms, pinned against literals derived from the field
     * positions rather than against the emitter's own expression - a helper that
     * shares the derivation only proves the function agrees with itself, which is the
     * mistake the BRK literals above were written to avoid. Each differs from a wide
     * form already executed by this file in nothing but the size and opc fields:
     *   ldurb w0,[x1] = 0x38400020   sturb w0,[x1] = 0x38000020
     *   ldurh w0,[x1] = 0x78400020   sturh w0,[x1] = 0x78000020
     *   ldursb x0,[x1] = 0x38800020  ldursh x0,[x1] = 0x78800020
     *   ldursw x0,[x1] = 0xB8800020
     * The sign-extending loads are opc=10. opc=11 is the Wt variant and at size 10 and
     * 11 it is undefined, which reached CI as a SIGILL in this very harness before the
     * encodings were checked against a disassembler.
     */
    CHECK(a64_ldurb(0, 1, 0) == 0x38400020u, "ldurb w0,[x1] = 0x%08X", a64_ldurb(0,1,0));
    CHECK(a64_sturb(0, 1, 0) == 0x38000020u, "sturb w0,[x1] = 0x%08X", a64_sturb(0,1,0));
    CHECK(a64_ldurh(0, 1, 0) == 0x78400020u, "ldurh w0,[x1] = 0x%08X", a64_ldurh(0,1,0));
    CHECK(a64_sturh(0, 1, 0) == 0x78000020u, "sturh w0,[x1] = 0x%08X", a64_sturh(0,1,0));
    CHECK(a64_ldursb(0, 1, 0) == 0x38800020u, "ldursb x0,[x1] = 0x%08X", a64_ldursb(0,1,0));
    CHECK(a64_ldursh(0, 1, 0) == 0x78800020u, "ldursh x0,[x1] = 0x%08X", a64_ldursh(0,1,0));
    CHECK(a64_ldursw(0, 1, 0) == 0xB8800020u, "ldursw x0,[x1] = 0x%08X", a64_ldursw(0,1,0));
    /* The offset has to reach the imm9 field at bits 21:12, and a negative one has
     * to wrap into it rather than be rejected: -8 is 0x1F8 in nine bits. */
    CHECK(a64_ldurb(0, 15, -8) == 0x385F81E0u,
          "ldurb w0,[x15,#-8] = 0x%08X, expected 0x385F81E0", a64_ldurb(0,15,-8));

    /* The logical shift and extract family, pinned against literals derived from
     *   sf | opc | 100110 | N | immr | imms | Rn | Rd
     * with immr at bits 21:16 and imms at 15:10. Each is checked against the alias the
     * assembler reports for it, because the alias is the meaning the translator relies
     * on: UXTB is movzx from a byte, SXTW is movsxd, and UBFM with immr=0 and imms=31
     * is the truncation a 32-bit x86 write performs.
     *   ubfx x0,x1,#0,#8   = 0xD3401C20      (zero-extend a byte)
     *   ubfx x0,x1,#0,#16  = 0xD3403C20      (zero-extend a half)
     *   sxtb x0,w1         = 0x93401C20      (sign-extend a byte)
     *   sxth x0,w1         = 0x93403C20      (sign-extend a half)
     *   asr  x0,x1,#32     = 0x9360FC20      (movsxd)
     *   lsr  x0,x1,#56     = 0xD378FC20      (the byte at the top of the register)
     *   ubfx x0,x1,#0,#32  = 0xD3407C20      (32-bit truncation, zero-extended)
     *   uxtb w0,w1         = 0x53001C20      (the W form of the first)
     *   sxtb w0,w1         = 0x13001C20      (the W form of the third)
     * The W form of SXTW - immr=32, imms=63 at 32 bits - is NOT an instruction, so it
     * is deliberately not exposed. */
    CHECK(a64_ubfm_x(0, 1, 0u, 7u) == 0xD3401C20u, "ubfx x0,x1,#0,#8 = 0x%08X",
          a64_ubfm_x(0,1,0u,7u));
    CHECK(a64_ubfm_x(0, 1, 0u, 15u) == 0xD3403C20u, "ubfx x0,x1,#0,#16 = 0x%08X",
          a64_ubfm_x(0,1,0u,15u));
    CHECK(a64_sbfm_x(0, 1, 0u, 7u) == 0x93401C20u, "sxtb x0,w1 = 0x%08X",
          a64_sbfm_x(0,1,0u,7u));
    CHECK(a64_sbfm_x(0, 1, 0u, 15u) == 0x93403C20u, "sxth x0,w1 = 0x%08X",
          a64_sbfm_x(0,1,0u,15u));
    CHECK(a64_sbfm_x(0, 1, 32u, 63u) == 0x9360FC20u, "asr x0,x1,#32 (movsxd) = 0x%08X",
          a64_sbfm_x(0,1,32u,63u));
    CHECK(a64_ubfm_x(0, 1, 56u, 63u) == 0xD378FC20u, "lsr x0,x1,#56 = 0x%08X",
          a64_ubfm_x(0,1,56u,63u));
    CHECK(a64_ubfm_x(0, 1, 0u, 31u) == 0xD3407C20u, "ubfx x0,x1,#0,#32 = 0x%08X",
          a64_ubfm_x(0,1,0u,31u));
    CHECK(a64_ubfm_w(0, 1, 0u, 7u) == 0x53001C20u, "uxtb w0,w1 = 0x%08X",
          a64_ubfm_w(0,1,0u,7u));
    CHECK(a64_sbfm_w(0, 1, 0u, 7u) == 0x13001C20u, "sxtb w0,w1 = 0x%08X",
          a64_sbfm_w(0,1,0u,7u));

    /* The narrow register-offset forms, against the four wide words the header
     * records: ldrb w0,[x1,x2] = 0x38626820 where ldr w0,[x1,x2] = 0xB8626820. The
     * sign-extending ones are opc=10, for the reason above. */
    CHECK(a64_ldrb_reg(0, 1, 2) == 0x38626820u, "ldrb w0,[x1,x2] = 0x%08X", a64_ldrb_reg(0,1,2));
    CHECK(a64_strb_reg(0, 1, 2) == 0x38226820u, "strb w0,[x1,x2] = 0x%08X", a64_strb_reg(0,1,2));
    CHECK(a64_ldrh_reg(0, 1, 2) == 0x78626820u, "ldrh w0,[x1,x2] = 0x%08X", a64_ldrh_reg(0,1,2));
    CHECK(a64_strh_reg(0, 1, 2) == 0x78226820u, "strh w0,[x1,x2] = 0x%08X", a64_strh_reg(0,1,2));
    CHECK(a64_ldrsb_reg(0, 1, 2) == 0x38A26820u, "ldrsb x0,[x1,x2] = 0x%08X", a64_ldrsb_reg(0,1,2));
    CHECK(a64_ldrsh_reg(0, 1, 2) == 0x78A26820u, "ldrsh x0,[x1,x2] = 0x%08X", a64_ldrsh_reg(0,1,2));
    CHECK(a64_ldrsw_reg(0, 1, 2) == 0xB8A26820u, "ldrsw x0,[x1,x2] = 0x%08X", a64_ldrsw_reg(0,1,2));
}

#if defined(__aarch64__)

/* Run a sequence of ARM64 words as a function returning uint64_t in x0. */
static int run_code(const uint32_t *words, size_t n, uint64_t *out, const char **why)
{
    size_t bytes = n * sizeof words[0];
    /* RWX is required because this is a JIT harness: the whole point is writing
     * code and then executing it. Where W^X policy forbids it the mmap fails and
     * the reason is reported rather than the test silently passing. */
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { *why = "mmap RWX refused"; return -1; }
    memcpy(p, words, bytes);
    /* Mandatory on ARM64: the store went through the D-cache, and the fetch will
     * come from the I-cache. Without cleaning D and invalidating I, execution can
     * see stale bytes and fail in a way that looks like a bad encoding. */
    __builtin___clear_cache((char *)p, (char *)p + bytes);
    uint64_t (*fn)(void) = (uint64_t (*)(void))p;
    *out = fn();
    munmap(p, bytes);
    *why = NULL;
    return 0;
}

static void test_execute_generated_code(void)
{
    printf("executing self-generated code\n");
    uint64_t r = 0;
    const char *why = NULL;

    uint32_t prog1[] = { enc_movz_x(0, 42), enc_ret() };
    CHECK(run_code(prog1, 2, &r, &why) == 0, "could not run prog1: %s", why ? why : "?");
    CHECK(r == 42, "movz x0,#42; ret returned %llu, expected 42", (unsigned long long)r);

    uint32_t prog2[] = { enc_movz_x(0, 1), enc_add_x_imm(0, 0, 2), enc_ret() };
    CHECK(run_code(prog2, 3, &r, &why) == 0, "could not run prog2: %s", why ? why : "?");
    CHECK(r == 3, "1 + 2 returned %llu, expected 3", (unsigned long long)r);

    /* A second execution of a fresh page must not be polluted by the first: each
     * generated block needs its own cache maintenance. */
    uint32_t prog3[] = { enc_movz_x(0, 7), enc_add_x_imm(0, 0, 0), enc_ret() };
    CHECK(run_code(prog3, 3, &r, &why) == 0, "could not run prog3: %s", why ? why : "?");
    CHECK(r == 7, "movz x0,#7; add x0,x0,#0; ret returned %llu, expected 7",
          (unsigned long long)r);

    /* The narrow accessors, executed. A literal only says the word matches a
     * derivation; running it says the derivation matches the machine. Each program
     * builds a value, stores it below SP - the callee's own frame allowance, so no
     * register the caller cares about is disturbed - and loads it back at a width
     * that can only be right if the size field is right. */
    {   /* a half round-trips through the unscaled forms */
        uint32_t prog[] = { a64_movz_x(0, 0xBEEFu), a64_sub_x_imm(2, 31, 32),
                            a64_sturh(0, 2, 0), a64_ldurh(1, 2, 0),
                            a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 6, &r, &why) == 0, "half round trip: %s", why ? why : "?");
        CHECK(r == 0xBEEFu, "sturh/ldurh returned %#llx, expected 0xBEEF",
              (unsigned long long)r);
    }
    {   /* a byte store keeps only the low byte: 0x1FE must come back as 0xFE */
        uint32_t prog[] = { a64_movz_x(0, 0x01FEu), a64_sub_x_imm(2, 31, 32),
                            a64_sturb(0, 2, 0), a64_ldurb(1, 2, 0),
                            a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 6, &r, &why) == 0, "byte truncation: %s", why ? why : "?");
        CHECK(r == 0xFEu, "sturb/ldurb of 0x1FE returned %#llx, expected 0xFE - a "
                          "word-width store would have returned 0x1FE",
              (unsigned long long)r);
    }
    {   /* the same byte loaded two ways: zero-extending and sign-extending. This is
         * the pair that separates LDURB from LDURSB on the machine rather than on
         * paper, and 0xFF is the value where they differ in every bit above the eighth. */
        uint32_t prog[] = { a64_movz_x(0, 0x00FFu), a64_sub_x_imm(2, 31, 32),
                            a64_sturb(0, 2, 0), a64_ldursb(1, 2, 0),
                            a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 6, &r, &why) == 0, "sign-extending byte load: %s",
              why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFFFFULL,
              "ldursb of 0xFF returned %#llx, expected all ones", (unsigned long long)r);
    }
    {   /* a half whose top bit is set, sign-extended into 64 bits */
        uint32_t prog[] = { a64_movz_x(0, 0x8000u), a64_sub_x_imm(2, 31, 32),
                            a64_sturh(0, 2, 0), a64_ldursh(1, 2, 0),
                            a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 6, &r, &why) == 0, "sign-extending half load: %s",
              why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFF8000ULL,
              "ldursh of 0x8000 returned %#llx, expected 0xFFFFFFFFFFFF8000",
              (unsigned long long)r);
    }
    {   /* a word whose top bit is set, sign-extended - movsxd's memory form */
        uint32_t prog[] = { a64_movz_x(0, 0xFFFFu), a64_movk_x(0, 0xFFFFu, 16),
                            a64_sub_x_imm(2, 31, 32), a64_stur_w(0, 2, 0),
                            a64_ldursw(1, 2, 0), a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 7, &r, &why) == 0, "sign-extending word load: %s",
              why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFFFFULL,
              "ldursw of 0xFFFFFFFF returned %#llx, expected all ones",
              (unsigned long long)r);
    }
    {   /* the register-offset half form, with the offset in a register rather than
         * the instruction: X3 holds 8, so the load has to add it to reach the store */
        uint32_t prog[] = { a64_movz_x(0, 0x1234u), a64_movz_x(3, 8u),
                            a64_sub_x_imm(2, 31, 32), a64_sturh(0, 2, 8),
                            a64_ldrh_reg(1, 2, 3), a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 7, &r, &why) == 0, "register-offset half load: %s",
              why ? why : "?");
        CHECK(r == 0x1234u,
              "ldrh w1,[x2,x3] returned %#llx, expected 0x1234 - the offset register "
              "was not added, or the size field was wrong", (unsigned long long)r);
    }
    {   /* and the byte register-offset form, through the same offset register */
        uint32_t prog[] = { a64_movz_x(0, 0x017Fu), a64_movz_x(3, 8u),
                            a64_sub_x_imm(2, 31, 32), a64_sturb(0, 2, 8),
                            a64_ldrb_reg(1, 2, 3), a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 7, &r, &why) == 0, "register-offset byte load: %s",
              why ? why : "?");
        CHECK(r == 0x7Fu, "ldrb w1,[x2,x3] returned %#llx, expected 0x7F",
              (unsigned long long)r);
    }

    {   /* ldrsw through an offset register, on a word whose top bit is set */
        uint32_t prog[] = { a64_movz_x(0, 0xFFFFu), a64_movk_x(0, 0xFFFFu, 16),
                            a64_movz_x(3, 8u), a64_sub_x_imm(2, 31, 32),
                            a64_stur_w(0, 2, 8), a64_ldrsw_reg(1, 2, 3),
                            a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 8, &r, &why) == 0, "register-offset ldrsw: %s",
              why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFFFFULL,
              "ldrsw x1,[x2,x3] returned %#llx, expected all ones",
              (unsigned long long)r);
    }
    {   /* ldrsb through an offset register, on a byte whose top bit is set */
        uint32_t prog[] = { a64_movz_x(0, 0x0080u), a64_movz_x(3, 8u),
                            a64_sub_x_imm(2, 31, 32), a64_sturb(0, 2, 8),
                            a64_ldrsb_reg(1, 2, 3), a64_mov_reg(0, 1), enc_ret() };
        CHECK(run_code(prog, 7, &r, &why) == 0, "register-offset ldrsb: %s",
              why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFF80ULL,
              "ldrsb x1,[x2,x3] of 0x80 returned %#llx, expected 0xFFFFFFFFFFFFFF80",
              (unsigned long long)r);
    }

    {   /* zero-extending a byte: the value above it has to disappear */
        uint32_t prog[] = { a64_movz_x(1, 0xDEADu), a64_ubfm_x(0, 1, 0u, 7u),
                            enc_ret() };
        CHECK(run_code(prog, 3, &r, &why) == 0, "uxtb: %s", why ? why : "?");
        CHECK(r == 0xADu, "UBFX x0,X1,#0,#8 of 0xDEAD returned %#llx, expected 0xAD",
              (unsigned long long)r);
    }
    {   /* sign-extending the same byte: bit 7 is set, so the result is negative */
        uint32_t prog[] = { a64_movz_x(1, 0xDEADu), a64_sbfm_x(0, 1, 0u, 7u),
                            enc_ret() };
        CHECK(run_code(prog, 3, &r, &why) == 0, "sxtb: %s", why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFFADULL,
              "SXTB of 0xAD returned %#llx, expected 0xFFFFFFFFFFFFFFAD",
              (unsigned long long)r);
    }
    {   /* movsxd on a word whose top bit is set */
        uint32_t prog[] = { a64_movz_x(1, 0xFFFFu), a64_movk_x(1, 0xFFFFu, 16),
                            a64_sbfm_x(0, 1, 32u, 63u), enc_ret() };
        CHECK(run_code(prog, 4, &r, &why) == 0, "movsxd: %s", why ? why : "?");
        CHECK(r == 0xFFFFFFFFFFFFFFFFULL,
              "SXTW of 0xFFFFFFFF returned %#llx, expected all ones",
              (unsigned long long)r);
    }
    {   /* 32-bit truncation has to ZERO the upper half, which is what a 32-bit x86
           write does and what makes the W forms safe to emit for one */
        uint32_t prog[] = { a64_movz_x(1, 0xFFFFu), a64_movk_x(1, 0xFFFFu, 16),
                            a64_movk_x(1, 0xFFFFu, 32), a64_ubfm_x(0, 1, 0u, 31u),
                            enc_ret() };
        CHECK(run_code(prog, 5, &r, &why) == 0, "32-bit truncation: %s", why ? why : "?");
        CHECK(r == 0xFFFFFFFFULL,
              "UBFX x0,x1,#0,#32 of all ones returned %#llx, expected 0xFFFFFFFF with "
              "the upper half cleared", (unsigned long long)r);
    }
    {   /* moving a byte to the top of the register, which is how byte-sized flags
           come out right: the sign bit of the result is bit 7 of the byte */
        uint32_t prog[] = { a64_movz_x(1, 0x80u), a64_ubfm_x(0, 1, 56u, 63u),
                            enc_ret() };
        CHECK(run_code(prog, 3, &r, &why) == 0, "top-byte extract: %s", why ? why : "?");
        CHECK(r == 0x80ULL,
              "UBFX x0,x1,#56,#8 of 0x80 returned %#llx, expected 0x80",
              (unsigned long long)r);
    }

    printf("EXECUTED ON aarch64\n");
}

#else  /* !__aarch64__ */

static void test_execute_generated_code(void)
{
    printf("executing self-generated code\n");
    printf("  SKIP: host is not aarch64 - encodings were checked, nothing was run\n");
    printf("SKIPPED NOT aarch64\n");
}

#endif

int main(void)
{
    printf("=== arm64 emit-and-execute harness ===\n");
#if defined(__aarch64__)
    printf("host: aarch64\n");
#else
    printf("host: not aarch64\n");
#endif
    test_encodings_are_what_the_manual_says();
    test_execute_generated_code();
    printf("\n%d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
