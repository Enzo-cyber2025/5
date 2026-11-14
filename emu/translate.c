#include "translate.h"

#include "a64_emit.h"
#include "x86_decode.h"

#include <stdlib.h>
#include <string.h>

#define HOST_RAX 0u      /* guest RAX -> X0 */
#define HOST_RCX 1u      /* guest RCX -> X1 */
#define HOST_SCRATCH 16u /* X16 / IP0: free for a translator to clobber */
/* The bridge's fixed cost in words: five STP pre-index pushes, six argument MOVs,
 * five LDP post-index pops. It must agree exactly with the emission, because layout
 * reserves the space before any word is written and a mismatch surfaces as
 * TRR_INTERNAL rather than as silently truncated code. */
#define ABI_BRIDGE_WORDS 16u
#define HOST_TMP2    17u /* X17 / IP1: a second short-lived scratch. Like X16 it is
                          * caller-clobbered, so it may hold a value only between
                          * being written and being consumed inside one guest
                          * instruction's emission - never across a call. */
#define HOST_RSP     14u /* guest RSP -> X14, callee-saved in the AAPCS */
#define HOST_RBP     15u /* guest RBP -> X15, likewise */
#define HOST_IMGBASE 19u
/* Base of the call table: the array of host addresses of translated guest functions,
 * filled in after translation. X21 is outside the guest register mapping and is
 * AAPCS callee-saved, so a host call preserves it and the emitted code only ever reads
 * it - which is why it needs no frame record of its own. */
#define HOST_CALLTAB 21u /* X19: host address the guest module image is mapped at.
                          * RVA 0 lives here. Callee-saved in the AAPCS, so a host
                          * callee reached through a resolved import preserves it -
                          * IP0/IP1 (X16/X17) would not, which rules them out for
                          * a value that has to outlive every call. */

uint8_t tr_fail_opcode(const tr_func *f)
{
    /* fail_map is 0 for a one-byte opcode, 1 for 0F xx, 2 for 0F 38 xx and 3 for
     * 0F 3A xx, and op_len is 1, 2, 3, 3 to match - so the discriminating byte is
     * always the last one the decoder recorded. */
    if (!f || f->fail_from_plan || f->fail_op_len == 0 || f->fail_op_len > 3)
        return 0;
    return f->fail_op[f->fail_op_len - 1];
}

const char *tr_reason_name(tr_reason r)
{
    switch (r) {
    case TRR_OK:            return "ok";
    case TRR_UNSUPPORTED_OP:return "unsupported-opcode";
    case TRR_DECODE:        return "decoder-refused";
    case TRR_PREFIX:        return "prefix";
    case TRR_REGISTER:      return "register-unmapped";
    case TRR_IMM_RANGE:     return "immediate-too-large";
    case TRR_FLAGS:         return "flags-not-produced";
    case TRR_PARITY:        return "parity-flag";
    case TRR_XOR_TWO:       return "xor-two-operands";
    case TRR_LEAVES_FUNC:   return "branch-leaves-function";
    case TRR_NO_CODE:       return "entry-not-in-code";
    case TRR_NO_RET:        return "no-ret";
    case TRR_NEEDS_TARGET:  return "import-unresolved";
    case TRR_OVERFLOW:      return "size-limit";
    case TRR_INTERNAL:      return "internal";
    case TRR_STACK:         return "guest-stack-form";
    case TRR_GUEST_MEM:     return "memory-not-on-guest-stack";
    case TRR_BUFFER:        return "code-buffer-rejected";
    case TRR_IMG_BASE:      return "image-base-unknown";
    case TRR_ABS_ADDR:      return "absolute-addressing";
    default:                return "?";
    }
}

const char *tr_status_name(tr_status s)
{
    switch (s) {
    case TR_OK:           return "TR_OK";
    case TR_UNSUPPORTED:  return "TR_UNSUPPORTED";
    case TR_INVALID:      return "TR_INVALID";
    case TR_NEEDS_TARGET: return "TR_NEEDS_TARGET";
    case TR_OVERFLOW:     return "TR_OVERFLOW";
    default:              return "?";
    }
}

static int push(tr_output *o, uint32_t insn)
{
    if (o->n >= TR_MAX_WORDS) { o->detail = "output word buffer full"; return 0; }
    o->words[o->n++] = insn;
    return 1;
}

/* Materialises any 64-bit constant: MOVZ writes the low half and zeroes the
 * rest, then MOVK replaces each remaining non-zero 16-bit chunk. Skipping a
 * zero chunk is not just shorter, it is required - MOVK would otherwise
 * overwrite nothing, but emitting four instructions for the value 1 would hide
 * whether the chunk placement is right. */
static int emit_const(tr_output *o, unsigned rd, uint64_t v)
{
    unsigned shift;
    if (!push(o, a64_movz_x(rd, (uint16_t)(v & 0xFFFFu)))) return 0;
    for (shift = 16u; shift < 64u; shift += 16u) {
        uint16_t chunk = (uint16_t)((v >> shift) & 0xFFFFu);
        if (chunk == 0) continue;
        if (!push(o, a64_movk_x(rd, chunk, shift))) return 0;
    }
    return 1;
}

/* Maps a ModRM reg or rm field to a host register, refusing anything outside
 * the subset. REX.B and REX.R extend the field to registers 8-15, which are not
 * modelled, so their presence is a refusal rather than a silent truncation. */
static int map_reg(const x86_insn *in, unsigned field, int is_rm,
                   unsigned *host)
{
    int ext = is_rm ? in->rex_b : in->rex_r;
    if (ext) return 0;
    if (field == 0u) { *host = HOST_RAX; return 1; }
    if (field == 1u) { *host = HOST_RCX; return 1; }
    return 0;
}

/* Scans the run before emitting, for two facts the emitter cannot discover as it
 * goes: whether any instruction is a call, which decides if a frame record has to
 * be pushed, and whether the run ends on a RET at all. Emitting into a buffer and
 * patching the front afterwards would be the alternative, and it is worse - a
 * prologue that is inserted conditionally after the fact is easy to forget. */
static int run_has_call(const uint8_t *code, size_t code_len, uint64_t guest_va)
{
    size_t pos = 0;
    uint64_t va = guest_va;
    while (pos < code_len) {
        x86_insn in;
        if (x86_decode(code + pos, code_len - pos, va, &in) != X86_OK || in.len == 0)
            return 0;
        if (in.op_len == 1 && in.op[0] == 0xC3 && in.rex == 0) return 0;
        if (in.op_len == 1 && in.op[0] == 0xFF && in.reg == 2 &&
            (in.flags & X86F_CALL) != 0)
            return 1;
        pos += in.len;
        va  += in.len;
    }
    return 0;
}

tr_status tr_translate_run(const uint8_t *code, size_t code_len,
                           uint64_t guest_va, tr_resolve_fn resolve, void *user,
                           tr_output *out)
{
    size_t   pos = 0;
    uint64_t va = guest_va;
    int      needs_frame;

    if (!out) return TR_INVALID;
    memset(out, 0, sizeof(*out));
    out->detail = "ok";
    if (!code || code_len == 0) { out->detail = "no guest code"; return TR_INVALID; }

    needs_frame = run_has_call(code, code_len, guest_va);
    if (needs_frame && !push(out, a64_stp_frame_push())) return TR_OVERFLOW;

    while (pos < code_len) {
        x86_insn in;
        x86_status st = x86_decode(code + pos, code_len - pos, va, &in);

        if (st == X86_NEED_MORE) {
            out->detail = "guest code ends mid-instruction";
            return TR_INVALID;
        }
        if (st == X86_INVALID) {
            out->detail = "guest bytes are not a legal 64-bit instruction";
            return TR_INVALID;
        }
        if (st == X86_UNSUPPORTED) {
            out->detail = "decoder does not model this encoding";
            return TR_UNSUPPORTED;
        }
        if (in.len == 0) { out->detail = "decoder returned length 0"; return TR_INVALID; }

        /* ---- the subset, dispatched on what the decoder reported ---- */
        if (in.op_len == 1 && in.op[0] == 0xC3 && in.rex == 0) {
            /* Pop the frame record before returning, or X30 is still whatever the
             * last BLR left in it. */
            if (needs_frame && !push(out, a64_ldp_frame_pop())) return TR_OVERFLOW;
            if (!push(out, a64_ret())) return TR_OVERFLOW;
            out->guest_insns++;
            out->guest_bytes += in.len;
            return TR_OK;                       /* end of the run */
        }

        if (in.op_len == 1 && in.op[0] == 0xC7 && in.rex_w && in.mod == 3 &&
            in.reg == 0) {
            /* mov r64, imm32 - the decoder stores raw bits, so extending it is
             * this layer's job, exactly as the decoder's contract says. */
            unsigned rd;
            uint64_t value = (uint64_t)(int64_t)(int32_t)in.imm;
            if (!map_reg(&in, in.rm, 1, &rd)) {
                out->detail = "mov imm: destination register outside the subset";
                return TR_UNSUPPORTED;
            }
            if (!emit_const(out, rd, value)) return TR_OVERFLOW;
        } else if (in.op_len == 1 && (in.op[0] == 0x83 || in.op[0] == 0x81) &&
                   in.rex_w && in.mod == 3 && (in.reg == 0 || in.reg == 5)) {
            /* add/sub r64, imm - GRP1 /0 and /5, with imm8 (0x83) or imm32
             * (0x81). The decoder stores raw bits, so sign extension is this
             * layer's job and depends on which form it is.
             *
             * The operation comes from the opcode and the encoding from the sign
             * of the resulting effect, and the two must be decided
             * independently. Choosing the ARM64 instruction from the sign of the
             * immediate alone makes `sub rax, 5` emit an ADD, which is wrong,
             * cacheable and silent - exactly the failure this design exists to
             * prevent. */
            unsigned rd;
            int64_t  value = (in.op[0] == 0x83) ? (int64_t)(int8_t)in.imm
                                                : (int64_t)(int32_t)in.imm;
            int64_t  delta = (in.reg == 5) ? -value : value;
            if (!map_reg(&in, in.rm, 1, &rd)) {
                out->detail = "add/sub imm: register outside the subset";
                return TR_UNSUPPORTED;
            }
            /* ARM64 ADD/SUB immediate take an unsigned 12-bit field. Outside
             * +-0xFFF this needs a scratch register and a register-form add,
             * which is not in this revision; refusing beats approximating. */
            /* ADDS/SUBS, matching what the live path emits for the same guest bytes.
             * This function has no production caller - the sweep, the prewarmer and
             * every test that executes code go through tr_translate_function - so it is
             * a second, older emitter for the same subset, and the only thing that keeps
             * the two from disagreeing is a test that compares them word for word. It
             * drifted once already: the live path started setting flags here and this one
             * did not, and nothing noticed until a pinned literal disagreed. */
            if (delta >= 0 && delta <= 0xFFF) {
                if (!push(out, a64_adds_imm(rd, rd, (uint16_t)delta)))
                    return TR_OVERFLOW;
            } else if (delta < 0 && -delta <= 0xFFF) {
                if (!push(out, a64_subs_imm(rd, rd, (uint16_t)(-delta))))
                    return TR_OVERFLOW;
            } else {
                out->detail = "add/sub immediate does not fit in 12 bits";
                return TR_UNSUPPORTED;
            }
        } else if (in.op_len == 1 && in.op[0] == 0x89 && in.rex_w &&
                   in.mod == 3) {
            /* mov r/m64, r64 */
            unsigned rd, rn;
            if (!map_reg(&in, in.rm, 1, &rd) || !map_reg(&in, in.reg, 0, &rn)) {
                out->detail = "mov reg: register outside the subset";
                return TR_UNSUPPORTED;
            }
            if (!push(out, a64_mov_reg(rd, rn))) return TR_OVERFLOW;
        } else if (in.op_len == 1 && in.op[0] == 0xFF && in.reg == 2 &&
                   (in.flags & X86F_CALL) != 0) {
            /* call [rip+disp32] - an indirect call through an import slot. The
             * displacement is relative to the end of the instruction. */
            uint64_t iat_va = va + in.len + (uint64_t)(int64_t)in.disp;
            uint64_t host;

            /* Cross-check against the decoder's own RIP-relative resolution
             * when it provides one; a disagreement means one of the two is
             * wrong and translating anyway would bury it. */
            if ((in.flags & X86F_RIP_REL) != 0 && in.rip_rel_target != iat_va) {
                out->detail = "RIP-relative target disagrees with the decoder";
                return TR_INVALID;
            }
            if ((in.mod != 0 || in.rm != 5) && !(in.flags & X86F_RIP_REL)) {
                out->detail = "call target is not a RIP-relative import slot";
                return TR_UNSUPPORTED;
            }
            host = resolve ? resolve(iat_va, TR_Q_IMPORT_CELL, user) : 0;
            if (host == 0) {
                out->iat_va = iat_va;
                out->detail = "no host address known for this import slot yet";
                return TR_NEEDS_TARGET;
            }
            /* This path emits no ABI bridge and no indirection through the image, so it
             * cannot honour ANY tag: a host-ABI answer needs the bridge, an indirect one
             * needs the slot loaded at run time, and a guest-call one needs the call
             * table. It emitted the raw value, tags included, so a shim-resolved import
             * became a branch to 0xC000000000003040 - the two tag bits arriving as the
             * top of the address. Refusing is the honest outcome until this site grows
             * what plan_one has, and it is why the sweep translates through
             * tr_translate_function_img and never through here. */
            if (host & (uint64_t)TR_ABI_TAG_MASK) {
                out->iat_va = iat_va;
                out->detail = "this path cannot honour a tagged resolver answer: it "
                              "emits no bridge and no run-time indirection";
                return TR_UNSUPPORTED;
            }
            if (!emit_const(out, HOST_SCRATCH, host)) return TR_OVERFLOW;
            if (!push(out, a64_blr(HOST_SCRATCH))) return TR_OVERFLOW;
        } else {
            out->detail = "instruction is outside the translated subset";
            return TR_UNSUPPORTED;
        }

        out->guest_insns++;
        out->guest_bytes += in.len;
        pos += in.len;
        va  += in.len;
    }

    out->detail = "guest code ended without a RET";
    return TR_UNSUPPORTED;
}

/* ========================================================================
 * Whole-function translation with control flow.
 * ======================================================================== */

typedef enum {
    P_MOV_IMM, P_MOV_REG, P_ZERO, P_ADD_REG, P_SUB_REG, P_ADD_IMM, P_SUB_IMM,
    P_CMP_REG, P_CMP_IMM, P_TEST_REG, P_JCC, P_JMP, P_CALL_IAT, P_RET,
    /* guest stack */
    P_PUSH_REG, P_POP_REG, P_PUSH_IMM, P_LEAVE, P_ST_LOCAL, P_LD_LOCAL,
    P_ST_LOCAL_IMM, P_CALL_TABLE,
    /* GRP1 with a memory destination: read the slot, apply the immediate, write it
     * back. CMP has no write-back, so it is its own op rather than a flag on the
     * others - the word count differs, and a store emitted for a compare would corrupt
     * a guest stack slot the instruction is defined to leave alone. */
    P_ADD_LOCAL_IMM, P_SUB_LOCAL_IMM, P_CMP_LOCAL_IMM,
    /* The same three against a RIP-relative global in the module's own image, plus the
     * immediate store to one. Image destinations go through X19 + an RVA rather than a
     * base register and a signed offset, so they cannot share the local ops: the
     * addressing is a different instruction and the RVA needs a register of its own. */
    P_ADD_IMG_IMM, P_SUB_IMG_IMM, P_CMP_IMG_IMM, P_ST_IMG_IMM,
    /* And the same four through a pointer held in a guest register, which is where the
     * remaining 502 refusals on a real module were: 305 GRP1 and 197 mov-imm. Unlike
     * the RIP-relative form the address is not knowable during translation, so the
     * bound is checked in the emitted code on every access, exactly as the loads and
     * stores through a guest pointer already do. */
    P_ADD_GUEST_IMM, P_SUB_GUEST_IMM, P_CMP_GUEST_IMM, P_ST_GUEST_IMM,
    /* movzx, movsx and movsxd: register source, guest-stack source, RIP-relative
     * image source, and a pointer held in a guest register. */
    P_CONVERT_REG, P_CONVERT_LOCAL, P_CONVERT_IMG, P_CONVERT_GUEST,
    /* the module's own image, reached by a RIP-relative operand */
    P_LD_IMG, P_ST_IMG,
    /* a guest pointer held in a general register, bounds-checked at run time */
    P_LD_GUEST, P_ST_GUEST,
    /* lea: rd = rn + delta, with no memory touched */
    P_LEA_IMM,
    /* Emits nothing at all. Planned rather than skipped so that it still occupies a
     * position in the layout: a branch whose target is a NOP has to resolve to the
     * address the NOP would have occupied, and dropping the instruction from the plan
     * instead of from the output would lose that position. */
    P_NOP
} plan_op;

typedef struct {
    plan_op  op;
    uint64_t guest_va;
    uint32_t off;          /* byte offset into the guest buffer */
    uint32_t guest_len;
    unsigned rd, rn, rm;   /* host registers */
    uint64_t const_val;    /* MOV_IMM value, or the resolved host call target */
    uint64_t img_size;
    /* Bytes this access touches, subtracted from the image size before the bounds
     * compare. Zero means the plan is not a bounded access. */
    uint64_t acc_bytes;     /* P_LD_GUEST/P_ST_GUEST: extent the RVA is checked against */
    int64_t  delta;        /* effective signed immediate for ADD/SUB/CMP imm, and the
                            * stack displacement for the local-memory ops */
    /* A second number, for the instructions that need two at once. delta already means
     * "displacement" to every local-memory op and "signed immediate" to every register
     * op, and const_val already means "RVA" to every image op, so a read-modify-write
     * against a global needs a third slot: where the operand is, what to do to it, and
     * - for an immediate store - the value to put there. The first version of the GRP1
     * memory form reused delta for the immediate and loaded from the immediate as
     * though it were the offset. Every word it produced was a valid encoding. A field
     * of its own makes the collision impossible rather than unlikely. */
    int64_t  imm2;
    unsigned cond;         /* AArch64 condition code, for P_JCC */
    uint64_t target_va;    /* P_JCC and P_JMP */
    int      sets_flags;   /* leaves NZCV matching an x86 CMP */
    int      host_abi;     /* P_CALL_IAT: target is a real host function, so the
                            * call site emits the AAPCS bridge */
    int      indirect;     /* P_CALL_IAT: const_val is an RVA of a cell the loader
                            * fills, not a host address, so the target is loaded from
                            * the image at run time instead of materialised */
    /* Operand width: 0 for the 64-bit form, 1 for the 32-bit one. A 32-bit x86-64
     * operation zero-extends its result into the full register, and an AArch64
     * W-form zero-extends into the X register, so the two agree without any
     * masking - but only if the W form is the one emitted. */
    int      w32;
    /* The 64-bit sign-extending forms have to reach an X register, and the narrow
     * loads that sign-extend already do; the ones that zero-extend land in W, whose
     * write zeroes the upper half of X. So no extra word is needed either way. */
    /* Width conversions: how many bits the source is, and whether it sign-extends.
     * Separate from w32 because the two are independent - `movzx rax, cl` is a byte
     * source into a 64-bit destination, and `movzx eax, byte ptr [x]` a byte source
     * into a 32-bit one. */
    int      srcw;
    int      sgn;
    uint32_t words;        /* emitted size, fixed before layout */
    uint32_t word_at;      /* assigned by layout */
} plan;

/* Guest register -> host register.
 *
 * RSP and RBP used to be refused here, and that refusal was the single largest
 * blocker measured on a real binary: every one of the 64 genuine code entry
 * points in a real application bundle died at its first instruction, and the two
 * .exe entries died specifically on `sub rsp, N` with reason register-unmapped.
 * They now map to X14 and X15. Both are callee-saved in the AAPCS, which is not
 * a coincidence but the reason for the choice: a function that uses the guest
 * stack saves them as a frame record, and a host callee reached through a
 * resolved import preserves them across the call without anything being emitted.
 *
 * They are NOT the host SP. See gstack.h for why: AArch64 requires 16-byte SP
 * alignment at every public interface and x86-64 only guarantees 8. */
static int map_guest_reg(unsigned field, int extended, unsigned *host)
{
    static const signed char tbl[16] = {
        /* RAX RCX RDX RBX  RSP  RBP  RSI RDI  R8..R15 */
        0, 1, 2, 3, 14, 15, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13
    };
    unsigned g = (field & 7u) | (extended ? 8u : 0u);
    if (g > 15u || tbl[g] < 0) return 0;
    *host = (unsigned)tbl[g];
    return 1;
}

/* Whether the flag-setting form of a GRP1 arithmetic operation produces the flags x86
 * would, given the signed effect the emitter will apply.
 *
 * AArch64 has no negative immediate, so the emission picks ADDS or SUBS from the sign of
 * the effect. Where the emitted direction matches the guest's, the flags come out
 * identical for the same reason CMN is identical to a compare against a negative operand:
 * adding -k and subtracting k are the same arithmetic, carry and overflow included. Where
 * the directions differ - `sub rax,-5`, which reaches the emitter as an addition of 5 -
 * carry and overflow do NOT match, because x86 sets CF from a borrow out of a subtraction
 * and ARM sets C from a carry out of an addition.
 *
 * So sets_flags is cleared for that one combination and the branch guard refuses a
 * conditional that would read those flags. Producing flags nobody declared is harmless;
 * declaring flags that are wrong would let a jcc take the wrong edge. */
static int grp1_flags_exact(int is_sub, int64_t effect)
{
    return !(is_sub && effect > 0);
}

/* The base register of a memory operand, from the index classify_mem_base produced.
 *
 * That index already has REX.B folded in, and map_guest_reg folds its own `extended`
 * flag in after masking the field to three bits - so passing the combined index with
 * extended=0 silently drops REX.B and selects the register eight places earlier. The
 * result is a perfectly valid encoding that reads the wrong guest register, which is
 * why this deserves its own function rather than a corrected argument at each call
 * site: `mov rax,[r11]` reading RBX looks right in a word dump and is wrong in every
 * run. Decomposing here makes the two conventions meet in exactly one place. */
static int map_guest_base(unsigned gbase, unsigned *host)
{
    return map_guest_reg(gbase & 7u, (gbase >> 3) & 1u, host);
}

/* The 14 conditions that map exactly onto AArch64 after a SUBS/ANDS. JP and JNP
 * are refused rather than dropped: AArch64 has no parity flag, so there is no
 * condition code that means the same thing, and picking one would be a guess. */
static int jcc_cond(unsigned nibble, unsigned *cond)
{
    switch (nibble) {
    case 0x4u: *cond = A64_EQ; return 1;   /* JE/JZ   */
    case 0x5u: *cond = A64_NE; return 1;   /* JNE/JNZ */
    case 0x2u: *cond = A64_LO; return 1;   /* JB/JNAE */
    case 0x3u: *cond = A64_HS; return 1;   /* JAE/JNB */
    case 0x6u: *cond = A64_LS; return 1;   /* JBE     */
    case 0x7u: *cond = A64_HI; return 1;   /* JA      */
    case 0xCu: *cond = A64_LT; return 1;   /* JL/JNGE */
    case 0xDu: *cond = A64_GE; return 1;   /* JGE/JNL */
    case 0xEu: *cond = A64_LE; return 1;   /* JLE     */
    case 0xFu: *cond = A64_GT; return 1;   /* JG      */
    case 0x8u: *cond = A64_MI; return 1;   /* JS      */
    case 0x9u: *cond = A64_PL; return 1;   /* JNS     */
    case 0x0u: *cond = A64_VS; return 1;   /* JO      */
    case 0x1u: *cond = A64_VC; return 1;   /* JNO     */
    default:   return 0;                   /* JP, JNP */
    }
}

static uint32_t const_words_w(uint64_t v, int w32)
{
    uint32_t n = 1u;
    unsigned sh, limit = w32 ? 32u : 64u;
    for (sh = 16u; sh < limit; sh += 16u)
        if ((v >> sh) & 0xFFFFu) n++;
    return n;
}

static uint32_t const_words(uint64_t v) { return const_words_w(v, 0); }

/* How many words a bounds-checked register-base access emits. It has to agree
 * exactly with the emission below, because layout reserves the space before any
 * word is written and a mismatch surfaces as TRR_INTERNAL rather than as silently
 * truncated code.
 *
 * The shape is: guest VA into X16; subtract the image base into X17; one unsigned
 * compare against the image size; branch to a trap; add the host base; access;
 * branch over the trap; the trap itself.
 *
 * That the compare is unsigned and single is the point of the design. Subtracting
 * the image base from a guest VA *below* the base wraps to a value near 2^64, which
 * is certainly >= any real image size, so one CMP + one B.HS rejects both ends of
 * the range. Written the obvious way it would need two compares and two branches. */
static uint32_t guest_mem_words(int64_t d, uint64_t base_va, uint64_t size,
                                uint32_t access_words)
{
    uint64_t mag = (d < 0) ? (uint64_t)(-(d + 1)) + 1u : (uint64_t)d;
    uint32_t va  = (d == 0 || mag <= 0xFFFu) ? 1u : const_words(mag) + 1u;
    return va + const_words(base_va) + 1u   /* SUB X17, X16, X17 */
              + const_words(size)    + 1u   /* CMP X17, X16      */
              + 1u                          /* B.HS -> trap      */
              + 1u                          /* ADD X17, X19, X17 */
              + access_words                /* the access itself */
              + 1u                          /* B -> past trap    */
              + 1u;                         /* BRK               */
}

/* How many bytes an access of this width reads or writes. The bounds check compares the
 * address against the image size, and comparing only the first byte would let a wide
 * access run off the end of the mapping: an 8-byte load whose first byte is the last one
 * in the image reads seven bytes of whatever the host put next to it and returns a
 * plausible value that nothing at run time would notice. */
static uint64_t access_bytes(int srcw)
{
    /* The width of the ACCESS, which for a conversion is the source and not the
     * destination: movsxd reads four bytes and writes eight, and bounding it by the
     * destination would let it read four bytes past the end of the mapping. */
    return (uint64_t)(srcw / 8);
}

/* The displacement the bounds-check branch has to carry, given how many words the
 * access takes. It lands ON the BRK, so it counts the ADD, the access, the closing B
 * and the trap.
 *
 * This is a function rather than a literal at the emission site because the emission
 * used to carry the number 4 as a comment-adjusted constant, correct only for a
 * one-word access. A read-modify-write is three words and an immediate store is
 * however many the constant takes, so a literal would be wrong for every access that
 * is not a single load - and wrong in the way that is hardest to see, since the branch
 * still lands on a valid instruction. Computing it from the same count the word total
 * uses makes the two disagree only if the emission itself does. */
static uint32_t guest_mem_trap_skip(uint32_t access_words)
{
    return access_words + 3u;
}

static int pushf(tr_func *o, uint32_t insn)
{
    /* Sets the reason as well as the detail. The callers return TR_OVERFLOW
     * directly, and without this the record would keep whatever reason the
     * pre-pass-1 initialisation left in it. */
    if (o->n >= TRF_MAX_WORDS) { o->reason = TRR_OVERFLOW;
                                 o->detail = "output word buffer full"; return 0; }
    o->words[o->n++] = insn;
    return 1;
}

static int emit_const_f_w(tr_func *o, unsigned rd, uint64_t v, int w32)
{
    unsigned sh, limit = w32 ? 32u : 64u;
    if (!pushf(o, w32 ? a64_movz_w(rd, (uint16_t)(v & 0xFFFFu))
                      : a64_movz_x(rd, (uint16_t)(v & 0xFFFFu)))) return 0;
    for (sh = 16u; sh < limit; sh += 16u) {
        uint16_t chunk = (uint16_t)((v >> sh) & 0xFFFFu);
        if (chunk) {
            if (!pushf(o, w32 ? a64_movk_w(rd, chunk, sh)
                              : a64_movk_x(rd, chunk, sh))) return 0;
        }
    }
    return 1;
}

static int emit_const_f(tr_func *o, unsigned rd, uint64_t v)
{ return emit_const_f_w(o, rd, v, 0); }

/* The load a width conversion needs, at an unscaled offset. A narrow load performs the
 * conversion: LDURB and LDURH zero-extend into W, and LDURSB, LDURSH and LDURSW
 * sign-extend into X, so there is no second instruction and nothing to keep in step. */
static uint32_t convert_load(const plan *p, unsigned rn, int off)
{
    unsigned imms = (unsigned)(p->srcw - 1);
    (void)imms;
    if (p->sgn) {
        /* A 32-bit destination has to use the Wt variant of the sign-extending load,
         * which exists for byte and half and NOT for word: at size=10 the Wt encoding
         * is not an instruction. For movsxd into a 32-bit register there is therefore
         * no single load that does the job, so the planner refuses it rather than
         * emitting something undefined. */
        switch (p->srcw) {
        case 8:  return p->w32 ? a64_ldursb_w(p->rd, rn, off) : a64_ldursb(p->rd, rn, off);
        case 16: return p->w32 ? a64_ldursh_w(p->rd, rn, off) : a64_ldursh(p->rd, rn, off);
        default: return a64_ldursw(p->rd, rn, off);
        }
    }
    switch (p->srcw) {
    case 8:  return a64_ldurb(p->rd, rn, off);
    case 16: return a64_ldurh(p->rd, rn, off);
    default: return a64_ldur_w(p->rd, rn, off);
    }
}

/* The same, with the offset in a register - how a RIP-relative global is reached. */
static uint32_t convert_load_reg(const plan *p, unsigned rn, unsigned rm)
{
    if (p->sgn) {
        switch (p->srcw) {
        case 8:  return p->w32 ? a64_ldrsb_reg_w(p->rd, rn, rm) : a64_ldrsb_reg(p->rd, rn, rm);
        case 16: return p->w32 ? a64_ldrsh_reg_w(p->rd, rn, rm) : a64_ldrsh_reg(p->rd, rn, rm);
        default: return a64_ldrsw_reg(p->rd, rn, rm);
        }
    }
    switch (p->srcw) {
    case 8:  return a64_ldrb_reg(p->rd, rn, rm);
    case 16: return a64_ldrh_reg(p->rd, rn, rm);
    default: return a64_ldr_reg_w(p->rd, rn, rm);
    }
}

/* Emits the bounds check and leaves the host address in X17, ready for the caller's
 * access. access_words is how many words the caller will put between the ADD below and
 * the closing branch, which is what the trap displacement has to skip.
 *
 * Factored out of the load/store case rather than copied next to it: the displacement
 * and the word total have to agree with the emission, and two copies of a sequence
 * whose correctness depends on a literal count is how they stop agreeing. */
static int emit_guest_addr(tr_func *out, const plan *p, uint32_t access_words)
{
    /* Every bounded access sets this. A plan that did not would compare the address
     * against the full image size, which for anything wider than a byte lets the tail
     * of the access run off the end of the mapping and read host memory that nothing
     * would notice was wrong. */
    if (p->acc_bytes == 0 || p->acc_bytes > p->img_size) {
        out->reason = TRR_INTERNAL;
        out->detail = "a bounds-checked access has no width, or a width larger than the "
                      "whole image";
        return 0;
    }
    uint64_t mag = (p->delta < 0) ? (uint64_t)(-(p->delta + 1)) + 1u
                                  : (uint64_t)p->delta;

    /* 1. the guest virtual address into X16. */
    if (p->delta == 0) {
        if (!pushf(out, a64_mov_reg(HOST_SCRATCH, p->rn))) return 0;
    } else if (mag <= 0xFFFu) {
        if (!pushf(out, (p->delta < 0)
                ? a64_sub_x_imm(HOST_SCRATCH, p->rn, (uint16_t)mag)
                : a64_add_x_imm(HOST_SCRATCH, p->rn, (uint16_t)mag)))
            return 0;
    } else {
        /* Beyond the 12-bit immediate field: materialise the magnitude and use the
         * register form. Truncating it instead would address a different guest
         * location that still looks valid. */
        if (!emit_const_f(out, HOST_SCRATCH, mag)) return 0;
        if (!pushf(out, (p->delta < 0)
                ? a64_sub_reg(HOST_SCRATCH, p->rn, HOST_SCRATCH)
                : a64_add_reg(HOST_SCRATCH, p->rn, HOST_SCRATCH)))
            return 0;
    }

    /* 2. X17 = guest VA - image base. A VA below the base wraps. */
    if (!emit_const_f(out, HOST_TMP2, p->const_val)) return 0;
    if (!pushf(out, a64_sub_reg(HOST_TMP2, HOST_SCRATCH, HOST_TMP2))) return 0;

    /* 3. one unsigned compare rejects both ends, because the wrapped value from a VA
     *    below the base is >= any real image size. The limit is reduced by the width of
     *    the access, so that the LAST byte touched is inside the image and not just the
     *    first: a qword whose first byte is the final byte of the mapping must trap. */
    if (!emit_const_f(out, HOST_SCRATCH, p->img_size - p->acc_bytes)) return 0;
    if (!pushf(out, a64_subs_reg(A64_XZR, HOST_TMP2, HOST_SCRATCH))) return 0;
    if (!pushf(out, a64_b_cond(A64_HS, guest_mem_trap_skip(access_words)))) return 0;

    /* 4. the host address. X16 is free again from here: step 3 overwrote it. */
    return pushf(out, a64_add_reg(HOST_TMP2, HOST_IMGBASE, HOST_TMP2));
}

/* Steps over the trap the bounds check branches to. The BRK is one word ahead and the
 * next guest instruction's code is two, which is why the displacement is 2 and not 1. */
static int emit_guest_trap_tail(tr_func *out)
{
    if (!pushf(out, a64_b(2))) return 0;
    return pushf(out, a64_brk(A64_BRK_GUEST_OOB));
}

/* Discovery marks, one BIT per guest byte rather than one byte per guest byte.
 *
 * The buffer is a whole code section, so a byte-per-entry array costs as much
 * memory as the section itself, allocated and freed on every entry point. A
 * shipped module's .text runs to hundreds of megabytes and a real bundle has
 * hundreds of exports, so that is hundreds of megabytes of churn per function.
 * The bitmap is an eighth of it and is the only reason the buffer cap could be
 * raised to a size that does not reject real modules. */
static int seen_get(const uint8_t *bm, uint32_t i)
{
    return (int)((bm[i >> 3] >> (i & 7u)) & 1u);
}

static void seen_set(uint8_t *bm, uint32_t i)
{
    bm[i >> 3] |= (uint8_t)(1u << (i & 7u));
}

/* Points the failure record at a specific planned instruction.
 *
 * Refusals raised after planning used to leave the record holding whatever the last
 * decode happened to be, so a histogram built from it named an opcode that no
 * function actually contained. fail_from_plan is set so the sweep can tell the two
 * apart instead of counting a stale opcode. */
static void blame(tr_func *out, const plan *p, uint32_t depth)
{
    out->fail_insns = depth;
    out->fail_va = p->guest_va;
    out->fail_op_len = 0;
    out->fail_map = 0;
    out->fail_from_plan = 1;
    memset(out->fail_op, 0, sizeof(out->fail_op));
}

/* What kind of addressing a memory operand uses. Four kinds, and they need four
 * different answers, so they are told apart here rather than collapsed into a
 * single "not modelled" refusal:
 *
 *   MB_RIP_REL  mod=00 rm=101 with no SIB. In 64-bit mode this is RIP-relative,
 *               NOT [RBP]. The decoder reports it with has_sib == 0 and
 *               disp_len == 4, which at a glance is indistinguishable from a real
 *               base register, so it is checked explicitly. This is the form that
 *               reaches a module's globals, and it IS translatable: the target
 *               guest VA is known from the encoding, so the RVA follows.
 *   MB_ABS      mod=00 with SIB base=101: an absolute disp32 with NO base
 *               register. It arrives with sib_base == 5, the same value RBP has.
 *               Needs a relocation, so it is refused for a different reason than
 *               a general register base - a caller cannot fix one by supplying
 *               an image base.
 *   MB_STACK    RSP or RBP relative. Modelled by the guest stack arena.
 *   MB_OTHER    a base in some other register: a guest pointer with nowhere to
 *               point. REX.B must be applied before comparing, because rm=100
 *               with REX.B is R12, not RSP, and rm=101 with REX.B is R13.
 */
typedef enum { MB_NONE = 0, MB_RIP_REL, MB_ABS, MB_STACK, MB_OTHER, MB_INDEX } mem_base_kind;

static mem_base_kind classify_mem_base(const x86_insn *in, unsigned *guest_base)
{
    unsigned b;
    if (!in->has_modrm || in->mod == 3) return MB_NONE;   /* register form */
    if (in->has_sib) {
        /* The index is checked BEFORE the absolute-base case, and the order is not
         * cosmetic. With SIB base=101 and mod=00 there is no base register, but an
         * index still applies, so `[rax*2+disp32]` reaches here too. Reporting it as
         * MB_ABS says the only thing missing is an absolute address, when what is
         * actually missing is a general guest register as well - and a work queue
         * that believes the first would implement absolute addressing and unblock
         * nothing. */
        if (in->sib_index != 4 || in->rex_x) return MB_INDEX;  /* an index register */
        if (in->sib_scale != 0) return MB_INDEX;               /* or a scale on it  */
        if (in->mod == 0 && in->sib_base == 5) return MB_ABS;
        b = (unsigned)in->sib_base | (in->rex_b ? 8u : 0u);
    } else {
        if (in->mod == 0 && in->rm == 5) return MB_RIP_REL;
        b = (unsigned)in->rm | (in->rex_b ? 8u : 0u);
    }
    *guest_base = b;                       /* set for MB_OTHER too: the register-base
                                            * access needs to know which guest register
                                            * holds the pointer, and REX.B is already
                                            * folded into b above. */
    if (b != 4u && b != 5u) return MB_OTHER;      /* not RSP and not RBP */
    return MB_STACK;
}

/* movzx / movsx / movsxd, the 0F B6, 0F B7, 0F BE, 0F BF and 63 forms.
 *
 * What each needs is a source width, a sign, and a destination width, and every
 * combination the x86 encodings express is one AArch64 bit-field operation or one
 * narrow load:
 *
 *   register source   UBFM zeroes the bits above the field, SBFM sign-extends from it
 *   stack source      LDURB/LDURH load the narrow value and zero-extend into W, and
 *                     LDURSB/LDURSH/LDURSW load it sign-extended into X
 *   image source      the same loads through X19 + the RVA
 *
 * A 32-bit destination is emitted with the W forms throughout, because a 32-bit x86
 * write zero-extends into the full register and so does an AArch64 W-form write - the
 * two agree without any masking, which is the same reason the rest of this file uses
 * the W forms. */
/* Returns WC_MINE when the instruction is a width conversion this function planned,
 * WC_NOT_MINE when it is some other opcode and the caller should carry on, and
 * WC_REFUSED when it IS one and cannot be translated. The three have to be distinct:
 * collapsing "mine" and "not mine" into one value makes a successful plan look like
 * someone else's instruction, which is silently refused by whatever comes next. */
enum { WC_NOT_MINE = 0, WC_MINE = 1, WC_REFUSED = 2 };

static int plan_width_convert(const x86_insn *in, plan *p, tr_func *out,
                              uint64_t image_base_va, uint64_t image_size)
{
    unsigned vreg, src, bhost;
    int      src_bits, sign;
    mem_base_kind k;
    unsigned gbase = 0;
    int64_t  d = 0;

    /* op[1] identifies the instruction and op[0] the map, for a two-byte opcode as
     * much as for a one-byte one: the decoder stores the 0x0F escape in op[0], so
     * `in->map ? in->op[1] : in->op[0]` never reaches 0xB6 and every movzx fell
     * through to the refusal below. map says which table to look in, not which byte
     * of op[] holds the opcode - the confusion the Jcc comment in plan_one records,
     * arriving a second time in new code. */
    switch (in->op_len == 2 ? in->op[1] : in->op[0]) {
    case 0xB6: src_bits = 8;  sign = 0; break;
    case 0xB7: src_bits = 16; sign = 0; break;
    case 0xBE: src_bits = 8;  sign = 1; break;
    case 0xBF: src_bits = 16; sign = 1; break;
    case 0x63: src_bits = 32; sign = 1; break;   /* movsxd, a one-byte opcode */
    default:   return WC_NOT_MINE;
    }
    if (!in->has_modrm) {
        out->reason = TRR_INTERNAL;
        out->detail = "a width conversion reached planning without a ModRM byte";
        return WC_REFUSED;
    }
    if (!map_guest_reg(in->reg, in->rex_r, &vreg)) {
        out->reason = TRR_REGISTER;
        out->detail = "movzx/movsx: destination register outside the mapped set";
        return WC_REFUSED;
    }
    p->rd  = vreg;
    p->w32 = !in->rex_w;

    if (in->mod == 3) {
        if (!map_guest_reg(in->rm, in->rex_b, &src)) {
            out->reason = TRR_REGISTER;
            out->detail = "movzx/movsx: source register outside the mapped set";
            return WC_REFUSED;
        }
        p->op   = P_CONVERT_REG;
        p->rn   = src;
        p->srcw = src_bits;
        p->sgn  = sign;
        p->words = 1u;
        return WC_MINE;
    }

    k = classify_mem_base(in, &gbase);
    if (k == MB_STACK) {
        d = in->disp;
        if (gbase == 5u && d >= 0) {
            out->reason = TRR_STACK;
            out->detail = "a non-negative RBP displacement reaches into the caller's "
                          "frame, which this model does not lay out";
            return WC_REFUSED;
        }
        if (gbase == 4u && d < 0) {
            out->reason = TRR_STACK;
            out->detail = "a negative RSP displacement is the red zone, which is not "
                          "mapped below the guest arena";
            return WC_REFUSED;
        }
        if (!a64_imm9_range_ok(d)) {
            out->reason = TRR_STACK;
            out->detail = "stack displacement does not fit a signed 9-bit offset";
            return WC_REFUSED;
        }
        p->op    = P_CONVERT_LOCAL;
        p->rn    = (gbase == 4u) ? HOST_RSP : HOST_RBP;
        p->delta = d;
        p->srcw  = src_bits;
        p->sgn   = sign;
        p->words = 1u;
        return WC_MINE;
    }
    if (k == MB_RIP_REL) {
        uint64_t tgt = in->rip_rel_target;
        if (image_base_va == 0 || image_size == 0) {
            out->reason = TRR_IMG_BASE;
            out->detail = "the instruction is RIP-relative, but the module's image "
                          "base and size were not supplied";
            return WC_REFUSED;
        }
        if (tgt < image_base_va || tgt + 4u > image_base_va + image_size) {
            out->reason = TRR_IMG_BASE;
            out->detail = "the RIP-relative target points outside the module image, "
                          "so it is not a global this module owns";
            return WC_REFUSED;
        }
        p->op        = P_CONVERT_IMG;
        p->const_val = tgt - image_base_va;
        p->srcw      = src_bits;
        p->sgn       = sign;
        p->words     = const_words(p->const_val) + 1u;
        return WC_MINE;
    }
    if (k == MB_OTHER) {
        if (image_base_va == 0 || image_size == 0) {
            out->reason = TRR_IMG_BASE;
            out->detail = "a register-base operand is translatable, but the module's "
                          "image base and size were not supplied";
            return WC_REFUSED;
        }
        if (!map_guest_base(gbase, &bhost)) {
            out->reason = TRR_REGISTER;
            out->detail = "movzx/movsx: base register outside the mapped set";
            return WC_REFUSED;
        }
        p->op        = P_CONVERT_GUEST;
        p->rn        = bhost;
        p->delta     = in->disp;
        p->const_val = image_base_va;
        p->img_size  = image_size;
        p->acc_bytes = access_bytes(src_bits);
        p->srcw      = src_bits;
        p->sgn       = sign;
        p->words     = guest_mem_words(in->disp, image_base_va, image_size, 1u);
        return WC_MINE;
    }
    out->reason = TRR_GUEST_MEM;
    out->detail = "movzx/movsx from a memory operand this translator does not model";
    return WC_REFUSED;
}


/* Whether a plan uses the guest stack at all, which decides if the X14/X15 frame
 * record has to be emitted. Reading the rd/rn/rm fields is safe because a plan is
 * zero-initialised and neither X14 nor X15 is register 0. */
static int plan_uses_gstack(const plan *p)
{
    switch (p->op) {
    case P_PUSH_REG: case P_POP_REG: case P_PUSH_IMM:
    case P_LEAVE: case P_ST_LOCAL: case P_LD_LOCAL: case P_ST_LOCAL_IMM:
    case P_ADD_LOCAL_IMM: case P_SUB_LOCAL_IMM: case P_CMP_LOCAL_IMM:
        return 1;
    default: break;
    }
    return p->rd == HOST_RSP || p->rd == HOST_RBP ||
           p->rn == HOST_RSP || p->rn == HOST_RBP ||
           p->rm == HOST_RSP || p->rm == HOST_RBP;
}

/* Whether the X19/X20 image-base frame record has to be emitted.
 *
 * Deliberately NOT the shape of plan_uses_gstack above. That one falls through to
 * a register-field test, which is right for it because any operation touching X14
 * or X15 needs the record. Here the same fall-through would be a bug: a plain
 * `push rax` has rd == HOST_RSP, so it would demand the image-base record without
 * ever using X19, and the function would push and pop a register the caller never
 * set up. Only the two image accesses read X19, so only they count. */
static int plan_uses_imgbase(const plan *p)
{
    return p->op == P_LD_IMG || p->op == P_ST_IMG
        || p->op == P_LD_GUEST || p->op == P_ST_GUEST
        || p->op == P_ADD_IMG_IMM || p->op == P_SUB_IMG_IMM
        || p->op == P_CMP_IMG_IMM || p->op == P_ST_IMG_IMM
        || p->op == P_ADD_GUEST_IMM || p->op == P_SUB_GUEST_IMM
        || p->op == P_CMP_GUEST_IMM || p->op == P_ST_GUEST_IMM
        || p->op == P_CONVERT_GUEST || p->op == P_CONVERT_IMG
        /* An indirect call reads its target from a cell in the image, so it needs
         * the base register exactly as the image-relative loads and stores do. */
        || (p->op == P_CALL_IAT && p->indirect);
}

/* Plans a conditional jump from its condition nibble. Both encodings call this,
 * so the short and near forms cannot drift apart in which flags they read: the
 * only difference between them is where the nibble lives and how wide the
 * displacement is, and the decoder has already resolved the second. */
static tr_status plan_jcc(unsigned nibble, uint64_t va, const x86_insn *in,
                          plan *p, tr_func *out)
{
    if (!jcc_cond(nibble, &p->cond)) {
        out->reason = TRR_PARITY;
        out->detail = "JP/JNP: AArch64 has no parity flag";
        return TR_UNSUPPORTED;
    }
    p->op = P_JCC;
    p->target_va = va + in->len + (uint64_t)(int64_t)in->imm;
    p->words = 1u;
    return TR_OK;
}

/* Plans one guest instruction: decides the operation, the registers, and how many
 * ARM64 words it will emit. No emission happens here, so the layout pass has sizes
 * before any displacement is needed. */
static tr_status plan_one(const uint8_t *code, size_t code_len, uint32_t off,
                          uint64_t base_va, uint64_t image_base_va,
                          uint64_t image_size,
                          tr_resolve_fn resolve, void *user,
                          plan *p, tr_func *out)
{
    x86_insn   in;
    x86_status st;
    uint64_t   va = base_va + off;
    int        is_grp1;

    memset(p, 0, sizeof(*p));
    p->off = off;
    p->guest_va = va;

    st = x86_decode(code + off, code_len - off, va, &in);
    out->fail_va = va;
    out->fail_op_len = (code_len - off >= 3) ? 3u : (uint8_t)(code_len - off);
    memcpy(out->fail_op, code + off, out->fail_op_len);
    out->fail_map = 0;
    if (st == X86_NEED_MORE) { out->reason = TRR_DECODE;
                               out->detail = "function ends mid-instruction";
                               return TR_INVALID; }
    if (st == X86_INVALID)   { out->reason = TRR_DECODE; out->detail = "not a legal 64-bit instruction";
                               return TR_INVALID; }
    if (st == X86_UNSUPPORTED) { out->reason = TRR_DECODE; out->detail = "decoder does not model this encoding";
                               return TR_UNSUPPORTED; }
    if (in.len == 0 || off + in.len > code_len) {
        out->reason = TRR_DECODE; out->detail = "decoder returned an unusable length";
        return TR_INVALID;
    }
    p->guest_len = in.len;
    out->fail_from_plan = 0;

    /* Record this instruction as the candidate culprit before anything below can
     * refuse it. Every refusal path then reports the opcode the decoder really
     * saw, including prefixes and the map, instead of the sweep having to guess
     * which byte stopped the translation. */
    out->fail_va = va;
    out->fail_op_len = in.op_len;
    out->fail_map = in.map;
    out->fail_rex = in.rex;
    out->fail_has_modrm = in.has_modrm;
    out->fail_modrm = in.has_modrm ? in.modrm : 0;
    memcpy(out->fail_op, in.op, sizeof(out->fail_op));

    if (in.p66 || in.p67 || in.pf2 || in.pf3 || in.lock || in.seg ||
        (in.flags & X86F_REP) != 0) {
        out->reason = TRR_PREFIX; out->detail = "a prefix that changes meaning is present";
        return TR_UNSUPPORTED;
    }
    if (in.op_len != 1 && !(in.map == 1 && in.op_len == 2)) {
        out->reason = TRR_UNSUPPORTED_OP; out->detail = "three-byte opcode maps are outside the subset";
        return TR_UNSUPPORTED;
    }

    /* ---- two-byte map: 0F 8x is the rel32 form of Jcc ----
     *
     * The condition nibble is in op[1], NOT op[0]. For every two-byte opcode the
     * decoder stores op[0] = 0x0F, the escape, and op[1] = the byte that says
     * which instruction it is. Testing op[0] against 0x80..0x8F therefore can
     * never be true, and this case was dead from the day it was written: every
     * near conditional jump fell through to the refusal below it.
     *
     * Nothing caught it, because the fall-through refusal is also correct for the
     * two-byte opcodes that really are outside the subset - which is nearly all of
     * them - so the tests passed and the behaviour looked intentional. It only
     * became visible as a cost: measured on a shipped bundle, 0F 84 alone was
     * blocking 8 functions and 0F 88 one more, ahead of every SSE instruction.
     *
     * This is the same mistake the refusal histogram made, indexing two-byte
     * opcodes by their escape byte and reporting 19 different instructions as
     * "0F 0F". Both come from assuming op[0] identifies the instruction. It
     * identifies the map; the last byte the decoder recorded identifies the
     * instruction, which is what tr_fail_opcode() exists to say. */
    if (in.map == 1 && (in.op[1] == 0xB6u || in.op[1] == 0xB7u ||
                        in.op[1] == 0xBEu || in.op[1] == 0xBFu)) {
        int r = plan_width_convert(&in, p, out, image_base_va, image_size);
        if (r == WC_MINE) return TR_OK;
        if (r == WC_REFUSED) return TR_UNSUPPORTED;
    }
    if (in.op_len == 1 && in.op[0] == 0x63u) {
        /* movsxd, which needs REX.W: without it the encoding is a 32-bit destination
         * taking a sign-extended 16-bit source, and AArch64 has no single load or
         * bit-field operation for that pair - the Wt form of a word sign-extend is not
         * an instruction. It still gets its own refusal, with the reason in the detail,
         * rather than landing in the bucket that reports "outside the translated
         * subset" for an opcode this file otherwise handles. */
        if (!in.rex_w) {
            out->reason = TRR_UNSUPPORTED_OP;
            out->detail = "movsxd with a 32-bit destination: a word sign-extended into "
                          "a 32-bit register has no single AArch64 equivalent, since "
                          "the Wt form of LDRSW is not an instruction";
            return TR_UNSUPPORTED;
        }
        int r = plan_width_convert(&in, p, out, image_base_va, image_size);
        if (r == WC_MINE) return TR_OK;
        if (r == WC_REFUSED) return TR_UNSUPPORTED;
    }
    if (in.map == 1) {
        if (in.op[1] >= 0x80u && in.op[1] <= 0x8Fu)
            return plan_jcc(in.op[1] & 0xFu, va, &in, p, out);
        /* Multi-byte NOP, which is what compilers emit as alignment padding at the top
         * of a function - so refusing it kills a function on its own prologue padding
         * before any real instruction is reached. The ModRM operand is ignored rather
         * than modelled: a NOP performs no memory access, so there is nothing to
         * bounds-check and no addressing form to refuse. */
        if (in.op[1] == 0x1Fu) {
            p->op = P_NOP; p->words = 0u; return TR_OK;
        }
        out->reason = TRR_UNSUPPORTED_OP; out->detail = "two-byte opcode outside the subset";
        return TR_UNSUPPORTED;
    }

    is_grp1 = (in.op[0] == 0x83 || in.op[0] == 0x81);

    if (in.op[0] == 0x90 && !in.rex_b) {
        /* NOP, and the prefix decides rather than the opcode byte alone: REX.B + 0x90
         * is `xchg r8, eax`, a real instruction with a real effect, so accepting it
         * here would silently delete a register exchange. REX.W + 0x90 is
         * `xchg rax, rax`, which is a no-op, so it stays accepted.
         *
         * Zero words, not one. A NOP that cost an instruction would inflate every
         * function by the padding its compiler put in it, and the padding is never
         * executed as anything but a fall-through. */
        p->op = P_NOP; p->words = 0u; return TR_OK;
    }
    if (in.op[0] == 0xC3 && in.rex == 0 && in.mod == 0) {
        p->op = P_RET; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0xC2) {
        /* RET imm16 pops arguments off the guest stack on its way out. This
         * translator's epilogue restores X14 to its entry value unconditionally,
         * which is right for a callee that does not change the caller's stack
         * pointer and wrong for one that does. Refusing is the honest outcome:
         * emitting a plain RET here would return with the caller's stack pointer
         * 8 or 16 bytes off, and the caller would then read its own locals from
         * the wrong addresses. */
        out->reason = TRR_STACK;
        out->detail = "ret imm16 pops arguments, which changes the caller's stack pointer";
        return TR_UNSUPPORTED;
    }
    /* call rel32. The target is a guest address and the host address of its
     * translated code is not knowable here, so the resolver is asked for a slot in the
     * call table and the emitted code loads the target out of that slot at run time.
     * With no resolver, or one that does not know this target, the refusal is the same
     * as it always was: nothing is guessed at. */
    if (in.op[0] == 0xE8) {
        uint64_t tgt = va + in.len + (uint64_t)(int64_t)in.imm;
        uint64_t ans = resolve ? resolve(tgt, TR_Q_CALL_TARGET, user) : 0;

        if ((ans & TR_GUEST_CALL) == 0u) {
            out->reason = TRR_NEEDS_TARGET;
            out->detail = "call rel32: no call-table slot is known for this target";
            return TR_UNSUPPORTED;
        }
        /* The mirror of the check at the import site, and for the same reason: this one
         * already required its own tag, but requiring TR_GUEST_CALL is not the same as
         * rejecting TR_ABI_HOST alongside it, and a value carrying both would have the
         * host-ABI bit materialised into the slot offset. */
        if (ans & ((uint64_t)TR_ABI_TAG_MASK & ~(uint64_t)TR_GUEST_CALL)) {
            out->reason = TRR_NEEDS_TARGET;
            out->detail = "call rel32: the answer also carries a host-ABI tag";
            return TR_UNSUPPORTED;
        }
        ans &= ~(uint64_t)TR_GUEST_CALL;
        p->op = P_CALL_TABLE;
        p->const_val = ans;
        /* Constant, add the table base, load the slot, branch. */
        p->words = const_words(ans) + 3u;
        return TR_OK;
    }
    if (in.op[0] == 0xEB || in.op[0] == 0xE9) {
        p->op = P_JMP;
        p->target_va = va + in.len + (uint64_t)(int64_t)in.imm;
        p->words = 1u;
        return TR_OK;
    }
    /* jcc rel8, the short form: 70-7F, nibble in the low four bits of op[0]. */
    if (in.op[0] >= 0x70u && in.op[0] <= 0x7Fu)
        return plan_jcc(in.op[0] & 0xFu, va, &in, p, out);

    if (in.op[0] == 0xFF && in.reg == 2 && (in.flags & X86F_CALL)) {
        uint64_t iat_va = va + in.len + (uint64_t)(int64_t)in.disp;
        uint64_t host;
        if ((in.flags & X86F_RIP_REL) && in.rip_rel_target != iat_va) {
            out->reason = TRR_INTERNAL; out->detail = "RIP-relative target disagrees with the decoder";
            return TR_INVALID;
        }
        if (in.mod != 0 || in.rm != 5) {
            out->reason = TRR_NEEDS_TARGET; out->detail = "call target is not a RIP-relative import slot";
            return TR_UNSUPPORTED;
        }
        host = resolve ? resolve(iat_va, TR_Q_IMPORT_CELL, user) : 0;

        /* Whether the cell is the caller's own. A RIP-relative FF /2 that lands
         * inside this module's image is an import call by construction, and its
         * offset from the image base is knowable right here without asking anybody.
         * That matters for a reason no resolver can fix: "which module owns this
         * address" is not answerable from the address alone, because a PE's declared
         * image base is a preference and two modules are free to declare the same
         * one - then their guest VA ranges coincide exactly and any span test picks
         * whichever module came first. The caller's own image_base_va has no such
         * ambiguity, and it is the value the emitted code will have in X19. */
        {
            int      own_cell = image_base_va != 0 && image_size != 0 &&
                                iat_va >= image_base_va &&
                                (iat_va - image_base_va) + 8u <= image_size;
            uint64_t own_rva  = iat_va - image_base_va;

            if (host == 0) {
                if (!own_cell) {
                    out->iat_va = iat_va;
                    out->reason = TRR_NEEDS_TARGET;
                    out->detail = "no host address known for this import slot yet";
                    return TR_NEEDS_TARGET;
                }
                /* Nobody answered, and nobody has to. The cell is this module's own,
                 * so load it through X19 and call whatever the loader put there. */
                host = own_rva | TR_ABI_HOST | TR_ABI_INDIRECT;
            }
            if (host & ((uint64_t)TR_ABI_TAG_MASK &
                        ~((uint64_t)TR_ABI_HOST | (uint64_t)TR_ABI_INDIRECT))) {
                out->reason = TRR_NEEDS_TARGET;
                out->detail = "the resolver answered an import slot with a tag this call "
                              "site does not handle";
                return TR_UNSUPPORTED;
            }
            if ((host & TR_ABI_INDIRECT) != 0u && own_cell) {
                /* For an indirect cell the constant is a displacement from X19, so
                 * only the caller-relative offset can be correct. A resolver that
                 * computed it against some other module's declared base - which is
                 * what a colliding preferred base makes it do - is not wrong about
                 * the tags and is unreachably wrong about the number. */
                host = own_rva | (host & ((uint64_t)TR_ABI_HOST |
                                          (uint64_t)TR_ABI_INDIRECT));
            }
        }
        p->host_abi  = (host & TR_ABI_HOST) != 0u;
        p->indirect  = (host & TR_ABI_INDIRECT) != 0u;
        host        &= ~((uint64_t)TR_ABI_HOST | (uint64_t)TR_ABI_INDIRECT);
        if (p->indirect && !p->host_abi) {
            /* An indirect cell only makes sense for a host call. A guest-to-guest
             * call through a cell would need the guest's own translated code to be
             * findable by address, which is the runtime dispatcher's job and not
             * built yet; refusing says that instead of emitting a half-meaning. */
            out->reason = TRR_NEEDS_TARGET;
            out->detail = "an indirect call cell needs TR_ABI_HOST as well";
            return TR_UNSUPPORTED;
        }
        if (p->indirect && image_base_va == 0) {
            out->reason = TRR_IMG_BASE;
            out->detail = "an indirect call reaches its cell through the image base, "
                          "which was not supplied";
            return TR_UNSUPPORTED;
        }
        p->op = P_CALL_IAT;
        p->const_val = host;
        /* Indirect costs three words after the constant - add the base, load the
         * cell, branch - where a direct target costs one. The count has to match what
         * the emitter pushes or the layout cross-check reports TRR_INTERNAL. */
        p->words = const_words(host) + (p->indirect ? 3u : 1u)
                 + (p->host_abi ? ABI_BRIDGE_WORDS : 0u);
        return TR_OK;
    }
    /* mov r32, imm32 - the shortest and one of the commonest ways to load a
     * constant. The result zero-extends into the full 64-bit register, so the W
     * form of MOVZ is exactly right and nothing has to be masked afterwards.
     *
     * REX.W turns this opcode into mov r64, imm64, a ten-byte encoding. That used
     * to be refused as outside the subset, and the refusal was wrong: the decoder
     * carries all eight immediate bytes and MOVZ+MOVK materialises any 64-bit value
     * exactly, so an exact translation was being turned away. What must still never
     * happen is truncating to 32 bits - that is a plausible wrong constant. It
     * blocked 142 functions in a real game bundle, more than any SSE instruction. */
    if ((in.op[0] & 0xF8u) == 0xB8u && !in.has_modrm) {
        if (in.rex_w) {
            if (in.imm_len != 8) {
                /* Not a refusal but an internal error: the encoding is ten bytes by
                 * definition, so a different immediate length means the decoder and
                 * this layer disagree about what was read. */
                out->reason = TRR_INTERNAL;
                out->detail = "mov r64,imm64: the decoder did not report 8 immediate bytes";
                return TR_INVALID;
            }
            if (!map_guest_reg((unsigned)(in.op[0] & 7u), in.rex_b, &p->rd)) {
                out->reason = TRR_REGISTER;
                out->detail = "mov r64,imm64: register outside the mapped set";
                return TR_UNSUPPORTED;
            }
            p->op = P_MOV_IMM;
            p->w32 = 0;
            p->const_val = in.imm;              /* all 64 bits, unmodified */
            p->words = const_words_w(p->const_val, 0);
            return TR_OK;
        }
        if (in.rex_r || in.rex_x) {
            out->reason = TRR_UNSUPPORTED_OP;
            out->detail = "mov r32, imm32 carries a REX bit that has no meaning there";
            return TR_UNSUPPORTED;
        }
        if (!map_guest_reg((unsigned)(in.op[0] & 7u), in.rex_b, &p->rd)) {
            out->reason = TRR_REGISTER;
            out->detail = "mov r32,imm32: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_MOV_IMM;
        p->w32 = 1;
        p->const_val = (uint64_t)(uint32_t)in.imm;   /* zero-extends, not sign- */
        p->words = const_words_w(p->const_val, 1);
        return TR_OK;
    }
    /* lea r64|r32, m - load the ADDRESS, not the contents. No memory is read, so
     * this is arithmetic on an address the instruction already encodes, and it is
     * exact in every form handled here. It blocked 266 functions in a real game
     * bundle, which is what makes it worth doing before anything that needs a
     * general guest memory model.
     *
     * Three cases, and they differ in where the address comes from:
     *   RIP-relative  the address is a guest VA fixed by the encoding, so it is a
     *                 constant. Baking a guest VA into the output is not the same
     *                 mistake as baking a host address: the guest image is never
     *                 relocated here, so its VAs are the ones in its PE header, and
     *                 ptc keys on a hash of the guest bytes so a different image
     *                 cannot reuse the translation.
     *   RBP/RSP       the base is live in X15/X14, so this is an add or subtract
     *                 against it - and it needs the guest stack arena, which the
     *                 plan picks up because rn is X14 or X15.
     *   absolute SIB  refused rather than guessed at: whether the 32-bit disp is
     *                 sign- or zero-extended into the 64-bit address is exactly the
     *                 kind of detail that produces a wrong pointer with no symptom.
     */
    if (in.op[0] == 0x8D && in.has_modrm && in.mod != 3) {
        unsigned      gbase = 0, vreg;
        mem_base_kind k = classify_mem_base(&in, &gbase);
        int           w32 = !in.rex_w;
        int64_t       d = in.disp;

        if (!map_guest_reg(in.reg, in.rex_r, &vreg)) {
            out->reason = TRR_REGISTER;
            out->detail = "lea: destination register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        if (k == MB_RIP_REL) {
            p->op = P_MOV_IMM;
            p->rd = vreg;
            p->w32 = w32;
            /* A 32-bit lea truncates the address and zero-extends, which the W form
             * of MOVZ does by itself. */
            p->const_val = w32 ? (uint64_t)(uint32_t)in.rip_rel_target
                               : in.rip_rel_target;
            p->words = const_words_w(p->const_val, w32);
            return TR_OK;
        }
        if (k == MB_ABS) {
            out->reason = TRR_ABS_ADDR;
            out->detail = "lea from an absolute disp32: extending it to 64 bits is "
                          "not defined the same way by every reading of the "
                          "encoding, so it is refused rather than guessed at";
            return TR_UNSUPPORTED;
        }
        if (k == MB_INDEX) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "lea with a scaled index register: needs a shift and a "
                          "second guest register";
            return TR_UNSUPPORTED;
        }
        /* A base in a general guest register.
         *
         * lea dereferences nothing - it is address arithmetic that leaves its result
         * in a register - so the base may be ANY mapped guest register and no bounds
         * check applies. That is what separates it from the loads and stores, which
         * have to bound a pointer they are about to read through. Refusing this left
         * 168 functions on a real module stopping at an instruction that needs one
         * ADD, and the emission below already handled an arbitrary p->rn: the only
         * thing missing was naming the register.
         *
         * REX.B is already folded into gbase by classify_mem_base, so the extended
         * flag here is 0 - passing it again would select a different register. */
        if (k != MB_STACK) {
            unsigned vbase;
            if (!map_guest_base(gbase, &vbase)) {
                out->reason = TRR_REGISTER;
                out->detail = "lea: base register outside the mapped set";
                return TR_UNSUPPORTED;
            }
            p->op = P_LEA_IMM;
            p->rd = vreg;
            p->rn = vbase;
            p->delta = d;
            p->w32 = w32;
            if ((d >= 0 && d <= 0xFFF) || (d < 0 && d >= -0xFFF))
                p->words = 1u;
            else
                p->words = const_words_w((uint64_t)(d < 0 ? -d : d), 0) + 1u;
            return TR_OK;
        }
        p->op = P_LEA_IMM;
        p->rd = vreg;
        p->rn = (gbase == 4u) ? HOST_RSP : HOST_RBP;
        p->delta = d;
        p->w32 = w32;
        /* ADD/SUB immediate carry an unsigned 12-bit field. Outside it the
         * displacement is materialised in X16 and the register form used, which is
         * exact and only costs the words it needs. */
        if ((d >= 0 && d <= 0xFFF) || (d < 0 && d >= -0xFFF))
            p->words = 1u;
        else
            p->words = const_words_w((uint64_t)(d < 0 ? -d : d), 0) + 1u;
        return TR_OK;
    }

    /* mov r/m32, imm32 with mod=3 is the same operation through a different
     * opcode; without REX.W it zero-extends, with REX.W it sign-extends. */
    if (in.op[0] == 0xC7 && in.has_modrm && in.mod == 3 && in.reg == 0) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rd)) {
            out->reason = TRR_REGISTER; out->detail = "mov imm: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_MOV_IMM;
        p->w32 = in.rex_w ? 0 : 1;
        /* REX.W sign-extends the 32-bit immediate to 64; without it the write is
         * 32-bit and zero-extends. Same opcode, opposite extension, and choosing
         * the wrong one is a value that looks right in a debugger's 32-bit view. */
        p->const_val = in.rex_w ? (uint64_t)(int64_t)(int32_t)in.imm
                                : (uint64_t)(uint32_t)in.imm;
        p->words = const_words_w(p->const_val, p->w32);
        return TR_OK;
    }
    if (in.op[0] == 0x89 && in.has_modrm && in.mod == 3) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rd) ||
            !map_guest_reg(in.reg, in.rex_r, &p->rn)) {
            out->reason = TRR_REGISTER; out->detail = "mov reg: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_MOV_REG; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x8B && in.has_modrm && in.mod == 3) {
        /* mov r, r/m where the source is a register too. This is the same operation
         * as 0x89 above with the two operands swapped: 0x89 carries the source in
         * the reg field and the destination in rm, 0x8B carries the destination in
         * reg and the source in rm. Both are one MOV, and both are mod=3, so neither
         * touches memory.
         *
         * The register form of 0x89 was supported while this one was refused, which
         * no design decision produced - it was an omission. Compilers emit the two
         * freely and pick between them by which operand is already in the reg field,
         * so accepting one and refusing the other loses a large fraction of real
         * code for no reason at all. The memory form of 0x8B is handled separately
         * below and is unaffected: it requires mod != 3. */
        if (!map_guest_reg(in.reg, in.rex_r, &p->rd) ||
            !map_guest_reg(in.rm, in.rex_b, &p->rn)) {
            out->reason = TRR_REGISTER; out->detail = "mov reg: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_MOV_REG; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x31 && in.has_modrm && in.mod == 3) {
        /* Only the zeroing idiom. A real two-operand xor needs the value AND the
         * flags it sets, and modelling half of it would be a guess. */
        unsigned a, b;
        if ((in.rm | (in.rex_b ? 8u : 0u)) != (in.reg | (in.rex_r ? 8u : 0u))) {
            out->reason = TRR_XOR_TWO; out->detail = "xor with two different operands is outside the subset";
            return TR_UNSUPPORTED;
        }
        if (!map_guest_reg(in.rm, in.rex_b, &a) || !map_guest_reg(in.reg, in.rex_r, &b)) {
            out->reason = TRR_REGISTER; out->detail = "xor: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_ZERO; p->rd = a; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x01 && in.has_modrm && in.mod == 3) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rd) ||
            !map_guest_reg(in.reg, in.rex_r, &p->rn)) {
            out->reason = TRR_REGISTER; out->detail = "add reg: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_ADD_REG; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x29 && in.has_modrm && in.mod == 3) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rd) ||
            !map_guest_reg(in.reg, in.rex_r, &p->rn)) {
            out->reason = TRR_REGISTER; out->detail = "sub reg: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_SUB_REG; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x39 && in.has_modrm && in.mod == 3) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rn) ||
            !map_guest_reg(in.reg, in.rex_r, &p->rm)) {
            out->reason = TRR_REGISTER; out->detail = "cmp reg: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_CMP_REG; p->sets_flags = 1; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (in.op[0] == 0x85 && in.has_modrm && in.mod == 3) {
        if (!map_guest_reg(in.rm, in.rex_b, &p->rn) ||
            !map_guest_reg(in.reg, in.rex_r, &p->rm)) {
            out->reason = TRR_REGISTER; out->detail = "test: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = P_TEST_REG; p->sets_flags = 1; p->w32 = !in.rex_w; p->words = 1u; return TR_OK;
    }
    if (is_grp1 && in.has_modrm && in.mod == 3 &&
        (in.reg == 0 || in.reg == 5 || in.reg == 7)) {
        int64_t value = (in.op[0] == 0x83) ? (int64_t)(int8_t)in.imm
                                           : (int64_t)(int32_t)in.imm;
        if (!map_guest_reg(in.rm, in.rex_b, &p->rd)) {
            out->reason = TRR_REGISTER; out->detail = "grp1: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        if (in.reg == 0) {          /* ADD */
            p->op = P_ADD_IMM; p->delta = value;
        } else if (in.reg == 5) {   /* SUB */
            p->op = P_SUB_IMM; p->delta = -value;
        } else {                    /* CMP */
            p->op = P_CMP_IMM; p->delta = value; p->sets_flags = 1;
        }
        /* ADD and SUB write flags too, and x86's do, so the emitted form sets them -
         * except in the one combination where the directions disagree. Until this, a
         * `add rax,1` followed by `jz` was refused for want of flags that the guest
         * instruction really does produce. */
        if (p->op != P_CMP_IMM)
            p->sets_flags = grp1_flags_exact(in.reg == 5, p->delta);
        /* The ARM64 immediate field is unsigned 12 bits, so the signed effect has
         * to fit in either direction. Outside that, a scratch register and a
         * register-form op would be needed; refusing is honest. */
        {
            /* p->delta is already the signed arithmetic effect: the opcode was
             * applied when it was planned, so a SUB stored the negated immediate.
             * Deciding the ARM64 form from the sign here is correct precisely
             * because the operation was settled earlier and independently. */
            if (p->delta > 0xFFF || p->delta < -0xFFF) {
                out->reason = TRR_IMM_RANGE; out->detail = "immediate does not fit in 12 bits";
                return TR_UNSUPPORTED;
            }
        }
        p->w32 = !in.rex_w;
        p->words = 1u;
        return TR_OK;
    }

    /* GRP1 with a MEMORY destination - 0x83 (imm8, sign-extended) and 0x81 (imm32),
     * /0 ADD, /5 SUB, /7 CMP. Measured as the second largest blocker on a real game
     * module: 459 functions stopped at 0x83 and 109 at 0x81, while the register form
     * of the same group was already supported. This is the same operation with the
     * operand in a stack slot instead of in a register, which is what a compiler emits
     * for a spill, a stack argument, or a counter it chose not to keep live.
     *
     * Read-modify-write, because AArch64 has no arithmetic instruction with a memory
     * operand: load into the scratch register, apply the immediate, store back. CMP
     * stops after the compare and sets flags, so a following jcc uses it exactly as it
     * uses the register form.
     *
     * 0x80, the byte-width form of the same group, is deliberately absent: it needs
     * LDURB/STURB, which the emitter does not have, and a byte store bolted onto a
     * 64-bit read-modify-write would silently widen the guest's operand.
     *
     * The same four refusals as C7 with a memory destination, in the same order, so a
     * function refused by one is refused identically by the other. */
    if (is_grp1 && in.has_modrm && in.mod != 3 &&
        (in.reg == 0 || in.reg == 5 || in.reg == 7)) {
        unsigned      gbase = 0;
        int64_t       d = in.disp;
        int64_t       value;
        mem_base_kind k = classify_mem_base(&in, &gbase);

        value = (in.op[0] == 0x83) ? (int64_t)(int8_t)in.imm
                                   : (int64_t)(int32_t)in.imm;

        /* A RIP-relative global: the destination the 305 remaining refusals were
         * naming. Same bounds check the image loads and stores make, for the same
         * reason - a displacement that leaves the image would read whatever the host
         * has past the mapping, and nothing at run time would notice. */
        if (k == MB_RIP_REL) {
            uint64_t tgt = in.rip_rel_target;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand is translatable, but the "
                              "module's image base was not supplied";
                return TR_UNSUPPORTED;
            }
            if (tgt < image_base_va || tgt - image_base_va >= image_size) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand points outside the module "
                              "image, so it is not a global this module owns";
                return TR_UNSUPPORTED;
            }
            p->const_val = tgt - image_base_va;      /* the RVA */
            p->imm2      = value;
            if (in.reg == 0) {
                p->op = P_ADD_IMG_IMM;
            } else if (in.reg == 5) {
                p->op = P_SUB_IMG_IMM;
                p->imm2 = -value;
            } else {
                p->op = P_CMP_IMG_IMM;
                p->sets_flags = 1;
            }
            if (p->op != P_CMP_IMG_IMM)
                p->sets_flags = grp1_flags_exact(in.reg == 5, p->imm2);
            if (p->imm2 > 0xFFF || p->imm2 < -0xFFF) {
                out->reason = TRR_IMM_RANGE;
                out->detail = "immediate does not fit in 12 bits";
                return TR_UNSUPPORTED;
            }
            /* RVA into X17, then load/apply/store - and for CMP just load/compare. */
            p->words = const_words_w(p->const_val, 0)
                     + ((p->op == P_CMP_IMG_IMM) ? 2u : 3u);
            p->w32 = !in.rex_w;
            return TR_OK;
        }

        /* Split by the kind of destination rather than reported as one bucket.
         * Implementing the RIP-relative form moved 294 functions off this reason and
         * left them here, which says nothing about what they actually need: an
         * absolute disp32 wants a relocation, a scaled index wants a shift and a
         * second live register, and a pointer in a register wants a run-time bounds
         * check wrapped around the read-modify-write. Those are three different
         * increments of three different sizes, and one message hides which is worth
         * doing next. */
        if (k == MB_ABS) {
            out->reason = TRR_ABS_ADDR;
            out->detail = "grp1 with an absolute disp32 destination: the target is a "
                          "guest virtual address in the encoding, so it needs a "
                          "relocation rather than a base register";
            return TR_UNSUPPORTED;
        }
        if (k == MB_INDEX) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "grp1 with a scaled index destination: needs a shift and a "
                          "second guest register live across the read-modify-write";
            return TR_UNSUPPORTED;
        }
        /* A destination in a guest pointer register. The bounds check the loads and
         * stores through a guest pointer already make is what this needed, wrapped
         * around a read-modify-write instead of a single access. A pointer into a heap,
         * another module or the guest stack fails that check and takes the trap, which
         * is the honest outcome: there is still no general guest address space, and
         * inventing a plausible value for one would be worse than stopping. */
        if (k == MB_OTHER) {
            unsigned bhost;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a register-base operand is translatable, but the "
                              "module's image base and size were not supplied";
                return TR_UNSUPPORTED;
            }
            if (!map_guest_base(gbase, &bhost)) {
                out->reason = TRR_REGISTER;
                out->detail = "grp1: base register outside the mapped set";
                return TR_UNSUPPORTED;
            }
            if (in.reg == 0) {
                p->op = P_ADD_GUEST_IMM;
            } else if (in.reg == 5) {
                p->op = P_SUB_GUEST_IMM;
            } else {
                p->op = P_CMP_GUEST_IMM;
                p->sets_flags = 1;
            }
            p->rn        = bhost;
            p->delta     = d;
            p->imm2      = (in.reg == 5) ? -value : value;
            p->const_val = image_base_va;
            p->img_size  = image_size;
            p->acc_bytes = in.rex_w ? 8u : 4u;
            p->w32       = !in.rex_w;
            if (p->op != P_CMP_GUEST_IMM)
                p->sets_flags = grp1_flags_exact(in.reg == 5, p->imm2);
            if (p->imm2 > 0xFFF || p->imm2 < -0xFFF) {
                out->reason = TRR_IMM_RANGE;
                out->detail = "immediate does not fit in 12 bits";
                return TR_UNSUPPORTED;
            }
            p->words = guest_mem_words(d, image_base_va, image_size,
                                       (p->op == P_CMP_GUEST_IMM) ? 2u : 3u);
            return TR_OK;
        }
        if (k != MB_STACK) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "grp1 with a memory destination this translator does not "
                          "model";
            return TR_UNSUPPORTED;
        }
        if (gbase == 5u && d >= 0) {
            out->reason = TRR_STACK;
            out->detail = "a non-negative RBP displacement reaches into the caller's "
                          "frame, which this model does not lay out";
            return TR_UNSUPPORTED;
        }
        if (gbase == 4u && d < 0) {
            out->reason = TRR_STACK;
            out->detail = "a negative RSP displacement is the red zone, which is "
                          "unmapped below the guest stack arena";
            return TR_UNSUPPORTED;
        }
        if (!a64_imm9_range_ok((int)d)) {
            out->reason = TRR_IMM_RANGE;
            out->detail = "stack displacement does not fit a signed 9-bit offset";
            return TR_UNSUPPORTED;
        }

        p->delta = d;                            /* where the slot is */
        p->rn    = (gbase == 4u) ? HOST_RSP : HOST_RBP;
        p->imm2      = value;                    /* what to do to it */
        if (in.reg == 0) {
            p->op = P_ADD_LOCAL_IMM;
            p->words = 3u;                       /* load, add, store */
        } else if (in.reg == 5) {
            p->op = P_SUB_LOCAL_IMM;
            /* The negated effect, matching what the register form stores in delta, so
             * one signed number decides the AArch64 encoding in both places. */
            p->imm2 = -value;
            p->words = 3u;
        } else {
            p->op = P_CMP_LOCAL_IMM;
            p->sets_flags = 1;
            p->words = 2u;                       /* load, compare - nothing written */
        }
        if (p->op != P_CMP_LOCAL_IMM)
            p->sets_flags = grp1_flags_exact(in.reg == 5, p->imm2);
        /* The immediate still has to fit AArch64's unsigned 12-bit field in whichever
         * direction the operation ended up needing. Checked after the operation is
         * settled, as the register form does, because the bound is on the effect and
         * not on the source immediate. */
        if (p->imm2 > 0xFFF || p->imm2 < -0xFFF) {
            out->reason = TRR_IMM_RANGE;
            out->detail = "immediate does not fit in 12 bits";
            return TR_UNSUPPORTED;
        }
        p->w32 = !in.rex_w;
        return TR_OK;
    }

    /* ---- guest stack ----
     *
     * push/pop are single-byte opcodes with the register in the low three bits,
     * extended by REX.B. Only REX.B is meaningful here, so a REX.R or REX.X on a
     * push is a malformed encoding and is refused rather than ignored. */
    if ((in.op[0] & 0xF8u) == 0x50u || (in.op[0] & 0xF8u) == 0x58u) {
        unsigned g;
        int is_push = (in.op[0] & 0xF8u) == 0x50u;
        if (in.rex_r || in.rex_x) {
            out->reason = TRR_UNSUPPORTED_OP;
            out->detail = "push/pop carries a REX bit that has no meaning there";
            return TR_UNSUPPORTED;
        }
        g = (unsigned)(in.op[0] & 7u) | (in.rex_b ? 8u : 0u);
        /* PUSH RSP and POP RSP are refused deliberately, and this is the one
         * place where a refusal is chosen over an encoding that would be
         * plausible. `push rsp` is ambiguous in the x86 architecture itself: the
         * value pushed is RSP after the decrement on implementations since the
         * Pentium, while STR with pre-indexed writeback stores the value from
         * before it. That is an 8-byte difference in a word that gets read back
         * later. `pop rsp` would need ARM64's Rt == Rn post-index corner case to
         * come out right. Neither is worth guessing at, and neither is common. */
        if (g == 4u) {
            out->reason = TRR_STACK;
            out->detail = is_push
                ? "push rsp: the pushed value is ambiguous between the pre- and "
                  "post-decrement stack pointer"
                : "pop rsp: would depend on an ARM64 writeback corner case";
            return TR_UNSUPPORTED;
        }
        if (!map_guest_reg(g, 0, &p->rd)) {
            out->reason = TRR_REGISTER;
            out->detail = "push/pop: register outside the mapped set";
            return TR_UNSUPPORTED;
        }
        p->op = is_push ? P_PUSH_REG : P_POP_REG;
        p->words = 1u;
        return TR_OK;
    }

    /* push imm32 / push imm8, sign-extended to 64 bits. The immediate is
     * materialised in X16 and stored with the same pre-indexed writeback, so the
     * stack pointer still advances by exactly 8. */
    if (in.op[0] == 0x68 || in.op[0] == 0x6A) {
        p->const_val = (in.op[0] == 0x6A)
                     ? (uint64_t)(int64_t)(int8_t)in.imm
                     : (uint64_t)(int64_t)(int32_t)in.imm;
        p->op = P_PUSH_IMM;
        p->words = const_words(p->const_val) + 1u;
        return TR_OK;
    }

    /* leave == mov rsp,rbp ; pop rbp */
    if (in.op[0] == 0xC9 && in.rex == 0) {
        p->op = P_LEAVE; p->words = 2u; return TR_OK;
    }

    /* mov with a memory operand: the local-variable accesses of a real frame, and
     * the RIP-relative accesses to the module's own globals.
     *
     * Both widths are accepted. `mov eax,[rbp-8]` is as much a local as
     * `mov rax,[rbp-8]` is, and refusing the 32-bit one would leave a hole in
     * exactly the code the 32-bit operand forms were added to reach. */
    /* mov r/m, imm32 with a MEMORY destination - C7 /0, the store half of the
     * immediate mov. This is how a real compiler puts a stack argument or a spill in
     * place: the first real PE this pipeline was pointed at, built by mingw-w64,
     * opened its entry point with `sub $0x38,%rsp` and then emitted
     * `movq $0x0,0x20(%rsp)` to pass WriteFile's fifth argument on the stack. It was
     * the instruction standing between that PE and translating past its first call.
     *
     * Only a guest-stack base is accepted. An image or register-base destination
     * needs the bounds-checked path the register-source store uses, and adding it
     * here as well would be a second copy of that logic for no immediate gain.
     *
     * AArch64 has no store-immediate, so the constant is materialised in the scratch
     * register first and the STUR follows: this costs the constant plus one word
     * where a register-source store costs one.
     *
     * The same two refusals as the register-source store apply, for the same reasons:
     * [rbp + non-negative] reaches into the caller's frame, which this model does not
     * lay out, and [rsp - n] is unmapped below the guest stack arena. */
    if (in.op[0] == 0xC7 && in.has_modrm && in.mod != 3 && in.reg == 0) {
        unsigned      gbase = 0;
        int64_t       d = in.disp;
        mem_base_kind k = classify_mem_base(&in, &gbase);

        /* A RIP-relative global. This is how a compiler initialises a file-scope
         * variable, and refusing it left 181 functions stopping here. */
        if (k == MB_RIP_REL) {
            uint64_t tgt = in.rip_rel_target;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand is translatable, but the "
                              "module's image base was not supplied";
                return TR_UNSUPPORTED;
            }
            if (tgt < image_base_va || tgt - image_base_va >= image_size) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand points outside the module "
                              "image, so it is not a global this module owns";
                return TR_UNSUPPORTED;
            }
            p->op = P_ST_IMG_IMM;
            p->const_val = tgt - image_base_va;      /* the RVA */
            p->imm2 = in.rex_w ? (int64_t)(int32_t)in.imm
                               : (int64_t)(uint32_t)in.imm;
            p->w32 = !in.rex_w;
            p->words = const_words_w(p->const_val, 0)
                     + const_words_w((uint64_t)p->imm2, p->w32) + 1u;
            return TR_OK;
        }

        if (k == MB_ABS) {
            out->reason = TRR_ABS_ADDR;
            out->detail = "mov imm to an absolute disp32 destination: the target is a "
                          "guest virtual address in the encoding, so it needs a "
                          "relocation rather than a base register";
            return TR_UNSUPPORTED;
        }
        if (k == MB_INDEX) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "mov imm through a scaled index: needs a shift and a second "
                          "guest register live across the store";
            return TR_UNSUPPORTED;
        }
        if (k == MB_OTHER) {
            unsigned bhost;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a register-base operand is translatable, but the "
                              "module's image base and size were not supplied";
                return TR_UNSUPPORTED;
            }
            if (!map_guest_base(gbase, &bhost)) {
                out->reason = TRR_REGISTER;
                out->detail = "mov imm: base register outside the mapped set";
                return TR_UNSUPPORTED;
            }
            p->op        = P_ST_GUEST_IMM;
            p->rn        = bhost;
            p->delta     = d;
            p->acc_bytes = in.rex_w ? 8u : 4u;
            /* const_val is the image base for every guest-pointer access, so the value
             * to store goes in the second-number field. */
            p->imm2      = in.rex_w ? (int64_t)(int32_t)in.imm
                                    : (int64_t)(uint32_t)in.imm;
            p->const_val = image_base_va;
            p->img_size  = image_size;
            p->w32       = !in.rex_w;
            p->words     = guest_mem_words(d, image_base_va, image_size,
                                           const_words_w((uint64_t)p->imm2, p->w32) + 1u);
            return TR_OK;
        }
        if (k != MB_STACK) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "mov imm to a memory destination this translator does not "
                          "model";
            return TR_UNSUPPORTED;
        }
        if (gbase == 5u && d >= 0) {
            out->reason = TRR_STACK;
            out->detail = "a non-negative RBP displacement reaches into the caller's "
                          "frame, which this model does not lay out";
            return TR_UNSUPPORTED;
        }
        if (gbase == 4u && d < 0) {
            out->reason = TRR_STACK;
            out->detail = "a negative RSP displacement is the red zone, which is "
                          "unmapped below the guest stack arena";
            return TR_UNSUPPORTED;
        }
        if (!a64_imm9_range_ok((int)d)) {
            out->reason = TRR_IMM_RANGE;
            out->detail = "stack displacement does not fit a signed 9-bit offset";
            return TR_UNSUPPORTED;
        }
        p->op = P_ST_LOCAL_IMM;
        p->rn = (gbase == 4u) ? HOST_RSP : HOST_RBP;
        p->delta = d;
        /* REX.W sign-extends the 32-bit immediate to 64 bits; without it the store is
         * 32-bit and writes only the low half, leaving the upper half of the
         * destination untouched - which a 64-bit read of the same slot then sees. */
        p->w32 = !in.rex_w;
        p->const_val = in.rex_w ? (uint64_t)(int64_t)(int32_t)in.imm
                                : (uint64_t)(uint32_t)in.imm;
        p->words = const_words_w(p->const_val, p->w32) + 1u;
        return TR_OK;
    }
    if ((in.op[0] == 0x89 || in.op[0] == 0x8B) && in.has_modrm && in.mod != 3) {
        unsigned       gbase = 0, vreg;
        int64_t        d = in.disp;
        mem_base_kind  k = classify_mem_base(&in, &gbase);
        int            w32 = !in.rex_w;
        int            load = (in.op[0] == 0x8B);

        if (!map_guest_reg(in.reg, in.rex_r, &vreg)) {
            out->reason = TRR_REGISTER;
            out->detail = "memory operand: register outside the mapped set";
            return TR_UNSUPPORTED;
        }

        /* RIP-relative: the one form of "not on the guest stack" that is
         * translatable. The displacement is relative to the instruction after
         * this one, so the decoder has already computed the target guest VA, and
         * subtracting the image base turns it into an RVA.
         *
         * The RVA is materialised into X16 at run time and added by the load
         * itself - `LDR Xt, [X19, X16]` - rather than being resolved to an
         * absolute host address during translation. That distinction is the whole
         * point: an absolute address in the code would tie the translation to one
         * process's layout and break the persistent cache, and it would also need
         * a relocation. An RVA plus a base register needs neither. */
        if (k == MB_RIP_REL) {
            uint64_t tgt = in.rip_rel_target;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand is translatable, but the "
                              "module's image base was not supplied";
                return TR_UNSUPPORTED;
            }
            /* Bound it at translation time. A RIP-relative displacement can point
             * anywhere in the address space, and one landing outside the image
             * would read whatever the host has past the mapping - a plausible
             * looking value that is not the guest's. Nothing at run time would
             * notice, which is what makes this worth refusing. */
            if (tgt < image_base_va || tgt - image_base_va >= image_size) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a RIP-relative operand points outside the module "
                              "image, so it is not a global this module owns";
                return TR_UNSUPPORTED;
            }
            p->op = load ? P_LD_IMG : P_ST_IMG;
            p->rd = vreg;
            p->const_val = tgt - image_base_va;   /* the RVA */
            p->w32 = w32;
            /* MOVZ/MOVK of the RVA into X16, then the register-offset access.
             * The RVA always goes into a 64-bit register because X16 supplies a
             * byte offset, and truncating it would silently reach a different
             * global once an image exceeds 4 GiB. */
            p->words = const_words_w(p->const_val, 0) + 1u;
            return TR_OK;
        }

        if (k == MB_ABS) {
            out->reason = TRR_ABS_ADDR;
            out->detail = "absolute disp32 addressing: the target is a guest "
                          "virtual address in the encoding, so it needs a "
                          "relocation rather than a base register";
            return TR_UNSUPPORTED;
        }
        /* A scaled index is refused on its own reason, and the wording matters: it
         * is not "a guest pointer with nowhere to point", which the base-register
         * case below now solves. It needs a shift and a second guest register held
         * live across the access, which is a different increment. Labelling the two
         * alike puts the wrong item on the work queue. */
        if (k == MB_INDEX) {
            out->reason = TRR_GUEST_MEM;
            out->detail = "a scaled index register: needs a shift and a second "
                          "guest register live across the access";
            return TR_UNSUPPORTED;
        }

        /* A guest pointer in a general register. Unlike the RIP-relative case above,
         * the address is not knowable during translation, so the bound cannot be
         * settled here - it has to be checked in the emitted code on every access.
         *
         * The check is against the one region this model actually maps: the module's
         * own image. A pointer into a heap, another module, or the guest stack fails
         * it and takes the trap, which is the honest outcome - there is no general
         * guest address space yet, and inventing a plausible value for one would be
         * worse than stopping. What this buys today is that an in-image pointer (a
         * global reached indirectly, a jump-table entry, a string constant passed in
         * a register) is translated exactly instead of refused. */
        if (k == MB_OTHER) {
            unsigned bhost;
            if (image_base_va == 0 || image_size == 0) {
                out->reason = TRR_IMG_BASE;
                out->detail = "a register-base operand is translatable, but the "
                              "module's image base and size were not supplied";
                return TR_UNSUPPORTED;
            }
            /* gbase already has REX.B folded in by classify_mem_base, and
             * map_guest_base is what undoes that folding. */
            if (!map_guest_base(gbase, &bhost)) {
                out->reason = TRR_REGISTER;
                out->detail = "memory operand: base register outside the mapped set";
                return TR_UNSUPPORTED;
            }
            p->op        = load ? P_LD_GUEST : P_ST_GUEST;
            p->rd        = vreg;
            p->rn        = bhost;
            p->delta     = d;
            p->const_val = image_base_va;
            p->img_size  = image_size;
            p->acc_bytes = w32 ? 4u : 8u;
            p->w32       = w32;
            p->words     = guest_mem_words(d, image_base_va, image_size, 1u);
            return TR_OK;
        }

        /* Which displacements are legitimate depends on the base, and getting
         * this wrong is silent:
         *   - [rbp + non-negative] addresses the CALLER's frame: the saved frame
         *     pointer above it, the return address, and any incoming stack
         *     arguments. This model does not lay any of that out - the return
         *     address lives in X30 and arguments arrive in registers - so
         *     reading it would return arena garbage that looks like a value.
         *   - [rsp - n] is the SysV red zone. Windows x64 has no red zone and
         *     the arena has a PROT_NONE guard page below it, so this faults
         *     rather than corrupting, but refusing says why. */
        if (gbase == 5u && d >= 0) {
            out->reason = TRR_STACK;
            out->detail = "a non-negative RBP displacement reaches into the "
                          "caller's frame, which this model does not lay out";
            return TR_UNSUPPORTED;
        }
        if (gbase == 4u && d < 0) {
            out->reason = TRR_STACK;
            out->detail = "a negative RSP displacement is the red zone, which is "
                          "unmapped below the guest stack arena";
            return TR_UNSUPPORTED;
        }
        /* LDUR/STUR carry a signed 9-bit byte offset. Outside that a scratch
         * register and a register-offset form would be needed. */
        if (!a64_imm9_range_ok((int)d)) {
            out->reason = TRR_IMM_RANGE;
            out->detail = "stack displacement does not fit a signed 9-bit offset";
            return TR_UNSUPPORTED;
        }
        p->rd = vreg;
        p->rn = (gbase == 4u) ? HOST_RSP : HOST_RBP;
        p->delta = d;
        p->w32 = w32;
        /* 0x89 is `mov r/m, r`, a store; 0x8B is `mov r, r/m`, a load. */
        p->op = load ? P_LD_LOCAL : P_ST_LOCAL;
        p->words = 1u;
        return TR_OK;
    }

    out->reason = TRR_UNSUPPORTED_OP; out->detail = "instruction is outside the translated subset";
    return TR_UNSUPPORTED;
}

tr_status tr_translate_function(const uint8_t *code, size_t code_len,
                                uint64_t guest_va, tr_resolve_fn resolve,
                                void *user, tr_func *out)
{
    return tr_translate_function_at(code, code_len, guest_va, 0u, resolve, user,
                                    out);
}

tr_status tr_translate_function_at(const uint8_t *code, size_t code_len,
                                   uint64_t base_va, size_t start_off,
                                   tr_resolve_fn resolve, void *user,
                                   tr_func *out)
{
    /* No image base, so RIP-relative data access is refused with TRR_IMG_BASE
     * rather than guessed at. Callers that have loaded a module should use
     * tr_translate_function_img and get it. */
    return tr_translate_function_img(code, code_len, base_va, start_off, 0, 0,
                                     resolve, user, out);
}

tr_status tr_translate_function_img(const uint8_t *code, size_t code_len,
                                    uint64_t base_va, size_t start_off,
                                    uint64_t image_base_va, uint64_t image_size,
                                    tr_resolve_fn resolve, void *user,
                                    tr_func *out)
{
    uint64_t guest_va = base_va;   /* address of code[0]; entry is start_off in */
    plan     plans[TRF_MAX_INSN];
    uint8_t *seen = NULL;
    uint32_t stack[TRF_MAX_INSN];
    size_t   sp = 0, nplans = 0, i, j;
    uint32_t cursor;
    uint32_t entry_words;      /* frame record words at entry and before each RET */
    int      order_changed = 1;

    if (!out) return TR_INVALID;
    memset(out, 0, sizeof(*out));
    out->reason = TRR_UNSUPPORTED_OP; out->detail = "ok";
    if (!code || code_len == 0 || code_len > TRF_MAX_CODE_BYTES) {
        /* This used to report TRR_UNSUPPORTED_OP, the value the record is
         * initialised to before pass 1, which made it indistinguishable in a
         * histogram from a function whose first instruction really was outside
         * the subset. Measured on a shipped bundle that mislabelling was the
         * second largest refusal bucket: 62 code entry points, every one reported
         * as an unsupported opcode with no opcode attributable, all of them in
         * fact rejected here because the module's code section was larger than
         * the old 1 MiB cap and was never examined at all. A function this
         * translator never looked at is not a function it found unsupported. */
        out->reason = TRR_BUFFER;
        out->detail = !code ? "no guest code supplied"
                    : code_len == 0 ? "guest buffer is empty"
                    : "guest buffer is larger than TRF_MAX_CODE_BYTES";
        return TR_INVALID;
    }
    seen = calloc((code_len + 7u) / 8u, 1u);
    if (!seen) { out->reason = TRR_BUFFER; out->detail = "out of memory for the discovery marks";
                 return TR_INVALID; }

    /* ---- pass 1: discover and plan, following direct branches ---- */
    if (start_off >= code_len) {
        out->reason = TRR_BUFFER;   /* likewise: nothing was examined */
        out->detail = "start offset is past the end of the buffer";
        free(seen);
        return TR_INVALID;
    }
    stack[sp++] = (uint32_t)start_off;
    seen_set(seen, (uint32_t)start_off);
    while (sp) {
        uint32_t off = stack[--sp];
        plan p;
        tr_status st = plan_one(code, code_len, off, guest_va, image_base_va,
                                image_size, resolve, user, &p, out);
        if (st != TR_OK) {
            /* nplans is how many instructions made it through, so it is exactly the
             * depth at which this one failed. Zero means the entry point's first
             * instruction is not in the subset; larger means the function translated
             * for a while and then met something, which is a different problem. */
            out->fail_insns = (uint32_t)nplans;
            free(seen);
            return st;
        }
        if (nplans >= TRF_MAX_INSN) {
            out->reason = TRR_OVERFLOW; out->detail = "more instructions than TRF_MAX_INSN";
            free(seen);
            return TR_OVERFLOW;
        }
        plans[nplans++] = p;

        /* Successors. This is the part that decides whether a whole function is
         * discovered or only its first instruction: every instruction that is not
         * an unconditional terminator also falls through, and a conditional branch
         * falls through AND branches. Getting this wrong does not fail loudly - it
         * produces a translation of a prefix that looks complete. */
        if (p.op == P_RET) {
            /* ends this path */
        } else if (p.op == P_JMP) {
            uint64_t t = p.target_va;
            if (t < guest_va || t - guest_va >= code_len) {
                out->reason = TRR_LEAVES_FUNC; out->detail = "unconditional branch leaves the function";
                blame(out, &p, (uint32_t)nplans);
                free(seen); return TR_UNSUPPORTED;
            }
            if (!seen_get(seen, (uint32_t)(t - guest_va))) {
                if (sp >= TRF_MAX_INSN) {
                    out->reason = TRR_OVERFLOW; out->detail = "worklist overflow"; free(seen); return TR_OVERFLOW;
                }
                seen_set(seen, (uint32_t)(t - guest_va));
                stack[sp++] = (uint32_t)(t - guest_va);
            }
        } else {
            uint32_t next = off + p.guest_len;
            if (p.op == P_JCC) {
                uint64_t t = p.target_va;
                if (t < guest_va || t - guest_va >= code_len) {
                    out->reason = TRR_LEAVES_FUNC; out->detail = "conditional branch leaves the function";
                blame(out, &p, (uint32_t)nplans);
                    free(seen); return TR_UNSUPPORTED;
                }
                if (!seen_get(seen, (uint32_t)(t - guest_va))) {
                    if (sp >= TRF_MAX_INSN) {
                        out->reason = TRR_OVERFLOW; out->detail = "worklist overflow"; free(seen); return TR_OVERFLOW;
                    }
                    seen_set(seen, (uint32_t)(t - guest_va));
                    stack[sp++] = (uint32_t)(t - guest_va);
                }
            }
            if (next >= code_len) {
                /* A function whose last instruction is not a RET has no return, so
                 * translating it would emit code that runs off the end. */
                out->reason = TRR_NO_RET; out->detail = "function ends without a RET";
                blame(out, &p, (uint32_t)nplans);
                free(seen);
                return TR_UNSUPPORTED;
            }
            if (!seen_get(seen, next)) {
                if (sp >= TRF_MAX_INSN) {
                    out->reason = TRR_OVERFLOW; out->detail = "worklist overflow"; free(seen); return TR_OVERFLOW;
                }
                seen_set(seen, next);
                stack[sp++] = next;
            }
        }
    }
    free(seen);

    /* ---- sort by guest address so layout and adjacency are both in order ---- */
    while (order_changed) {
        order_changed = 0;
        for (i = 1; i < nplans; i++) {
            if (plans[i - 1].off > plans[i].off) {
                plan t = plans[i - 1];
                plans[i - 1] = plans[i];
                plans[i] = t;
                order_changed = 1;
            }
        }
    }

    /* ---- flag liveness: a conditional branch may only read flags that this
     * translator actually produced, immediately before it ---- */
    for (i = 0; i < nplans; i++) {
        if (plans[i].op != P_JCC) continue;
        if (i == 0 || !plans[i - 1].sets_flags ||
            plans[i - 1].off + plans[i - 1].guest_len != plans[i].off) {
            out->reason = TRR_FLAGS;
            out->detail = "a conditional branch would read flags this translator "
                          "did not produce: it must be preceded immediately by a "
                          "modelled CMP or TEST";
            blame(out, &plans[i], (uint32_t)i);
            return TR_UNSUPPORTED;
        }
        for (j = 0; j < nplans; j++) {
            if ((plans[j].op == P_JCC || plans[j].op == P_JMP) &&
                plans[j].target_va == plans[i].guest_va) {
                out->reason = TRR_FLAGS;
                out->detail = "a branch targets a conditional branch, so the flags "
                              "it reads would come from elsewhere";
                blame(out, &plans[j], (uint32_t)i);
                return TR_UNSUPPORTED;
            }
        }
    }

    out->lo_off = plans[0].off;
    out->hi_off = plans[0].off + plans[0].guest_len;
    for (i = 0; i < nplans; i++) {
        uint32_t end = plans[i].off + plans[i].guest_len;
        if (plans[i].op == P_CALL_IAT || plans[i].op == P_CALL_TABLE)
            out->needs_frame = 1;
        if (plan_uses_gstack(&plans[i]))  out->needs_gstack = 1;
        if (plan_uses_imgbase(&plans[i])) out->needs_imgbase = 1;
        if (end > out->extent) out->extent = end;
        if (plans[i].off < out->lo_off) out->lo_off = plans[i].off;
        if (end > out->hi_off) out->hi_off = end;
    }

    /* ---- pass 2: layout. Sizes are already fixed, so one pass is enough. ---- */
    /* Two independent frame records may be needed, and both are one word: the
     * X29/X30 pair for a translation that calls something, and the X14/X15 pair
     * for one that uses the guest stack. Each RET has to undo both. */
    /* Push order is frame, guest stack, image base; each RET pops them in the
     * reverse. The order has to match at both ends or a return restores a
     * register from the wrong slot, which is not caught by anything except the
     * value it produces. */
    entry_words = (out->needs_frame ? 1u : 0u) + (out->needs_gstack ? 1u : 0u) +
                  (out->needs_imgbase ? 1u : 0u);
    cursor = entry_words;
    for (i = 0; i < nplans; i++) {
        plans[i].word_at = cursor;
        cursor += plans[i].words;
        if (plans[i].op == P_RET) cursor += entry_words;
    }
    if (cursor + entry_words > TRF_MAX_WORDS) {
        out->reason = TRR_OVERFLOW; out->detail = "translation exceeds TRF_MAX_WORDS";
        return TR_OVERFLOW;
    }

    /* ---- pass 3: emit ---- */
    /* Push order is X29/X30 first, then X14/X15, so the guest stack record ends
     * up at [SP] and is popped first at every RET. Reversing that order here
     * without reversing it below would restore the caller's link register with
     * the guest stack pointer, and the code would return to an address that came
     * off the guest stack - a jump somewhere plausible and wrong. */
    if (out->needs_frame && !pushf(out, a64_stp_frame_push())) return TR_OVERFLOW;
    if (out->needs_gstack && !pushf(out, a64_stp_gstack_push())) return TR_OVERFLOW;
    if (out->needs_imgbase && !pushf(out, a64_stp_imgbase_push())) return TR_OVERFLOW;

    for (i = 0; i < nplans; i++) {
        const plan *p = &plans[i];
        out->insns++;
        out->guest_bytes += p->guest_len;

        switch (p->op) {
        case P_MOV_IMM:
            if (!emit_const_f_w(out, p->rd, p->const_val, p->w32)) return TR_OVERFLOW;
            break;
        case P_MOV_REG:
            if (!pushf(out, p->w32 ? a64_mov_reg_w(p->rd, p->rn)
                                   : a64_mov_reg(p->rd, p->rn))) return TR_OVERFLOW;
            break;
        case P_ZERO:
            if (!pushf(out, p->w32 ? a64_movz_w(p->rd, 0)
                                   : a64_movz_x(p->rd, 0))) return TR_OVERFLOW;
            break;
        case P_ADD_REG:
            if (!pushf(out, p->w32 ? a64_add_reg_w(p->rd, p->rd, p->rn)
                                   : a64_add_reg(p->rd, p->rd, p->rn))) return TR_OVERFLOW;
            break;
        case P_SUB_REG:
            if (!pushf(out, p->w32 ? a64_sub_reg_w(p->rd, p->rd, p->rn)
                                   : a64_sub_reg(p->rd, p->rd, p->rn))) return TR_OVERFLOW;
            break;
        case P_ADD_IMM:
        case P_SUB_IMM:
            /* ADDS and SUBS, not ADD and SUB: x86's GRP1 writes flags, and a
             * conditional branch immediately after is refused unless this plan says it
             * produced them. The operands are unchanged, so the arithmetic result is
             * identical and only NZCV is added. */
            if (p->delta >= 0) {
                if (!pushf(out, p->w32 ? a64_adds_w_imm(p->rd, p->rd, (uint16_t)p->delta)
                                       : a64_adds_imm(p->rd, p->rd, (uint16_t)p->delta)))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, p->w32 ? a64_subs_w_imm(p->rd, p->rd, (uint16_t)(-p->delta))
                                       : a64_subs_imm(p->rd, p->rd, (uint16_t)(-p->delta))))
                    return TR_OVERFLOW;
            }
            break;
        case P_CMP_REG:
            if (!pushf(out, p->w32 ? a64_subs_reg_w(A64_XZR, p->rn, p->rm)
                                   : a64_subs_reg(A64_XZR, p->rn, p->rm))) return TR_OVERFLOW;
            break;
        case P_CMP_IMM:
            /* cmp r, k is SUBS XZR, r, k. A negative k has no subtract-immediate
             * encoding, so it becomes CMN, which is ADDS XZR, r, -k: the same
             * comparison, and the flags come out identical. */
            if (p->delta >= 0) {
                if (!pushf(out, p->w32 ? a64_subs_w_imm(A64_XZR, p->rd, (uint16_t)p->delta)
                                       : a64_subs_imm(A64_XZR, p->rd, (uint16_t)p->delta)))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, p->w32 ? a64_adds_w_imm(A64_XZR, p->rd, (uint16_t)(-p->delta))
                                       : a64_adds_imm(A64_XZR, p->rd, (uint16_t)(-p->delta))))
                    return TR_OVERFLOW;
            }
            break;
        case P_TEST_REG:
            if (!pushf(out, p->w32 ? a64_ands_reg_w(A64_XZR, p->rn, p->rm)
                                   : a64_ands_reg(A64_XZR, p->rn, p->rm))) return TR_OVERFLOW;
            break;
        case P_JCC:
        case P_JMP: {
            uint32_t tgt_word = 0;
            int found = 0;
            for (j = 0; j < nplans; j++) {
                if (plans[j].guest_va == p->target_va) { tgt_word = plans[j].word_at; found = 1; break; }
            }
            if (!found) { out->reason = TRR_INTERNAL; out->detail = "branch target was not planned"; return TR_INVALID; }
            {
                int32_t delta = (int32_t)tgt_word - (int32_t)p->word_at;
                if (p->op == P_JCC) {
                    out->branches++;
                    if (delta < 0) out->backwards++;
                    if (!a64_cond_range_ok(delta)) {
                        out->reason = TRR_OVERFLOW; out->detail = "conditional branch displacement exceeds 19 bits";
                        return TR_OVERFLOW;
                    }
                    if (!pushf(out, a64_b_cond(p->cond, delta))) return TR_OVERFLOW;
                } else {
                    out->branches++;
                    if (delta < 0) out->backwards++;
                    if (!a64_b_range_ok(delta)) {
                        out->reason = TRR_OVERFLOW; out->detail = "branch displacement exceeds 26 bits";
                        return TR_OVERFLOW;
                    }
                    if (!pushf(out, a64_b(delta))) return TR_OVERFLOW;
                }
            }
            break;
        }
        case P_PUSH_REG:
            /* STR with pre-indexed writeback: the store and the 8-byte advance of
             * the guest stack pointer are one instruction, so they cannot drift
             * apart the way a separate SUB followed by a scaled store could. */
            if (!a64_imm9_range_ok(-8)) return TR_OVERFLOW;
            if (!pushf(out, a64_str_pre(p->rd, HOST_RSP, -8))) return TR_OVERFLOW;
            break;
        case P_POP_REG:
            if (!pushf(out, a64_ldr_post(p->rd, HOST_RSP, 8))) return TR_OVERFLOW;
            break;
        case P_PUSH_IMM:
            /* The immediate has to be materialised somewhere before it can be
             * stored. X16 is used and is safe: it is only ever live between being
             * written and being consumed by the instruction immediately after,
             * both here and at a resolved call. */
            if (!emit_const_f(out, HOST_SCRATCH, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, a64_str_pre(HOST_SCRATCH, HOST_RSP, -8))) return TR_OVERFLOW;
            break;
        case P_LEAVE:
            /* mov rsp,rbp then pop rbp. The second instruction reads the memory
             * the first just pointed at, which is exactly the x86 semantics. */
            if (!pushf(out, a64_mov_reg(HOST_RSP, HOST_RBP))) return TR_OVERFLOW;
            if (!pushf(out, a64_ldr_post(HOST_RBP, HOST_RSP, 8))) return TR_OVERFLOW;
            break;
        case P_LEA_IMM: {
            int64_t d = p->delta;
            int neg = d < 0;
            uint64_t mag = (uint64_t)(neg ? -d : d);
            if (mag <= 0xFFFu) {
                uint32_t w;
                if (neg) w = p->w32 ? a64_sub_w_imm(p->rd, p->rn, (uint16_t)mag)
                                    : a64_sub_x_imm(p->rd, p->rn, (uint16_t)mag);
                else     w = p->w32 ? a64_add_w_imm(p->rd, p->rn, (uint16_t)mag)
                                    : a64_add_x_imm(p->rd, p->rn, (uint16_t)mag);
                if (!pushf(out, w)) return TR_OVERFLOW;
                break;
            }
            /* Too large for the immediate field: put the magnitude in X16 and use
             * the register form. X16 is safe here for the same reason it is safe at
             * a push of an immediate - it is live only between being written and
             * being consumed by the instruction right after it. */
            if (!emit_const_f(out, HOST_SCRATCH, mag)) return TR_OVERFLOW;
            if (!pushf(out, neg
                    ? (p->w32 ? a64_sub_reg_w(p->rd, p->rn, HOST_SCRATCH)
                              : a64_sub_reg(p->rd, p->rn, HOST_SCRATCH))
                    : (p->w32 ? a64_add_reg_w(p->rd, p->rn, HOST_SCRATCH)
                              : a64_add_reg(p->rd, p->rn, HOST_SCRATCH))))
                return TR_OVERFLOW;
            break;
        }

        case P_LD_IMG:
        case P_ST_IMG: {
            /* X16 = the RVA, then X19 + X16 does the addressing. No absolute
             * address is written into the code, so this translation is valid in
             * any process that maps the same image, wherever it maps it - which
             * is what keeps it in the persistent cache. */
            uint32_t acc = (p->op == P_LD_IMG)
                ? (p->w32 ? a64_ldr_reg_w(p->rd, HOST_IMGBASE, HOST_SCRATCH)
                          : a64_ldr_reg(p->rd, HOST_IMGBASE, HOST_SCRATCH))
                : (p->w32 ? a64_str_reg_w(p->rd, HOST_IMGBASE, HOST_SCRATCH)
                          : a64_str_reg(p->rd, HOST_IMGBASE, HOST_SCRATCH));
            if (!emit_const_f(out, HOST_SCRATCH, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, acc)) return TR_OVERFLOW;
            break;
        }
        case P_ADD_IMG_IMM:
        case P_SUB_IMG_IMM:
        case P_CMP_IMG_IMM:
            /* Read-modify-write against a global, and it needs TWO scratch registers
             * where the stack form needed one: the RVA has to stay live across the
             * arithmetic because the store addresses through it again. X17 holds the
             * RVA and X16 the value, which is why the image load/store above puts its
             * RVA in X16 and this cannot reuse that arrangement.
             *
             * No absolute address is written into the code, for the reason the image
             * accesses record: the translation stays valid in any process that maps the
             * same image, which is what keeps it in the persistent cache. */
            if (!emit_const_f(out, HOST_TMP2, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, p->w32
                    ? a64_ldr_reg_w(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)
                    : a64_ldr_reg(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)))
                return TR_OVERFLOW;
            if (p->op == P_CMP_IMG_IMM) {
                if (p->imm2 >= 0) {
                    if (!pushf(out, p->w32
                        ? a64_subs_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2)
                        : a64_subs_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2)))
                        return TR_OVERFLOW;
                } else {
                    if (!pushf(out, p->w32
                        ? a64_adds_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2))
                        : a64_adds_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2))))
                        return TR_OVERFLOW;
                }
                break;                          /* a compare stores nothing */
            }
            /* Flag-setting, for the reason the register form records. */
            if (p->imm2 >= 0) {
                if (!pushf(out, p->w32
                    ? a64_adds_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2)
                    : a64_adds_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2)))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, p->w32
                    ? a64_subs_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2))
                    : a64_subs_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2))))
                    return TR_OVERFLOW;
            }
            if (!pushf(out, p->w32
                    ? a64_str_reg_w(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)
                    : a64_str_reg(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)))
                return TR_OVERFLOW;
            break;
        case P_ST_IMG_IMM:
            /* The RVA and the value are both constants, so both need materialising and
             * the store is the third word. Two scratch registers again, for the same
             * reason: the RVA is addressed through after the value is built. */
            if (!emit_const_f(out, HOST_TMP2, p->const_val)) return TR_OVERFLOW;
            if (!emit_const_f_w(out, HOST_SCRATCH, (uint64_t)p->imm2, p->w32))
                return TR_OVERFLOW;
            if (!pushf(out, p->w32
                    ? a64_str_reg_w(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)
                    : a64_str_reg(HOST_SCRATCH, HOST_IMGBASE, HOST_TMP2)))
                return TR_OVERFLOW;
            break;

        case P_LD_GUEST:
        case P_ST_GUEST: {
            /* A guest pointer in a general register, dereferenced against the one
             * region this model maps. No absolute host address appears anywhere in it:
             * the image base and size are *guest* constants and the host base arrives
             * in X19 at run time, so the emitted words stay valid in any process that
             * maps the image anywhere. That is what keeps this in the persistent cache. */
            uint32_t access;
            if (!emit_guest_addr(out, p, 1u)) return TR_OVERFLOW;
            access = (p->op == P_LD_GUEST)
                ? (p->w32 ? a64_ldur_w(p->rd, HOST_TMP2, 0)
                          : a64_ldur  (p->rd, HOST_TMP2, 0))
                : (p->w32 ? a64_stur_w(p->rd, HOST_TMP2, 0)
                          : a64_stur  (p->rd, HOST_TMP2, 0));
            if (!pushf(out, access)) return TR_OVERFLOW;
            if (!emit_guest_trap_tail(out)) return TR_OVERFLOW;
            break;
        }
        case P_CONVERT_REG:
            /* movzx/movsx with a register source: one bit-field operation. UBFM zeroes
             * the bits outside the field, SBFM sign-extends from the top of it, and the
             * W form additionally zeroes the upper half of the destination - which is
             * what a 32-bit x86 write does. The field is imms = srcw-1 and immr = 0. */
            if (!pushf(out, (p->sgn
                    ? (p->srcw == 32 ? a64_sbfm_x(p->rd, p->rn, 32u, 63u)
                                     : (p->w32 ? a64_sbfm_w(p->rd, p->rn, 0u,
                                                            (unsigned)(p->srcw - 1))
                                               : a64_sbfm_x(p->rd, p->rn, 0u,
                                                            (unsigned)(p->srcw - 1))))
                    : (p->w32 ? a64_ubfm_w(p->rd, p->rn, 0u, (unsigned)(p->srcw - 1))
                              : a64_ubfm_x(p->rd, p->rn, 0u, (unsigned)(p->srcw - 1))))))
                return TR_OVERFLOW;
            break;
        case P_CONVERT_LOCAL:
            /* A narrow load already zero- or sign-extends into the register it lands in,
             * so the load IS the conversion. The W form of the load additionally zeroes
             * the upper half of the destination, matching a 32-bit x86 write. */
            if (!pushf(out, convert_load(p, p->rn, (int)p->delta))) return TR_OVERFLOW;
            break;
        case P_CONVERT_IMG:
            /* RVA into X16, then the narrow load through X19 + X16. The RVA needs no
             * second register here because nothing else is live across the load. */
            if (!emit_const_f(out, HOST_SCRATCH, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, convert_load_reg(p, HOST_IMGBASE, HOST_SCRATCH)))
                return TR_OVERFLOW;
            break;
        case P_CONVERT_GUEST:
            if (!emit_guest_addr(out, p, 1u)) return TR_OVERFLOW;
            if (!pushf(out, convert_load(p, HOST_TMP2, 0))) return TR_OVERFLOW;
            if (!emit_guest_trap_tail(out)) return TR_OVERFLOW;
            break;
        case P_ADD_GUEST_IMM:
        case P_SUB_GUEST_IMM:
        case P_CMP_GUEST_IMM:
            /* Read-modify-write through a bounded guest pointer: load into X16, apply
             * the immediate, store back - and for CMP only the first two, because a
             * compare writes nothing. X17 still holds the host address across all of
             * it, which is why the value goes in X16 and not the other way round. */
            if (!emit_guest_addr(out, p, (p->op == P_CMP_GUEST_IMM) ? 2u : 3u))
                return TR_OVERFLOW;
            if (!pushf(out, p->w32 ? a64_ldur_w(HOST_SCRATCH, HOST_TMP2, 0)
                                   : a64_ldur(HOST_SCRATCH, HOST_TMP2, 0)))
                return TR_OVERFLOW;
            if (p->imm2 >= 0) {
                if (!pushf(out, (p->op == P_CMP_GUEST_IMM)
                        ? (p->w32 ? a64_subs_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2)
                                  : a64_subs_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2))
                        : (p->w32 ? a64_adds_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2)
                                  : a64_adds_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2))))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, (p->op == P_CMP_GUEST_IMM)
                        ? (p->w32 ? a64_adds_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2))
                                  : a64_adds_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2)))
                        : (p->w32 ? a64_subs_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2))
                                  : a64_subs_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2)))))
                    return TR_OVERFLOW;
            }
            if (p->op != P_CMP_GUEST_IMM) {
                if (!pushf(out, p->w32 ? a64_stur_w(HOST_SCRATCH, HOST_TMP2, 0)
                                       : a64_stur(HOST_SCRATCH, HOST_TMP2, 0)))
                    return TR_OVERFLOW;
            }
            if (!emit_guest_trap_tail(out)) return TR_OVERFLOW;
            break;
        case P_ST_GUEST_IMM:
            /* An immediate stored through a bounded guest pointer. The value has to be
             * built after the bounds check, because building it uses X16 and the check
             * needs X16 for the address - and it counts towards the words the trap
             * branch skips, which is exactly what the parameter to emit_guest_addr is
             * for. */
            {
                uint32_t value_words = const_words_w((uint64_t)p->imm2, p->w32);
                if (!emit_guest_addr(out, p, value_words + 1u)) return TR_OVERFLOW;
                if (!emit_const_f_w(out, HOST_SCRATCH, (uint64_t)p->imm2, p->w32))
                    return TR_OVERFLOW;
                if (!pushf(out, p->w32 ? a64_stur_w(HOST_SCRATCH, HOST_TMP2, 0)
                                       : a64_stur(HOST_SCRATCH, HOST_TMP2, 0)))
                    return TR_OVERFLOW;
                if (!emit_guest_trap_tail(out)) return TR_OVERFLOW;
            }
            break;

        case P_ST_LOCAL:
            /* The W form writes 4 bytes and leaves the upper half of the register
             * alone, which is exactly what a 32-bit x86-64 store does. */
            if (!pushf(out, p->w32 ? a64_stur_w(p->rd, p->rn, (int)p->delta)
                                   : a64_stur(p->rd, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            break;
        case P_LD_LOCAL:
            if (!pushf(out, p->w32 ? a64_ldur_w(p->rd, p->rn, (int)p->delta)
                                   : a64_ldur(p->rd, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            break;
        case P_ADD_LOCAL_IMM:
        case P_SUB_LOCAL_IMM:
            /* Load, apply, store back. X16 is the scratch register and nothing else in
             * these three words holds it - the same reasoning the immediate store
             * records. p->delta is the slot's displacement and p->imm2 the signed
             * effect of the immediate; one ADD/SUB pair serves both ops because a SUB
             * arrives with imm2 already negated, which is exactly the convention
             * P_ADD_IMM and P_SUB_IMM share. */
            if (!pushf(out, p->w32 ? a64_ldur_w(HOST_SCRATCH, p->rn, (int)p->delta)
                                   : a64_ldur(HOST_SCRATCH, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            /* Flag-setting, for the reason the register form records. */
            if (p->imm2 >= 0) {
                if (!pushf(out, p->w32
                    ? a64_adds_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2)
                    : a64_adds_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)p->imm2)))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, p->w32
                    ? a64_subs_w_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2))
                    : a64_subs_imm(HOST_SCRATCH, HOST_SCRATCH, (uint16_t)(-p->imm2))))
                    return TR_OVERFLOW;
            }
            if (!pushf(out, p->w32 ? a64_stur_w(HOST_SCRATCH, p->rn, (int)p->delta)
                                   : a64_stur(HOST_SCRATCH, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            break;
        case P_CMP_LOCAL_IMM:
            /* Load and compare, and write nothing back. */
            if (!pushf(out, p->w32 ? a64_ldur_w(HOST_SCRATCH, p->rn, (int)p->delta)
                                   : a64_ldur(HOST_SCRATCH, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            if (p->imm2 >= 0) {
                if (!pushf(out, p->w32
                    ? a64_subs_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2)
                    : a64_subs_imm(A64_XZR, HOST_SCRATCH, (uint16_t)p->imm2)))
                    return TR_OVERFLOW;
            } else {
                if (!pushf(out, p->w32
                    ? a64_adds_w_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2))
                    : a64_adds_imm(A64_XZR, HOST_SCRATCH, (uint16_t)(-p->imm2))))
                    return TR_OVERFLOW;
            }
            break;
        case P_ST_LOCAL_IMM:
            /* The scratch register is X16, reserved as IP0 by the register mapping,
             * and no other plan in a stack-store holds it across these two words. */
            if (!emit_const_f_w(out, HOST_SCRATCH, p->const_val, p->w32))
                return TR_OVERFLOW;
            if (!pushf(out, p->w32 ? a64_stur_w(HOST_SCRATCH, p->rn, (int)p->delta)
                                   : a64_stur(HOST_SCRATCH, p->rn, (int)p->delta)))
                return TR_OVERFLOW;
            break;
        case P_CALL_TABLE:
            /* Guest to guest: the callee is translated code expecting the x86-64
             * register state in exactly the host registers this mapping already puts it
             * in, so there is no bridge and no save/restore - only the indirection that
             * keeps an absolute host address out of the emitted words. BLR sets X30, and
             * the callee's RET returns through it, which is why needs_frame counts this
             * op: the caller has to have saved its own X30 first. */
            if (!emit_const_f(out, HOST_TMP2, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, a64_add_reg(HOST_TMP2, HOST_CALLTAB, HOST_TMP2)))
                return TR_OVERFLOW;
            if (!pushf(out, a64_ldur(HOST_SCRATCH, HOST_TMP2, 0))) return TR_OVERFLOW;
            if (!pushf(out, a64_blr(HOST_SCRATCH))) return TR_OVERFLOW;
            break;
        case P_CALL_IAT:
            if (p->host_abi) {
                /* Nine registers a host callee destroys and x86-64 requires
                 * preserved: RBX=X3, RSI=X4, RDI=X5, R12=X10, R13=X11, R14=X12,
                 * R15=X13, RBP=X15 and RSP=X14. Four pairs plus one single, 80
                 * bytes total, which keeps the host SP 16-byte aligned at the call
                 * as AAPCS64 requires.
                 *
                 * X14 gets a single-register STR/LDR and NOT a pair with itself.
                 * STP with Rt == Rt2 is fine, but LDP with Rt == Rt2 is CONSTRAINED
                 * UNPREDICTABLE, and UNDEFINED is one of the permitted resolutions -
                 * so pairing X14 with X14 emitted an instruction that both real
                 * aarch64 hardware and QEMU took as illegal. It reached CI because
                 * the word-level test asserted exactly the sequence intended, and
                 * intended was wrong; only executing it showed that. */
                static const unsigned sv[4][2] = {
                    { 3u, 4u }, { 5u, 15u }, { 10u, 11u }, { 12u, 13u }
                };
                for (unsigned k = 0; k < 4u; k++)
                    if (!pushf(out, a64_stp_pre(sv[k][0], sv[k][1], 31u, -16)))
                        return TR_OVERFLOW;
                if (!pushf(out, a64_str_pre(14u, 31u, -16))) return TR_OVERFLOW;
                /* Guest RCX,RDX,R8,R9 are X1,X2,X6,X7; the AAPCS wants X0..X3. Two
                 * temporaries are needed because X1 and X2 are each both a source
                 * and a destination. Both are dead before the target is loaded. */
                if (!pushf(out, a64_mov_reg(HOST_SCRATCH, 1u))) return TR_OVERFLOW;
                if (!pushf(out, a64_mov_reg(HOST_TMP2, 2u)))    return TR_OVERFLOW;
                if (!pushf(out, a64_mov_reg(0u, HOST_SCRATCH))) return TR_OVERFLOW;
                if (!pushf(out, a64_mov_reg(1u, HOST_TMP2)))    return TR_OVERFLOW;
                if (!pushf(out, a64_mov_reg(2u, 6u)))           return TR_OVERFLOW;
                if (!pushf(out, a64_mov_reg(3u, 7u)))           return TR_OVERFLOW;
                if (p->indirect) {
                    /* RVA into X17, add the image base, load the 8 bytes the loader
                     * put there, branch to what came back. No absolute host address is
                     * in any of these words, so the same cached code is valid in any
                     * process that maps this image and fills the same slots. */
                    if (!emit_const_f(out, HOST_TMP2, p->const_val)) return TR_OVERFLOW;
                    if (!pushf(out, a64_add_reg(HOST_TMP2, HOST_IMGBASE, HOST_TMP2)))
                        return TR_OVERFLOW;
                    if (!pushf(out, a64_ldur(HOST_SCRATCH, HOST_TMP2, 0)))
                        return TR_OVERFLOW;
                } else if (!emit_const_f(out, HOST_SCRATCH, p->const_val)) {
                    return TR_OVERFLOW;
                }
                if (!pushf(out, a64_blr(HOST_SCRATCH))) return TR_OVERFLOW;
                /* The host returns in X0, which is guest RAX, so the result needs no
                 * shuffling back. Pop in reverse order of the pushes: the single X14
                 * first, then the four pairs. */
                if (!pushf(out, a64_ldr_post(14u, 31u, 16))) return TR_OVERFLOW;
                for (unsigned k = 4u; k-- > 0u;)
                    if (!pushf(out, a64_ldp_post(sv[k][0], sv[k][1], 31u, 16)))
                        return TR_OVERFLOW;
                break;
            }
            if (!emit_const_f(out, HOST_SCRATCH, p->const_val)) return TR_OVERFLOW;
            if (!pushf(out, a64_blr(HOST_SCRATCH))) return TR_OVERFLOW;
            break;
        case P_NOP:
            /* Emits nothing, and must not emit anything: the whole point is that the
             * guest instruction has no effect. word_at was still assigned by the layout
             * pass, so a branch targeting this instruction resolves correctly. */
            break;
        case P_RET:
            /* Reverse of the prologue: the X14/X15 record was pushed last, so it
             * is at [SP] and comes off first. Restoring X14 here is also what
             * makes the guest stack pointer balanced at return regardless of how
             * the guest code left it, so an early return cannot hand the caller a
             * skewed stack pointer. */
            if (out->needs_imgbase && !pushf(out, a64_ldp_imgbase_pop())) return TR_OVERFLOW;
            if (out->needs_gstack && !pushf(out, a64_ldp_gstack_pop())) return TR_OVERFLOW;
            if (out->needs_frame && !pushf(out, a64_ldp_frame_pop())) return TR_OVERFLOW;
            if (!pushf(out, a64_ret())) return TR_OVERFLOW;
            break;
        default:
            out->reason = TRR_INTERNAL; out->detail = "internal: unplanned operation reached emission";
            return TR_INVALID;
        }
    }

    if (out->n != cursor) {
        /* Layout and emission disagreeing means a size was counted differently
         * from how it was emitted, which would put every later branch at the
         * wrong displacement. Detecting it here is cheap; finding it by executing
         * wrong code is not. */
        out->reason = TRR_INTERNAL; out->detail = "internal: emitted word count disagrees with the layout";
        return TR_INVALID;
    }
    /* Clear the refusal record on success. out->reason is initialised to
     * TRR_UNSUPPORTED_OP before pass 1 so that an early return always has a
     * reason to report, and leaving it there meant a translation that succeeded
     * was still labelled with the reason it did not fail for. Nothing reads
     * reason when the status is TR_OK today, which is exactly why it is worth
     * fixing: the first caller that does would build a histogram out of
     * successes counted as refusals. */
    out->reason = TRR_OK;
    out->fail_insns = 0;
    out->fail_op_len = 0;
    out->fail_from_plan = 0;
    memset(out->fail_op, 0, sizeof(out->fail_op));
    return TR_OK;
}
