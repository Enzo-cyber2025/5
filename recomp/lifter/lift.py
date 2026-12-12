#!/usr/bin/env python3
"""Static recompiler: Windows x86-64 PE  ->  portable C (one C function per x86 function).

    python3 lift.py program.exe --out outdir [--stats-only] [--jobs N]

The generated C is compiled for the target (ARM64 Android, ARM64/x86-64 Linux) and linked with
recomp/runtime. Nothing is interpreted at run time: every x86 instruction becomes C statements
operating on a CPU state struct, and guest memory is host memory.
"""
import argparse
import bisect
import collections
import json
import os
import re
import sys

from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_REG, X86_OP_IMM, X86_OP_MEM, X86_REG_RIP, X86_REG_GS, X86_REG_FS

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe import PE  # noqa: E402

M64 = (1 << 64) - 1
UT = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t", 8: "uint64_t"}
ST = {1: "int8_t", 2: "int16_t", 4: "int32_t", 8: "int64_t"}
AT = {1: "au8", 2: "au16", 4: "au32", 8: "au64"}

_G64 = ["rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"] + ["r%d" % i for i in range(8, 16)]
_G32 = ["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"] + ["r%dd" % i for i in range(8, 16)]
_G16 = ["ax", "cx", "dx", "bx", "sp", "bp", "si", "di"] + ["r%dw" % i for i in range(8, 16)]
_G8 = ["al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil"] + ["r%db" % i for i in range(8, 16)]
REGS = {}
for _i in range(16):
    REGS[_G64[_i]] = (_i, 8, False)
    REGS[_G32[_i]] = (_i, 4, False)
    REGS[_G16[_i]] = (_i, 2, False)
    REGS[_G8[_i]] = (_i, 1, False)
for _i, _n in enumerate(["ah", "ch", "dh", "bh"]):
    REGS[_n] = (_i, 1, True)
XMMS = {"xmm%d" % i: i for i in range(16)}
YMMS = {"ymm%d" % i: i for i in range(16)}

CC = {
    "o": "of", "no": "!of", "b": "cf", "ae": "!cf", "e": "zf", "ne": "!zf",
    "be": "(cf|zf)", "a": "!(cf|zf)", "s": "sf", "ns": "!sf", "p": "pf", "np": "!pf",
    "l": "(sf!=of)", "ge": "(sf==of)", "le": "(zf|(sf!=of))", "g": "(!zf&&(sf==of))",
}

ZSP = "zf=(r==0);sf=(%s)r<0;pf=PAR8(r);"

# packed two-operand ops:  mnemonic -> runtime helper  (dst = helper(dst, src128))
PACKED_BIN = {
    "addps": "x_addps", "subps": "x_subps", "mulps": "x_mulps", "divps": "x_divps",
    "minps": "x_minps", "maxps": "x_maxps", "addpd": "x_addpd", "subpd": "x_subpd",
    "mulpd": "x_mulpd", "divpd": "x_divpd", "minpd": "x_minpd", "maxpd": "x_maxpd",
    "andps": "x_and", "andpd": "x_and", "pand": "x_and", "andnps": "x_andn", "andnpd": "x_andn",
    "pandn": "x_andn", "orps": "x_or", "orpd": "x_or", "por": "x_or", "xorps": "x_xor",
    "xorpd": "x_xor", "pxor": "x_xor",
    "sqrtps": "x_sqrtps", "sqrtpd": "x_sqrtpd", "rcpps": "x_rcpps", "rsqrtps": "x_rsqrtps",
    "unpcklps": "x_punpckldq", "unpckhps": "x_punpckhdq", "unpcklpd": "x_punpcklqdq",
    "unpckhpd": "x_punpckhqdq", "pshufb": "x_pshufb",
}
for _n in ("paddb paddw paddd paddq psubb psubw psubd psubq paddsb paddsw psubsb psubsw paddusb paddusw "
           "psubusb psubusw pmullw pmulhw pmulhuw pmulld pcmpeqb pcmpeqw pcmpeqd pcmpeqq pcmpgtb pcmpgtw "
           "pcmpgtd pcmpgtq pminub pmaxub pminsw pmaxsw pminsd pmaxsd pminud pmaxud pavgb pavgw pmuludq pmaddwd "
           "psadbw punpcklbw punpckhbw punpcklwd punpckhwd punpckldq punpckhdq punpcklqdq punpckhqdq "
           "packsswb packuswb packssdw packusdw pmuldq haddps hsubps haddpd hsubpd addsubps addsubpd").split():
    PACKED_BIN[_n] = "x_" + _n
PACKED_CONV = {"cvtdq2ps": 16, "cvttps2dq": 16, "cvtps2dq": 16, "cvttpd2dq": 16, "cvtpd2dq": 16,
               "cvtpd2ps": 16, "cvtdq2pd": 8, "cvtps2pd": 8}
PACKED_IMM1 = {"pshufd": "x_pshufd", "pshuflw": "x_pshuflw", "pshufhw": "x_pshufhw"}
PACKED_IMM2 = {"shufps": "x_shufps", "shufpd": "x_shufpd", "cmpps": "x_cmpps", "cmppd": "x_cmppd",
               "palignr": "x_palignr"}
PACKED_SHIFT = {"psllw", "pslld", "psllq", "psrlw", "psrld", "psrlq", "psraw", "psrad"}
SCALAR_BIN = {}
for _op in ("add", "sub", "mul", "div", "min", "max"):
    SCALAR_BIN[_op + "ss"] = ("f", "LDF32", "f32_" + _op, "float")
    SCALAR_BIN[_op + "sd"] = ("pd", "LDF64", "f64_" + _op, "double")
SCALAR_UN = {"sqrtss": ("f", "LDF32", "f32_sqrt"), "sqrtsd": ("pd", "LDF64", "f64_sqrt"),
             "rcpss": ("f", "LDF32", "f32_rcp"), "rsqrtss": ("f", "LDF32", "f32_rsqrt")}
CMP_PRED = ["eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord"]
# the VEX encodings take 32 predicates; 16..31 differ from 0..15 only in which NaNs raise an exception flag
CMP_PRED_VEX = CMP_PRED + ["eq_uq", "nge", "ngt", "false", "neq_oq", "ge", "gt", "true",
                           "eq_os", "lt_oq", "le_oq", "unord_s", "neq_us", "nlt_uq", "nle_uq", "ord_s",
                           "eq_us", "nge_uq", "ngt_uq", "false_os", "neq_os", "ge_oq", "gt_oq", "true_us"]
# VEX forms whose first operand is an xmm register that is only read
VEX_NOWRITE = {"comiss", "ucomiss", "comisd", "ucomisd", "pcmpistri", "pcmpestri", "pcmpistrm", "pcmpestrm"}
FULL_MOVES = {"movaps", "movups", "movapd", "movupd", "movdqa", "movdqu", "lddqu", "movntdq", "movntps", "movntpd"}
X_DST = 99          # stand-in register number: the local variable `vd` of a VEX form
VREG = {}
for _i in range(32):
    VREG["xmm%d" % _i] = ("xmm", _i)
    VREG["ymm%d" % _i] = ("ymm", _i)
    VREG["zmm%d" % _i] = ("zmm", _i)
for _i in range(8):
    VREG["k%d" % _i] = ("k", _i)
LANES = {"xmm": 1, "ymm": 2, "zmm": 4}
# AVX-512 names of the bitwise operations (the element size only matters under a write mask)
VEC_BIN_ALIAS = {"pandd": "x_and", "pandq": "x_and", "pandnd": "x_andn", "pandnq": "x_andn", "pord": "x_or", "porq": "x_or",
                 "pxord": "x_xor", "pxorq": "x_xor"}
GATHERS = {"gatherdps": (4, 4), "gatherqps": (8, 4), "gatherdpd": (4, 8), "gatherqpd": (8, 8),
           "pgatherdd": (4, 4), "pgatherqd": (8, 4), "pgatherdq": (4, 8), "pgatherqq": (8, 8)}
K_BITS = {"b": 8, "w": 16, "d": 32, "q": 64}
APPROX = {"rcpss", "rsqrtss", "rcpps", "rsqrtps"}
NOPS = {"nop", "endbr64", "pause", "lfence", "mfence", "sfence", "prefetch", "prefetchw", "prefetchnta",
        "prefetcht0", "prefetcht1", "prefetcht2", "emms", "fnop", "wait"}


class Unsupported(Exception):
    pass


class FakeDst:
    """Stands for the destination of a VEX form while the handler of the two-operand SSE form writes it."""
    type = X86_OP_REG
    size = 16
    reg = -1


class Lifter:
    def __init__(self, pe, verbose=False):
        self.pe = pe
        self.md = Cs(CS_ARCH_X86, CS_MODE_64)
        self.md.detail = True
        self._regcache = {}
        self.verbose = verbose
        # function entries
        self.entries = set()
        self.queue = collections.deque()
        # Function extents from the unwind table. A function whose prologue is split
        # (registers saved late) has several records: the first plus "chained" ones that
        # follow it directly. They are one function for jump tables and code discovery.
        self.pdata_begin = []
        self.pdata_end = {}
        cur = None
        for b, e, ch in pe.pdata:                 # sorted by address
            if ch and cur is not None and 0 <= b - self.pdata_end[cur] <= 64:
                self.pdata_end[cur] = max(self.pdata_end[cur], e)
                continue
            cur = b
            self.pdata_begin.append(b)
            self.pdata_end[b] = e
        for b, e, ch in pe.pdata:
            if not ch and pe.is_code(b):
                self.add_entry(b)
        if pe.entry:
            self.add_entry(pe.entry)
        for va in pe.exports.values():
            if pe.is_code(va):
                self.add_entry(va)
        for va in pe.tls_callbacks:
            self.add_entry(va)
        # global stats
        nbytes = pe.size_of_image
        self.imp_off = 0                     # module number << 16, for libraries recompiled next to the program
        self.seen = bytearray(nbytes)        # 1 = instruction start lifted, 2 = start but unsupported
        self.covered = bytearray(nbytes)     # code bytes covered by lifted instructions
        self.unsupported = collections.Counter()
        self.unsupported_shapes = collections.Counter()   # the same, with the kinds of operands
        self.mnemonics = collections.Counter()
        self.n_tables = 0
        self.local_regs = "local"            # registers as local variables inside each function (see localize)
        self.n_local = self.n_not_local = 0
        self.l_macros = collections.Counter()
        self.n_ijmp_unresolved = 0
        self.fn_meta = {}
        self.addr_taken = set()
        self.n_addr_entries = 0
        self.data_refs = []                  # data that instructions read from inside the code sections (jump tables)
        self.fn_cands = []
        self.keep = bytearray(nbytes)        # bytes of code sections that the program reads as data: never blanked
        self.n_keep_tables = 0
        self.data_scanned = False

    # ---------------------------------------------------------------- entries
    def note_code_refs(self, I):
        """Remember code addresses an instruction materialises as data (a function whose
        address is taken: callbacks, thread entry points, comparison functions)."""
        pe = self.pe
        for op in I.operands:
            if op.type == X86_OP_IMM:
                v = op.imm & M64
                if v >= pe.image_base + 0x1000 and pe.is_code(v):
                    self.addr_taken.add(v)
            elif op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP and I.mnemonic == "lea":
                v = (I.address + I.size + op.mem.disp) & M64
                if pe.is_code(v):
                    self.addr_taken.add(v)
                if not op.mem.index and I.operands[0].type == X86_OP_REG:
                    self.fn_leas.setdefault(self.reg(I.operands[0].reg)[0], set()).add(v)

    def note_data_refs(self, I):
        """Remember data that an instruction reads from inside a code section. The compiler
        places switch tables right after the function that uses them, so they sit between
        instructions; the translated program still reads them from the image when it runs."""
        pe = self.pe
        try:
            ops = I.operands
        except Exception:
            return
        for op in ops:
            if op.type != X86_OP_MEM:
                continue
            m = op.mem
            if m.base == X86_REG_RIP:
                if I.mnemonic == "lea":
                    continue
                t = (I.address + I.size + m.disp) & M64
                if pe.is_code(t):
                    self.fn_cands.append(("read", t, max(op.size, 1), I.address, self.fn_entry))
            elif (m.base or m.index) and 0x1000 <= m.disp < pe.size_of_image and pe.is_code(pe.image_base + m.disp) and I.mnemonic != "lea":
                size = op.size if op.size in (1, 2, 4, 8) else 4
                if I.mnemonic in ("movzx", "movsx", "movsxd"):
                    size = op.size
                self.fn_cands.append(("rva%d" % size, pe.image_base + m.disp, size, I.address, self.fn_entry))

    def close_data_refs(self):
        base = self.pe.image_base
        has_base = any(base in s for s in self.fn_leas.values())     # the function loads the image base into a register
        for kind, t, size, ia, fn in self.fn_cands:
            self.data_refs.append((kind, t, size, ia, has_base, fn))
        self.fn_cands = []

    def finish_keep(self):
        """Decide which bytes of the code sections are data. Called once, after every function is translated."""
        pe = self.pe
        base = pe.image_base
        img = pe.image
        starts = set(self.pdata_begin)
        fn_ok = set()                         # functions that read a table of addresses
        fn_n = {}                             # function -> entries of its longest table of addresses

        def mark(t, n):
            for k in range(t - base, min(t - base + n, pe.size_of_image)):
                self.keep[k] = 1

        small = []
        for kind, t, size, ia, has_base, fn in self.data_refs:
            if kind == "read":
                mark(t, size)
            elif kind in ("rva4", "rva8"):
                n = 0
                while n < 4096:
                    off = t - base + size * n
                    if off + size > pe.size_of_image:
                        break
                    v = (base + pe.u32(off)) if size == 4 else pe.u64(off)
                    if not pe.is_code(v) or (not has_base and abs(v - ia) > 0x10000):
                        break
                    n += 1
                if n >= (1 if has_base else 2):
                    mark(t, size * n)
                    self.n_keep_tables += 1
                    fn_ok.add(fn)
                    if size == 4:
                        fn_n[fn] = max(fn_n.get(fn, 0), n)
            else:
                small.append((kind, t, size, ia, has_base, fn))
        for kind, t, size, ia, has_base, fn in small:  # index tables (bytes or words) that go with a table of addresses
            if not has_base and fn not in fn_ok:
                continue
            n = 0
            top = fn_n.get(fn)                # an index table holds only numbers below the length of the address table
            while n < 512:
                off = t - base + n
                if off + size > pe.size_of_image or not pe.is_code(t + n) or (n and (t + n) in starts):
                    break
                v = int.from_bytes(img[off:off + size], "little")
                if (top is not None and v >= top) or (top is None and img[off] == 0xCC):
                    break
                n += size
            if n:
                mark(t, n)
                self.n_keep_tables += 1

    def add_entry(self, va):
        if va not in self.entries:
            self.entries.add(va)
            self.queue.append(va)

    def fn_range(self, va):
        i = bisect.bisect_right(self.pdata_begin, va) - 1
        if i >= 0:
            b = self.pdata_begin[i]
            e = self.pdata_end[b]
            if b <= va < e:
                return b, e
        return va - 0x10000, va + 0x10000

    # ---------------------------------------------------------------- operands
    def reg(self, rid):
        if rid == -1:
            return ("xmm", X_DST)
        r = self._regcache.get(rid)
        if r is None:
            name = self.md.reg_name(rid)
            r = REGS.get(name)
            if r is None:
                r = ("xmm", XMMS[name]) if name in XMMS else (("ymm", YMMS[name]) if name in YMMS else ("?", name))
            self._regcache[rid] = r
        return r

    def gpr(self, rid):
        r = self.reg(rid)
        if r[0] in ("xmm", "ymm", "?"):
            raise Unsupported("register %s" % (r[1],))
        return r

    def shape(self, I, short):
        """Mnemonic plus the kind of each operand ("vmovdqa ymm,m256"): for the list of what is not translated."""
        try:
            parts = []
            for op in I.operands:
                if op.type == X86_OP_REG:
                    parts.append(I.reg_name(op.reg).rstrip("0123456789") or "reg")
                elif op.type == X86_OP_MEM:
                    parts.append("m%d" % (op.size * 8))
                else:
                    parts.append("imm")
            return (short + " " + ",".join(parts)).strip()
        except Exception:
            return short

    def xmm(self, op):
        if op.type != X86_OP_REG:
            raise Unsupported("xmm operand expected")
        r = self.reg(op.reg)
        if r[0] != "xmm":
            raise Unsupported("non-xmm vector register")
        return r[1]

    def is_xmm(self, op):
        return op.type == X86_OP_REG and self.reg(op.reg)[0] == "xmm"

    @staticmethod
    def reg_rd(r):
        idx, size, hi = r
        if hi:
            return "(uint8_t)(c->r[%d]>>8)" % idx
        if size == 8:
            return "c->r[%d]" % idx
        return "(%s)c->r[%d]" % (UT[size], idx)

    @staticmethod
    def reg_wr(r, v):
        idx, size, hi = r
        if hi:
            return "c->r[%d]=(c->r[%d]&~0xFF00ull)|((uint64_t)(uint8_t)(%s)<<8);" % (idx, idx, v)
        if size == 8:
            return "c->r[%d]=(uint64_t)(%s);" % (idx, v)
        if size == 4:
            return "c->r[%d]=(uint32_t)(%s);" % (idx, v)
        if size == 2:
            return "c->r[%d]=(c->r[%d]&~0xFFFFull)|(uint16_t)(%s);" % (idx, idx, v)
        return "c->r[%d]=(c->r[%d]&~0xFFull)|(uint8_t)(%s);" % (idx, idx, v)

    def ea(self, op):
        m = op.mem
        parts = []
        if m.segment == X86_REG_GS:
            parts.append("c->gs_base")
            self.flags.add("seg")
        elif m.segment == X86_REG_FS:
            parts.append("c->fs_base")
            self.flags.add("seg")
        disp = m.disp
        if m.base == X86_REG_RIP:
            disp = (self.I.address + self.I.size + disp) & M64
            self.rip_ref = disp
        elif m.base:
            parts.append(self.reg_rd(self.gpr(m.base)))
        if m.index:
            ix = self.reg_rd(self.gpr(m.index))
            parts.append(ix if m.scale == 1 else "%s*%d" % (ix, m.scale))
        if disp or not parts:
            parts.append("%#xull" % (disp & M64))
        e = "+".join(parts)
        if self.I.addr_size == 4:
            e = "(uint64_t)(uint32_t)(%s)" % e
        return e

    def rd(self, op, size=None):
        size = size or op.size
        if op.type == X86_OP_REG:
            r = self.gpr(op.reg)
            if r[1] != size:
                r = (r[0], size, False)
            return self.reg_rd(r)
        if op.type == X86_OP_IMM:
            return "(%s)%#xull" % (UT[size], op.imm & ((1 << (8 * size)) - 1))
        if op.type == X86_OP_MEM:
            return "LD%d(%s)" % (8 * size, self.ea(op))
        raise Unsupported("operand type")

    def wr(self, op, v):
        if op.type == X86_OP_REG:
            return self.reg_wr(self.gpr(op.reg), v)
        if op.type == X86_OP_MEM:
            if op.mem.base == X86_REG_RIP:
                self.flags.add("ripwrite")
            return "ST%d(%s,%s);" % (8 * op.size, self.ea(op), v)
        raise Unsupported("write operand type")

    def rmw(self, op):
        """(prefix statement, read expr, write-statement builder) for a read-modify-write operand."""
        if op.type == X86_OP_REG:
            r = self.gpr(op.reg)
            return "", self.reg_rd(r), lambda v: self.reg_wr(r, v)
        if op.type == X86_OP_MEM:
            if op.mem.base == X86_REG_RIP:
                self.flags.add("ripwrite")
            b = 8 * op.size
            return "uint64_t ea=%s;" % self.ea(op), "LD%d(ea)" % b, lambda v: "ST%d(ea,%s);" % (b, v)
        raise Unsupported("rmw operand type")

    def x128(self, op):
        """128-bit source: xmm register or memory (narrow memory operands are zero-extended)."""
        if op.type == X86_OP_REG:
            return "c->x[%d]" % self.xmm(op)
        if op.type == X86_OP_MEM:
            if op.size == 16:
                return "LDX(%s)" % self.ea(op)
            if op.size == 8:
                return "((XMM){.q={LDX64(%s),0}})" % self.ea(op)
            if op.size == 4:
                return "((XMM){.d={LDX32(%s),0,0,0}})" % self.ea(op)
        raise Unsupported("xmm source")

    def xscalar(self, op, fld, ld):
        if op.type == X86_OP_REG:
            return "c->x[%d].%s[0]" % (self.xmm(op), fld)
        if op.type == X86_OP_MEM:
            return "%s(%s)" % (ld, self.ea(op))
        raise Unsupported("scalar source")

    # ---------------------------------------------------------------- one instruction -> C
    def emit(self, I):
        """Returns (lines, falls_through, local_targets)."""
        self.I = I
        self.rip_ref = None
        mn = I.mnemonic
        self.lock = False
        self.rep = None
        while True:
            head, _, tail = mn.partition(" ")
            if head == "lock":
                self.lock = True
            elif head in ("rep", "repe", "repz"):
                self.rep = "e"
            elif head in ("repne", "repnz"):
                self.rep = "ne"
            elif head in ("notrack", "bnd", "data16", "xacquire", "xrelease"):
                pass
            else:
                break
            if not tail:
                break
            mn = tail
        o = I.operands
        self.targets = []
        self.falls = True
        self.cmpmask = 7
        h = getattr(self, "i_" + mn, None)
        if h is None:
            if mn[0] == "v" and len(mn) > 3:
                h = self.vex
            elif mn[0] == "k" and len(mn) > 3 and mn[-1] in K_BITS:
                h = lambda m, ops: self.kop(m, m, list(ops))
            else:
                h = self.generic(mn)
        lines = h(mn, o)
        return lines, self.falls, self.targets

    # ---- AVX: the VEX encodings of the SSE instructions, and FMA3
    def vex(self, mn, o):
        if mn.startswith("vf") and mn[-2:] in ("sd", "ss", "pd", "ps") and mn[-5:-2] in ("132", "213", "231"):
            return self.fma(mn, o)
        base = mn[1:]
        self.cmpmask = 31
        if self.is_wide(o) or base in ("blendvps", "blendvpd", "pblendvb"):      # the VEX blends name their mask register
            return self.vec(mn, base, o)
        if base.startswith("cmp") and base[-2:] in ("ss", "sd", "ps", "pd") and base[3:-2] in CMP_PRED_VEX:
            h = self.x_cmpalias
        else:
            h = getattr(self, "i_" + base, None)
            if h is None:
                try:
                    h = self.generic(base)
                except Unsupported:
                    return self.vec(mn, base, o)      # AVX instructions that have no SSE form (broadcasts, permutes, ...)
        if h in (self.i_jcc, self.i_setcc, self.i_cmovcc) or base in NOPS:
            raise Unsupported(mn)
        self.cmpmask = 31
        if not o or not self.is_xmm(o[0]) or base in VEX_NOWRITE:
            # stores, moves to an integer register, compares: nothing above bit 127 changes
            lines = h(base, o)
            if base in ("pcmpistrm", "pcmpestrm"):
                lines = lines + ["rt_zup(c,0);"]
            return lines
        d = self.xmm(o[0])
        nreg = sum(1 for x in o if x.type != X86_OP_IMM)
        fake = FakeDst()
        if (base in PACKED_SHIFT or base in ("pslldq", "psrldq")) and o[-1].type == X86_OP_IMM:
            if len(o) != 3:
                raise Unsupported(mn)
            first, ops = "c->x[%d]" % self.xmm(o[1]), [fake, o[2]]            # vpsrlq dst, src, count
        elif nreg == 3:
            first, ops = "c->x[%d]" % self.xmm(o[1]), [fake] + list(o[2:])    # vaddsd dst, src1, src2
        elif nreg == 2:
            first, ops = "c->x[%d]" % d, [fake] + list(o[1:])                 # vmovaps dst, src
        else:
            raise Unsupported(mn)
        body = "".join(h(base, ops))
        if "c->x[%d]" % X_DST not in body:
            raise Unsupported(mn)
        # the sources are read before the destination is written, so dst may be the same register as a source
        return ["XMM vd=%s;{%s}c->x[%d]=vd;rt_zup(c,%d);" % (first, body.replace("c->x[%d]" % X_DST, "vd"), d, d)]

    def i_vzeroupper(self, mn, o):
        return ["for(int i=0;i<16;i++)rt_zup(c,i);"]

    def i_vzeroall(self, mn, o):
        return ["for(int i=0;i<16;i++){c->x[i]=x_zero();rt_zup(c,i);}"]

    # ---- BMI2 shifts: no flags, the count is taken modulo the operand size
    def bmi_shift(self, mn, o):
        sz = o[0].size
        cnt = "(%s&%d)" % (self.rd(o[2], sz), 8 * sz - 1)
        a = self.rd(o[1], sz)
        if mn == "shlx":
            v = "(%s)(%s<<%s)" % (UT[sz], a, cnt)
        elif mn == "shrx":
            v = "(%s)(%s>>%s)" % (UT[sz], a, cnt)
        else:
            v = "(%s)((%s)%s>>%s)" % (UT[sz], ST[sz], a, cnt)
        return ["%s v=%s;" % (UT[sz], v), self.wr(o[0], "v")]

    i_shlx = i_shrx = i_sarx = bmi_shift

    # ---- 256- and 512-bit vectors, write masks, and the AVX instructions without an SSE form (see VEC in rt.h)
    def vreg(self, op):
        if op.type != X86_OP_REG:
            return None
        return VREG.get(self.md.reg_name(op.reg))

    def is_wide(self, o):
        for x in o:
            if x.type == X86_OP_REG:
                v = self.vreg(x)
                if v and (v[0] in ("ymm", "zmm", "k") or v[1] >= 16):
                    return True
            elif x.type == X86_OP_MEM:
                if x.size >= 32 or (x.mem.index and VREG.get(self.md.reg_name(x.mem.index))):
                    return True
        return False

    def vsrc(self, op):
        """A source as a VEC expression; `ea` holds the address of a memory operand."""
        if op.type == X86_OP_REG:
            v = self.vreg(op)
            if not v or v[0] == "k":
                raise Unsupported("vector operand expected")
            return "v_get(c,%d)" % v[1]
        if op.type == X86_OP_MEM:
            if "{1to" in self.I.op_str:
                if op.size == 4:
                    return "v_bc32(LD32(ea))"
                if op.size == 8:
                    return "v_bc64(LD64(ea))"
                raise Unsupported("broadcast size")
            if op.size in (16, 32, 64):
                return "LDV(ea,%d)" % (op.size // 16)
        raise Unsupported("vector source")

    def vea(self, op):
        """Address of a memory operand whose index is a vector register: (base expression, index register, scale)."""
        m = op.mem
        parts = []
        if m.segment in (X86_REG_GS, X86_REG_FS):
            raise Unsupported("segment with a vector index")
        disp = m.disp
        if m.base == X86_REG_RIP:
            disp = (self.I.address + self.I.size + disp) & M64
            self.rip_ref = disp
        elif m.base:
            parts.append(self.reg_rd(self.gpr(m.base)))
        if disp or not parts:
            parts.append("%#xull" % (disp & M64))
        idx = VREG.get(self.md.reg_name(m.index))
        return "+".join(parts), idx, m.scale

    @staticmethod
    def vesz(base):
        """Element size in bytes, for the write mask of an AVX-512 form."""
        fixed = {"cvttpd2dq": 4, "cvtpd2dq": 4, "cvtps2dq": 4, "cvttps2dq": 4, "broadcastsd": 8, "punpckldq": 4, "punpckhdq": 4,
                 "packssdw": 2, "packusdw": 2, "pmaddwd": 4, "psadbw": 8, "pshufb": 1, "palignr": 1, "pmulhw": 2, "pmulhuw": 2}
        if base in fixed:
            return fixed[base]
        m = re.search(r"(8|16|32|64)(x\d)?$", base)
        if m:
            return int(m.group(1)) // 8
        if base.endswith("pd") or base.endswith("q"):
            return 8
        if base.endswith("ps") or base.endswith("d"):
            return 4
        if base.endswith("w"):
            return 2
        if base.endswith("b"):
            return 1
        return 4

    def vec(self, mn, base, o):
        I = self.I
        if "{sae}" in I.op_str or "{rn-" in I.op_str or "{rd-" in I.op_str or "{ru-" in I.op_str or "{rz-" in I.op_str:
            raise Unsupported(mn)
        ops = list(o)
        if not ops:
            raise Unsupported(mn)
        kinds = [self.vreg(x) for x in ops]
        if base[0] == "k" and base[-1] in K_BITS and kinds[0] and kinds[0][0] == "k" or base.startswith(("kmov", "kortest")):
            return self.kop(mn, base, ops)
        mask, zero = None, 0
        if len(ops) > 1 and kinds[1] and kinds[1][0] == "k":
            mask, zero = kinds[1][1], 1 if ops[1].avx_zero_opmask else 0
            del ops[1]
            del kinds[1]
            if mask == 0:
                raise Unsupported(mn)
        mem = [x for x in ops if x.type == X86_OP_MEM]
        if len(mem) > 1:
            raise Unsupported(mn)
        vecidx = bool(mem and mem[0].mem.index and VREG.get(self.md.reg_name(mem[0].mem.index)))
        pre = "uint64_t ea=%s;" % self.ea(mem[0]) if mem and not vecidx else ""
        if mem and ops[0].type == X86_OP_MEM and mem[0].mem.base == X86_REG_RIP:
            self.flags.add("ripwrite")
        def lanes_of(x, k):
            if k and k[0] in LANES:
                return LANES[k[0]]
            if x.type == X86_OP_MEM and x.size in (16, 32, 64) and "{1to" not in I.op_str:
                return x.size // 16
            return 0
        L = max([lanes_of(x, k) for x, k in zip(ops, kinds)] + [1])
        d = kinds[0]
        esz = self.vesz(base)
        imm = ops[-1].imm & 0xFF if ops[-1].type == X86_OP_IMM else None
        nops = len(ops) - (1 if imm is not None else 0)
        V = self.vsrc
        body = None            # statements that define `VEC r`, the new value of a vector destination
        done = None            # or: complete statements (stores, results in integer or mask registers)

        def kres(expr):
            if not d or d[0] != "k":
                raise Unsupported(mn)
            return pre + "c->k[%d]=(%s)%s;" % (d[1], expr, "&c->k[%d]" % mask if mask is not None else "")

        m_mov = re.match(r"movdq[au](8|16|32|64)$", base)
        if (base in FULL_MOVES or m_mov) and nops == 2 and imm is None:
            if ops[0].type == X86_OP_MEM:
                if mask is not None:
                    raise Unsupported(mn)
                done = pre + "STV(ea,%s,%d);" % (V(ops[1]), ops[0].size // 16)
            else:
                body = "VEC r=%s;" % V(ops[1])
        elif base in PACKED_BIN or base in VEC_BIN_ALIAS:
            fn = PACKED_BIN.get(base) or VEC_BIN_ALIAS[base]
            if base in APPROX:
                self.flags.add("approx")
            if d and d[0] == "k" and base.startswith(("pcmpeq", "pcmpgt")) and nops == 3:
                done = kres("v_pcmp_k(%s,%s,%d,%d,1,%d)" % (V(ops[1]), V(ops[2]), 0 if base.startswith("pcmpeq") else 6, esz, L * 16 // esz))
            elif nops == 3 and imm is None:
                body = "VEC a=%s,b=%s,r=v_zero();V_LANES(r,%d,%s(a.p[l_],b.p[l_]));" % (V(ops[1]), V(ops[2]), L, fn)
            elif nops == 2 and imm is None and base in ("sqrtps", "sqrtpd", "rcpps", "rsqrtps"):
                body = "VEC a=%s,r=v_zero();V_LANES(r,%d,%s(a.p[l_],a.p[l_]));" % (V(ops[1]), L, fn)
        elif base in ("cvtdq2ps", "cvttps2dq", "cvtps2dq") and nops == 2:
            body = "VEC a=%s,r=v_zero();V_LANES(r,%d,x_%s(a.p[l_]));" % (V(ops[1]), L, base)
        elif base in ("cvtdq2pd", "cvtps2pd") and nops == 2 and d and d[0] in LANES:
            dl = LANES[d[0]]
            src = V(ops[1]) if ops[1].type == X86_OP_REG or ops[1].size >= 16 else None
            if src is None:
                if ops[1].size != 8:
                    raise Unsupported(mn)
                src = "v_q(LD64(ea))"
            body = "VEC a=%s,r=v_zero();V_LANES(r,%d,x_%s(x_psrldq(a.p[l_>>1],(l_&1)*8)));" % (src, dl, base)
        elif base in ("cvtpd2ps", "cvttpd2dq", "cvtpd2dq") and nops == 2:
            ls = lanes_of(ops[1], kinds[1])
            if not ls:
                raise Unsupported(mn)
            body = "VEC a=%s,r=v_zero();for(int l_=0;l_<%d;l_++)r.q[l_]=x_%s(a.p[l_]).q[0];" % (V(ops[1]), ls, base)
        elif base in PACKED_SHIFT and nops >= 2:
            if imm is not None and nops == 2:
                body = "VEC a=%s,r=v_zero();V_LANES(r,%d,x_%s(a.p[l_],%dull));" % (V(ops[1]), L, base, imm)
            elif imm is None and nops == 3:
                cnt = "v_get(c,%d).q[0]" % kinds[2][1] if kinds[2] else "LDX(ea).q[0]"
                if ops[2].type == X86_OP_MEM and ops[2].size != 16:
                    raise Unsupported(mn)
                body = "VEC a=%s,r=v_zero();uint64_t n=%s;V_LANES(r,%d,x_%s(a.p[l_],n));" % (V(ops[1]), cnt, L, base)
        elif base in ("pslldq", "psrldq") and imm is not None and nops == 2:
            body = "VEC a=%s,r=v_zero();V_LANES(r,%d,x_%s(a.p[l_],%d));" % (V(ops[1]), L, base, imm)
        elif base in PACKED_IMM1 and imm is not None and nops == 2:
            body = "VEC a=%s,r=v_zero();V_LANES(r,%d,%s(a.p[l_],%d));" % (V(ops[1]), L, PACKED_IMM1[base], imm)
        elif base in ("shufps", "palignr", "dpps") and imm is not None and nops == 3:
            body = "VEC a=%s,b=%s,r=v_zero();V_LANES(r,%d,x_%s(a.p[l_],b.p[l_],%d));" % (V(ops[1]), V(ops[2]), L, base, imm)
        elif base == "dppd" and imm is not None and nops == 3 and L == 1:
            body = "VEC a=%s,b=%s,r=v_zero();r.p[0]=x_dppd(a.p[0],b.p[0],%d);" % (V(ops[1]), V(ops[2]), imm)
        elif base == "shufpd" and imm is not None and nops == 3:
            body = "VEC a=%s,b=%s,r=v_zero();V_LANES(r,%d,x_shufpd(a.p[l_],b.p[l_],(%d>>(2*l_))&3));" % (V(ops[1]), V(ops[2]), L, imm)
        elif base.startswith("cmp") and base[-2:] in ("ps", "pd") and nops == 3 and (base[3:-2] in CMP_PRED_VEX or (base in ("cmpps", "cmppd") and imm is not None)):
            kind = base[-2:]
            pred = imm & 31 if base in ("cmpps", "cmppd") else CMP_PRED_VEX.index(base[3:-2])
            if d and d[0] == "k":
                done = kres("v_cmp%s_k(%s,%s,%d,%d)" % (kind, V(ops[1]), V(ops[2]), pred, L * 16 // (4 if kind == "ps" else 8)))
            else:
                body = "VEC a=%s,b=%s,r=v_zero();V_LANES(r,%d,x_cmp%s(a.p[l_],b.p[l_],%d));" % (V(ops[1]), V(ops[2]), L, kind, pred)
        elif re.match(r"pcmp(eq|lt|le|neq|nlt|nle|false|true)u?[bwdq]$", base) and imm is None and nops == 3 and d and d[0] == "k":
            m = re.match(r"pcmp(eq|lt|le|neq|nlt|nle|false|true)(u?)([bwdq])$", base)
            pred = ["eq", "lt", "le", "false", "neq", "nlt", "nle", "true"].index(m.group(1))
            done = kres("v_pcmp_k(%s,%s,%d,%d,%d,%d)" % (V(ops[1]), V(ops[2]), pred, esz, 0 if m.group(2) else 1, L * 16 // esz))
        elif re.match(r"pcmpu?[bwdq]$", base) and imm is not None and nops == 3 and d and d[0] == "k":
            done = kres("v_pcmp_k(%s,%s,%d,%d,%d,%d)" % (V(ops[1]), V(ops[2]), imm & 7, esz, 0 if "u" in base[4:5] else 1, L * 16 // esz))
        elif base in ("broadcastss", "broadcastsd", "pbroadcastb", "pbroadcastw", "pbroadcastd", "pbroadcastq") and nops == 2:
            bits = {"broadcastss": 32, "broadcastsd": 64, "pbroadcastb": 8, "pbroadcastw": 16, "pbroadcastd": 32, "pbroadcastq": 64}[base]
            fld = {8: "b", 16: "w", 32: "d", 64: "q"}[bits]
            if kinds[1]:
                x = "v_get(c,%d).%s[0]" % (kinds[1][1], fld)
            elif ops[1].type == X86_OP_MEM:
                x = "LD%d(ea)" % bits
            else:
                x = "(%s)%s" % (UT[bits // 8], self.rd(ops[1], 8 if bits == 64 else 4))
            body = "VEC r=v_bc%d(%s);" % (bits, x)
        elif re.match(r"broadcast[fi](128|32x4|64x2)$", base) and nops == 2 and ops[1].type == X86_OP_MEM:
            body = "VEC r=v_bc128(LDX(ea));"
        elif re.match(r"broadcast[fi](64x4|32x8)$", base) and nops == 2 and ops[1].type == X86_OP_MEM:
            body = "VEC r=v_bc256(LDV(ea,2));"
        elif base in ("perm2f128", "perm2i128") and imm is not None and nops == 3:
            body = "VEC r=v_perm2x128(%s,%s,%d);" % (V(ops[1]), V(ops[2]), imm)
        elif re.match(r"insert[fi](128|32x4|64x2)$", base) and imm is not None and nops == 3:
            x = "v_get(c,%d).p[0]" % kinds[2][1] if kinds[2] else "LDX(ea)"
            body = "VEC r=%s;r.p[%d]=%s;" % (V(ops[1]), imm & (L - 1), x)
        elif re.match(r"insert[fi](64x4|32x8)$", base) and imm is not None and nops == 3:
            x = V(ops[2]) if kinds[2] else "LDV(ea,2)"
            body = "VEC r=%s,b=%s;r.p[%d]=b.p[0];r.p[%d]=b.p[1];" % (V(ops[1]), x, 2 * (imm & 1), 2 * (imm & 1) + 1)
        elif re.match(r"extract[fi](128|32x4|64x2)$", base) and imm is not None and nops == 2 and kinds[1]:
            t = "v_get(c,%d).p[%d]" % (kinds[1][1], imm & (LANES[kinds[1][0]] - 1))
            if ops[0].type == X86_OP_MEM:
                if mask is not None:
                    raise Unsupported(mn)
                done = pre + "STX(ea,%s);" % t
            else:
                body = "VEC r=v_x(%s);" % t
        elif re.match(r"extract[fi](64x4|32x8)$", base) and imm is not None and nops == 2 and kinds[1]:
            calc = "VEC a=v_get(c,%d),r=v_zero();r.p[0]=a.p[%d];r.p[1]=a.p[%d];" % (kinds[1][1], 2 * (imm & 1), 2 * (imm & 1) + 1)
            if ops[0].type == X86_OP_MEM:
                if mask is not None:
                    raise Unsupported(mn)
                done = pre + calc + "STV(ea,r,2);"
            else:
                body = calc
        elif base in ("permps", "permd") and nops == 3 and imm is None:
            body = "VEC r=v_permvar(%s,%s,4,%d);" % (V(ops[1]), V(ops[2]), 4 * L)
        elif base in ("permq", "permpd") and nops == 2 and imm is not None:
            body = "VEC r=v_permq_imm(%s,%d,%d);" % (V(ops[1]), imm, L)
        elif base in ("permq", "permpd") and nops == 3 and imm is None and L > 1:
            body = "VEC r=v_permvar(%s,%s,8,%d);" % (V(ops[1]), V(ops[2]), 2 * L)
        elif base == "permilps" and nops == 2 and imm is not None:
            body = "VEC a=%s,r=v_zero();V_LANES(r,%d,x_pshufd(a.p[l_],%d));" % (V(ops[1]), L, imm)
        elif base == "permilps" and nops == 3:
            body = "VEC r=v_permilps(%s,%s,%d);" % (V(ops[1]), V(ops[2]), L)
        elif base == "permilpd" and nops == 2 and imm is not None:
            body = "VEC r=v_permilpd_imm(%s,%d,%d);" % (V(ops[1]), imm, L)
        elif base == "permilpd" and nops == 3:
            body = "VEC r=v_permilpd(%s,%s,%d);" % (V(ops[1]), V(ops[2]), L)
        elif re.match(r"pmov[sz]x(bw|bd|bq|wd|wq|dq)$", base) and nops == 2 and d and d[0] in LANES:
            ssz = {"b": 1, "w": 2, "d": 4}[base[-2]]
            dsz = {"w": 2, "d": 4, "q": 8}[base[-1]]
            n = LANES[d[0]] * 16 // dsz
            if kinds[1]:
                src = V(ops[1])
            else:
                nb = n * ssz
                if ops[1].size != nb:
                    raise Unsupported(mn)
                src = "LDV(ea,%d)" % (nb // 16) if nb >= 16 else "v_q(LD%d(ea))" % (8 * nb)
            body = "VEC r=v_widen(%s,%d,%d,%d,%d);" % (src, ssz, dsz, 1 if base[4] == "s" else 0, n)
            L = LANES[d[0]]
        elif base in ("blendps", "blendpd", "pblendd", "pblendw") and imm is not None and nops == 3:
            bsz = {"blendps": 4, "blendpd": 8, "pblendd": 4, "pblendw": 2}[base]
            m = imm
            if base == "pblendw":
                m = sum(imm << (8 * l) for l in range(L))
            body = "VEC r=v_blend(%s,%s,%#xull,%d,%d);" % (V(ops[1]), V(ops[2]), m, bsz, L * 16 // bsz)
        elif base in ("blendvps", "blendvpd", "pblendvb") and nops == 4 and imm is None:
            bsz = {"blendvps": 4, "blendvpd": 8, "pblendvb": 1}[base]
            body = "VEC r=v_blendv(%s,%s,%s,%d,%d);" % (V(ops[1]), V(ops[2]), V(ops[3]), bsz, L * 16 // bsz)
        elif base in GATHERS and vecidx and d and d[0] in LANES:
            isz, gsz = GATHERS[base]
            bexpr, idx, scale = self.vea(mem[0])
            dl = LANES[d[0]]
            n = min(dl * 16 // gsz, LANES[idx[0]] * 16 // isz)
            if mask is not None and nops == 2:          # AVX-512: the mask register says which elements, and ends up empty
                done = "VEC r=v_gather_k(v_get(c,%d),%s,v_get(c,%d),%d,c->k[%d],%d,%d,%d);v_set(c,%d,r,%d);c->k[%d]=0;" % (
                    d[1], bexpr, idx[1], scale, mask, isz, gsz, n, d[1], dl, mask)
                mask = None
            elif mask is None and nops == 3 and kinds[2]:
                done = "VEC m=v_get(c,%d),r=v_gather(v_get(c,%d),%s,v_get(c,%d),%d,m,%d,%d,%d);v_set(c,%d,r,%d);v_set(c,%d,v_zero(),1);" % (
                    kinds[2][1], d[1], bexpr, idx[1], scale, isz, gsz, n, d[1], dl, kinds[2][1])
        elif base in ("maskmovps", "maskmovpd", "pmaskmovd", "pmaskmovq") and nops == 3 and mem and mask is None:
            n = L * 16 // esz
            if ops[0].type == X86_OP_MEM:
                done = pre + "v_maskstore(ea,%s,%s,%d,%d);" % (V(ops[1]), V(ops[2]), esz, n)
            else:
                body = "VEC r=v_maskload(ea,%s,%d,%d);" % (V(ops[1]), esz, n)
        elif base in ("pmovmskb", "movmskps", "movmskpd") and nops == 2 and kinds[1] and kinds[1][0] == "ymm" and mask is None:
            sh = {"pmovmskb": 16, "movmskps": 4, "movmskpd": 2}[base]
            done = "VEC a=%s;%s" % (V(ops[1]), self.wr(ops[0], "(uint32_t)(x_%s(a.p[0])|(x_%s(a.p[1])<<%d))" % (base, base, sh)))
        if done is not None:
            if mask is not None and not done.startswith(pre + "c->k["):
                raise Unsupported(mn)
            return [done]
        if body is None or not d or d[0] not in LANES:
            raise Unsupported(mn)
        tail = ""
        if mask is not None:
            tail = "r=v_mask(r,v_get(c,%d),c->k[%d],%d,%d);" % (d[1], mask, esz, zero)
        return [pre + body + tail + "v_set(c,%d,r,%d);" % (d[1], LANES[d[0]])]

    def kop(self, mn, base, ops):
        """Mask registers: kand/kandn/kor/kxor/kxnor/knot/kmov/kortest, with the width as the last letter."""
        bits = K_BITS.get(base[-1])
        if not bits:
            raise Unsupported(mn)
        op = base[1:-1]
        msk = "%#xull" % ((1 << bits) - 1)
        def k(x):
            v = self.vreg(x)
            if not v or v[0] != "k":
                raise Unsupported(mn)
            return "c->k[%d]" % v[1]
        if op in ("and", "andn", "or", "xor", "xnor") and len(ops) == 3:
            a, b = k(ops[1]), k(ops[2])
            e = {"and": "%s&%s", "andn": "~%s&%s", "or": "%s|%s", "xor": "%s^%s", "xnor": "~(%s^%s)"}[op] % (a, b)
            return ["%s=(%s)&%s;" % (k(ops[0]), e, msk)]
        if op == "not" and len(ops) == 2:
            return ["%s=~%s&%s;" % (k(ops[0]), k(ops[1]), msk)]
        if op == "ortest" and len(ops) == 2:
            return ["uint64_t t=(%s|%s)&%s;zf=(t==0);cf=(t==%s);of=0;sf=0;af=0;pf=0;" % (k(ops[0]), k(ops[1]), msk, msk)]
        if op == "mov" and len(ops) == 2:
            v0, v1 = self.vreg(ops[0]), self.vreg(ops[1])
            if v0 and v0[0] == "k":
                if v1 and v1[0] == "k":
                    src = k(ops[1])
                elif ops[1].type == X86_OP_MEM:
                    src = "LD%d(%s)" % (bits, self.ea(ops[1]))
                else:
                    src = self.rd(ops[1], 8 if bits == 64 else 4)
                return ["%s=(uint64_t)(%s)&%s;" % (k(ops[0]), src, msk)]
            if v1 and v1[0] == "k":
                if ops[0].type == X86_OP_MEM:
                    return ["ST%d(%s,(%s)(%s&%s));" % (bits, self.ea(ops[0]), UT[bits // 8], k(ops[1]), msk)]
                r = self.gpr(ops[0].reg)
                r = (r[0], 8 if bits == 64 else 4, False)
                return [self.reg_wr(r, "%s&%s" % (k(ops[1]), msk))]
        raise Unsupported(mn)

    def fma(self, mn, o):
        """vf[n]m{add,sub}{132,213,231}{sd,ss,pd,ps}: one rounding for a*b+c."""
        kind, form, op = mn[-2:], mn[-5:-2], mn[2:-5]
        if op not in ("madd", "msub", "nmadd", "nmsub"):
            raise Unsupported(mn)
        mode = (1 if op[0] == "n" else 0) | (2 if op.endswith("sub") else 0)
        if self.is_wide(o):
            return self.vec_fma(mn, kind, form, mode, o)
        if len(o) != 3:
            raise Unsupported(mn)
        d, s1 = self.xmm(o[0]), self.xmm(o[1])
        if kind in ("sd", "ss"):
            fld, ld, ty, fn = ("pd", "LDF64", "double", "f64_fma") if kind == "sd" else ("f", "LDF32", "float", "f32_fma")
            x = ["c->x[%d].%s[0]" % (d, fld), "c->x[%d].%s[0]" % (s1, fld), self.xscalar(o[2], fld, ld)]
        else:
            ty, fn = "XMM", "x_fma" + kind
            x = ["c->x[%d]" % d, "c->x[%d]" % s1, self.x128(o[2])]
        a, b, cc = {"132": (0, 2, 1), "213": (1, 0, 2), "231": (1, 2, 0)}[form]
        res = "%s(v%d,v%d,v%d,%d)" % (fn, a, b, cc, mode)
        store = "c->x[%d].%s[0]=%s;" % (d, fld, res) if kind in ("sd", "ss") else "c->x[%d]=%s;" % (d, res)
        return ["%s v0=%s,v1=%s,v2=%s;%srt_zup(c,%d);" % (ty, x[0], x[1], x[2], store, d)]

    def vec_fma(self, mn, kind, form, mode, o):
        ops = list(o)
        kinds = [self.vreg(x) for x in ops]
        mask, zero = None, 0
        if len(ops) > 1 and kinds[1] and kinds[1][0] == "k":
            mask, zero = kinds[1][1], 1 if ops[1].avx_zero_opmask else 0
            del ops[1]
            del kinds[1]
        if kind not in ("ps", "pd") or len(ops) != 3 or not kinds[0] or kinds[0][0] not in LANES or not kinds[1] or "{" in self.I.op_str.replace("{k", "").replace("{z}", "").replace("{1to", ""):
            raise Unsupported(mn)
        d = kinds[0]
        L = LANES[d[0]]
        pre = "uint64_t ea=%s;" % self.ea(ops[2]) if ops[2].type == X86_OP_MEM else ""
        a, b, cc = {"132": (0, 2, 1), "213": (1, 0, 2), "231": (1, 2, 0)}[form]
        body = "VEC v0=%s,v1=%s,v2=%s,r=v_zero();V_LANES(r,%d,x_fma%s(v%d.p[l_],v%d.p[l_],v%d.p[l_],%d));" % (
            self.vsrc(ops[0]), self.vsrc(ops[1]), self.vsrc(ops[2]), L, kind, a, b, cc, mode)
        if mask is not None:
            body += "r=v_mask(r,v0,c->k[%d],%d,%d);" % (mask, 4 if kind == "ps" else 8, zero)
        return [pre + body + "v_set(c,%d,r,%d);" % (d[1], L)]

    # ---- SSE4.2 string compares
    def pcmpstr(self, mn, o):
        imm = o[2].imm & 0xFF
        a, b = "c->x[%d]" % self.xmm(o[0]), self.x128(o[1])
        if mn[4] == "e":
            w = 8 if (self.I.rex & 8) else 4
            la = "rt_pcmplen((%s)c->r[0],%d)" % (ST[w], imm)
            lb = "rt_pcmplen((%s)c->r[2],%d)" % (ST[w], imm)
        else:
            la = lb = "-1"
        out = "c->r[1]=rt_pcmpidx(m,%d);" % imm if mn[-1] == "i" else "c->x[0]=rt_pcmpmask(m,%d);" % imm
        return ["uint32_t fl;XMM va=%s,vb=%s;uint32_t m=rt_pcmpstr(va,vb,%s,%s,%d,&fl);%s"
                "cf=fl&1;zf=(fl>>1)&1;sf=(fl>>2)&1;of=(fl>>3)&1;af=0;pf=0;" % (a, b, la, lb, imm, out)]

    i_pcmpistri = i_pcmpistrm = i_pcmpestri = i_pcmpestrm = pcmpstr

    def generic(self, mn):
        if mn in NOPS:
            return lambda mn, o: []
        if mn[0] == "j" and mn[1:] in CC:
            return self.i_jcc
        if mn.startswith("set") and mn[3:] in CC:
            return self.i_setcc
        if mn.startswith("cmov") and mn[4:] in CC:
            return self.i_cmovcc
        if mn in PACKED_BIN:
            return self.x_bin
        if mn in PACKED_CONV:
            return self.x_conv
        if mn in PACKED_IMM1:
            return self.x_imm1
        if mn in PACKED_IMM2:
            return self.x_imm2
        if mn in PACKED_SHIFT:
            return self.x_shift
        if mn in SCALAR_BIN:
            return self.x_sbin
        if mn in SCALAR_UN:
            return self.x_sun
        if mn.startswith("cmp") and len(mn) > 5 and mn[-2:] in ("ss", "sd", "ps", "pd") and mn[3:-2] in CMP_PRED:
            return self.x_cmpalias
        raise Unsupported(mn)

    # ---- data movement
    def i_mov(self, mn, o):
        return [self.wr(o[0], self.rd(o[1], o[0].size))]

    i_movabs = i_mov
    i_movnti = i_mov

    def i_movzx(self, mn, o):
        return [self.wr(o[0], self.rd(o[1]))]

    def i_movsx(self, mn, o):
        return [self.wr(o[0], "(%s)(%s)%s" % (ST[o[0].size], ST[o[1].size], self.rd(o[1])))]

    i_movsxd = i_movsx

    def i_lea(self, mn, o):
        v = self.ea(o[1])
        self.rip_ref = None
        return [self.wr(o[0], v)]

    def i_push(self, mn, o):
        if o[0].size == 2:
            raise Unsupported("push16")
        if o[0].type == X86_OP_IMM:
            v = "%#xull" % (o[0].imm & M64)
        else:
            v = self.rd(o[0], 8)
        return ["uint64_t v=%s;c->r[4]-=8;STK64(c->r[4],v);" % v]

    def i_pop(self, mn, o):
        if o[0].size == 2:
            raise Unsupported("pop16")
        return ["uint64_t v=LDK64(c->r[4]);c->r[4]+=8;", self.wr(o[0], "v")]

    def i_leave(self, mn, o):
        return ["c->r[4]=c->r[5];c->r[5]=LDK64(c->r[4]);c->r[4]+=8;"]

    def i_xchg(self, mn, o):
        sz = o[0].size
        a, b = (o[0], o[1]) if o[0].type == X86_OP_MEM else (o[1], o[0])
        if a.type == X86_OP_MEM:
            return ["uint64_t ea=%s;" % self.ea(a),
                    "%s v=__atomic_exchange_n((%s*)ea,%s,__ATOMIC_SEQ_CST);" % (UT[sz], AT[sz], self.rd(b)),
                    self.wr(b, "v")]
        return ["%s x=%s,y=%s;" % (UT[sz], self.rd(o[0]), self.rd(o[1])), self.wr(o[0], "y"), self.wr(o[1], "x")]

    def i_bswap(self, mn, o):
        return [self.wr(o[0], "__builtin_bswap%d(%s)" % (8 * o[0].size, self.rd(o[0])))]

    def i_movbe(self, mn, o):
        sz = o[0].size
        return [self.wr(o[0], "__builtin_bswap%d(%s)" % (8 * sz, self.rd(o[1], sz)))]

    def i_cbw(self, mn, o):
        return ["c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)(int16_t)(int8_t)c->r[0];"]

    def i_cwde(self, mn, o):
        return ["c->r[0]=(uint32_t)(int32_t)(int16_t)c->r[0];"]

    def i_cdqe(self, mn, o):
        return ["c->r[0]=(uint64_t)(int64_t)(int32_t)c->r[0];"]

    def i_cwd(self, mn, o):
        return ["c->r[2]=(c->r[2]&~0xFFFFull)|(uint16_t)(((int16_t)c->r[0])>>15);"]

    def i_cdq(self, mn, o):
        return ["c->r[2]=(uint32_t)(((int32_t)c->r[0])>>31);"]

    def i_cqo(self, mn, o):
        return ["c->r[2]=(uint64_t)(((int64_t)c->r[0])>>63);"]

    def i_setcc(self, mn, o):
        return [self.wr(o[0], "(uint8_t)(%s?1:0)" % CC[mn[3:]])]

    def i_cmovcc(self, mn, o):
        sz = o[0].size
        # a 32-bit cmov always zero-extends the destination, taken or not
        return ["%s v=%s?%s:%s;" % (UT[sz], CC[mn[4:]], self.rd(o[1], sz), self.rd(o[0])), self.wr(o[0], "v")]

    # ---- integer arithmetic
    def arith(self, mn, o):
        sz = o[0].size
        T, S = UT[sz], ST[sz]
        pre, drd, dwr = self.rmw(o[0])
        b = self.rd(o[1], sz)
        L = [pre] if pre else []
        atomic = self.lock and o[0].type == X86_OP_MEM
        ptr = "(%s*)ea" % AT[sz]
        zsp = ZSP % S
        if mn == "add":
            if atomic:
                L.append("%s b=%s;%s a=__atomic_fetch_add(%s,b,__ATOMIC_SEQ_CST);%s r=a+b;" % (T, b, T, ptr, T))
            else:
                L.append("%s a=%s,b=%s;%s r=a+b;" % (T, drd, b, T))
            L.append("cf=r<a;of=(%s)((a^r)&(b^r))<0;af=((a^b^r)>>4)&1;%s" % (S, zsp))
        elif mn == "adc":
            L.append("%s a=%s,b=%s;uint8_t ci=cf;%s r=a+b+ci;" % (T, drd, b, T))
            L.append("cf=(r<a)|(ci&(r==a));of=(%s)((a^r)&(b^r))<0;af=((a^b^r)>>4)&1;%s" % (S, zsp))
        elif mn in ("sub", "cmp"):
            if atomic and mn == "sub":
                L.append("%s b=%s;%s a=__atomic_fetch_sub(%s,b,__ATOMIC_SEQ_CST);%s r=a-b;" % (T, b, T, ptr, T))
            else:
                L.append("%s a=%s,b=%s;%s r=a-b;" % (T, drd, b, T))
            L.append("cf=a<b;of=(%s)((a^b)&(a^r))<0;af=((a^b^r)>>4)&1;%s" % (S, zsp))
        elif mn == "sbb":
            L.append("%s a=%s,b=%s;uint8_t ci=cf;%s r=a-b-ci;" % (T, drd, b, T))
            L.append("cf=(a<b)|(ci&(a==b));of=(%s)((a^b)&(a^r))<0;af=((a^b^r)>>4)&1;%s" % (S, zsp))
        else:
            cop = {"and": "&", "or": "|", "xor": "^", "test": "&"}[mn]
            if atomic and mn != "test":
                fn = {"and": "__atomic_fetch_and", "or": "__atomic_fetch_or", "xor": "__atomic_fetch_xor"}[mn]
                L.append("%s b=%s;%s a=%s(%s,b,__ATOMIC_SEQ_CST);%s r=a%sb;" % (T, b, T, fn, ptr, T, cop))
            else:
                L.append("%s a=%s,b=%s;%s r=a%sb;" % (T, drd, b, T, cop))
            L.append("cf=0;of=0;af=0;%s" % zsp)
        if mn not in ("cmp", "test") and not (atomic and mn in ("add", "sub", "and", "or", "xor")):
            L.append(dwr("r"))
        return L

    i_add = i_adc = i_sub = i_sbb = i_cmp = i_and = i_or = i_xor = i_test = arith

    def incdec(self, mn, o):
        sz = o[0].size
        T, S = UT[sz], ST[sz]
        pre, drd, dwr = self.rmw(o[0])
        L = [pre] if pre else []
        atomic = self.lock and o[0].type == X86_OP_MEM
        op = "+" if mn == "inc" else "-"
        if atomic:
            fn = "__atomic_fetch_add" if mn == "inc" else "__atomic_fetch_sub"
            L.append("%s a=%s((%s*)ea,1,__ATOMIC_SEQ_CST);%s r=a%s1;" % (T, fn, AT[sz], T, op))
        else:
            L.append("%s a=%s;%s r=a%s1;" % (T, drd, T, op))
        if mn == "inc":
            L.append("of=(%s)(~a&r)<0;af=((a^r)>>4)&1;%s" % (S, ZSP % S))
        else:
            L.append("of=(%s)(a&~r)<0;af=((a^r)>>4)&1;%s" % (S, ZSP % S))
        if not atomic:
            L.append(dwr("r"))
        return L

    i_inc = i_dec = incdec

    def i_neg(self, mn, o):
        sz = o[0].size
        T, S = UT[sz], ST[sz]
        pre, drd, dwr = self.rmw(o[0])
        return ([pre] if pre else []) + [
            "%s a=%s;%s r=(%s)(0-a);cf=a!=0;of=(%s)(a&r)<0;af=((a^r)>>4)&1;%s" % (T, drd, T, T, S, ZSP % S), dwr("r")]

    def i_not(self, mn, o):
        pre, drd, dwr = self.rmw(o[0])
        return ([pre] if pre else []) + [dwr("~%s" % drd)]

    def shift(self, mn, o):
        sz = o[0].size
        W = 8 * sz
        T, S = UT[sz], ST[sz]
        pre, drd, dwr = self.rmw(o[0])
        cnt = self.rd(o[1], 1) if len(o) > 1 else "1"
        mask = 63 if W == 64 else 31
        L = [pre] if pre else []
        L.append("%s a=%s;unsigned n=(%s)&%d;%s r=a;" % (T, drd, cnt, mask, T))
        zsp = ZSP % S
        msb = "((r>>%d)&1)" % (W - 1)
        if mn in ("shl", "sal"):
            L.append("if(n){r=(%s)((uint64_t)a<<n);cf=n<=%d?(uint8_t)(((uint64_t)a>>(%d-n))&1):0;of=%s^cf;af=0;%s}" % (T, W, W, msb, zsp))
        elif mn == "shr":
            L.append("if(n){r=(%s)((uint64_t)a>>n);cf=(uint8_t)(((uint64_t)a>>(n-1))&1);of=(a>>%d)&1;af=0;%s}" % (T, W - 1, zsp))
        elif mn == "sar":
            L.append("if(n){r=(%s)((int64_t)(%s)a>>n);cf=(uint8_t)(((int64_t)(%s)a>>(n-1))&1);of=0;af=0;%s}" % (T, S, S, zsp))
        elif mn == "rol":
            L.append("if(n){unsigned k=n%%%d;r=(%s)(((uint64_t)a<<k)|((uint64_t)a>>((%d-k)%%%d)));cf=r&1;of=%s^cf;}" % (W, T, W, W, msb))
        elif mn == "ror":
            L.append("if(n){unsigned k=n%%%d;r=(%s)(((uint64_t)a>>k)|((uint64_t)a<<((%d-k)%%%d)));cf=%s;of=((r>>%d)^(r>>%d))&1;}" % (W, T, W, W, msb, W - 1, W - 2))
        elif mn == "rcl":
            L.append("r=(%s)rt_rcl(a,n,%d,&cf,&of);" % (T, W))
        elif mn == "rcr":
            L.append("r=(%s)rt_rcr(a,n,%d,&cf,&of);" % (T, W))
        L.append(dwr("r"))
        return L

    i_shl = i_sal = i_shr = i_sar = i_rol = i_ror = i_rcl = i_rcr = shift

    def dshift(self, mn, o):
        sz = o[0].size
        W = 8 * sz
        T, S = UT[sz], ST[sz]
        pre, drd, dwr = self.rmw(o[0])
        mask = 63 if W == 64 else 31
        L = [pre] if pre else []
        L.append("%s a=%s,b=%s;unsigned n=(%s)&%d;%s r=a;" % (T, drd, self.rd(o[1]), self.rd(o[2], 1), mask, T))
        if mn == "shld":
            L.append("if(n&&n<%d){r=(%s)(((uint64_t)a<<n)|((uint64_t)b>>(%d-n)));cf=(uint8_t)(((uint64_t)a>>(%d-n))&1);of=((a^r)>>%d)&1;af=0;%s}" % (W + 1, T, W, W, W - 1, ZSP % S))
        else:
            L.append("if(n&&n<%d){r=(%s)(((uint64_t)a>>n)|((uint64_t)b<<(%d-n)));cf=(uint8_t)(((uint64_t)a>>(n-1))&1);of=((a^r)>>%d)&1;af=0;%s}" % (W + 1, T, W, W - 1, ZSP % S))
        L.append(dwr("r"))
        return L

    i_shld = i_shrd = dshift

    def i_mul(self, mn, o):
        sz = o[0].size
        s = self.rd(o[0])
        if sz == 1:
            return ["uint16_t r=(uint16_t)((uint8_t)c->r[0]*%s);c->r[0]=(c->r[0]&~0xFFFFull)|r;cf=of=(r>>8)!=0;" % s]
        if sz == 2:
            return ["uint32_t r=(uint32_t)(uint16_t)c->r[0]*%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)r;c->r[2]=(c->r[2]&~0xFFFFull)|(r>>16);cf=of=(r>>16)!=0;" % s]
        if sz == 4:
            return ["uint64_t r=(uint64_t)(uint32_t)c->r[0]*%s;c->r[0]=(uint32_t)r;c->r[2]=r>>32;cf=of=(r>>32)!=0;" % s]
        return ["unsigned __int128 r=(unsigned __int128)c->r[0]*%s;c->r[0]=(uint64_t)r;c->r[2]=(uint64_t)(r>>64);cf=of=c->r[2]!=0;" % s]

    def i_imul(self, mn, o):
        if len(o) == 1:
            sz = o[0].size
            s = self.rd(o[0])
            if sz == 1:
                return ["int16_t r=(int16_t)((int8_t)c->r[0]*(int8_t)%s);c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)r;cf=of=r!=(int8_t)r;" % s]
            if sz == 2:
                return ["int32_t r=(int32_t)(int16_t)c->r[0]*(int16_t)%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)r;c->r[2]=(c->r[2]&~0xFFFFull)|(uint16_t)(r>>16);cf=of=r!=(int16_t)r;" % s]
            if sz == 4:
                return ["int64_t r=(int64_t)(int32_t)c->r[0]*(int32_t)%s;c->r[0]=(uint32_t)r;c->r[2]=(uint32_t)(r>>32);cf=of=r!=(int32_t)r;" % s]
            return ["__int128 r=(__int128)(int64_t)c->r[0]*(int64_t)%s;c->r[0]=(uint64_t)r;c->r[2]=(uint64_t)(r>>64);cf=of=r!=(int64_t)r;" % s]
        sz = o[0].size
        a = self.rd(o[1], sz)
        b = self.rd(o[2], sz) if len(o) == 3 else self.rd(o[0])
        if len(o) == 2:
            a, b = b, a
        S = ST[sz]
        wide = {2: "int32_t", 4: "int64_t", 8: "__int128"}[sz]
        return ["%s r=(%s)(%s)%s*(%s)%s;cf=of=r!=(%s)r;" % (wide, wide, S, a, S, b, S), self.wr(o[0], "(%s)r" % UT[sz])]

    def i_div(self, mn, o):
        sz = o[0].size
        s = self.rd(o[0])
        self.flags.add("div")
        tr = "rt_trap(c,%#xull,TRAP_DIV)" % self.I.address
        if sz == 1:
            return ["uint16_t n=(uint16_t)c->r[0];uint8_t d=%s;if(!d)%s;uint16_t q=n/d;if(q>0xFF)%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint8_t)q|((uint16_t)(n%%d)<<8);" % (s, tr, tr)]
        if sz == 2:
            return ["uint32_t n=((uint32_t)(uint16_t)c->r[2]<<16)|(uint16_t)c->r[0];uint16_t d=%s;if(!d)%s;uint32_t q=n/d;if(q>0xFFFF)%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)q;c->r[2]=(c->r[2]&~0xFFFFull)|(uint16_t)(n%%d);" % (s, tr, tr)]
        if sz == 4:
            return ["uint64_t n=((uint64_t)(uint32_t)c->r[2]<<32)|(uint32_t)c->r[0];uint32_t d=%s;if(!d)%s;uint64_t q=n/d;if(q>0xFFFFFFFFull)%s;c->r[0]=(uint32_t)q;c->r[2]=(uint32_t)(n%%d);" % (s, tr, tr)]
        return ["uint64_t d=%s;if(!d)%s;if(c->r[2]==0){uint64_t n=c->r[0];c->r[0]=n/d;c->r[2]=n%%d;}else{unsigned __int128 n=((unsigned __int128)c->r[2]<<64)|c->r[0];if(c->r[2]>=d)%s;c->r[0]=(uint64_t)(n/d);c->r[2]=(uint64_t)(n%%d);}" % (s, tr, tr)]

    def i_idiv(self, mn, o):
        sz = o[0].size
        s = self.rd(o[0])
        self.flags.add("div")
        tr = "rt_trap(c,%#xull,TRAP_DIV)" % self.I.address
        if sz == 1:
            return ["int16_t n=(int16_t)c->r[0];int8_t d=(int8_t)%s;if(!d)%s;int16_t q=n/d;if(q!=(int8_t)q)%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint8_t)q|((uint16_t)(uint8_t)(n%%d)<<8);" % (s, tr, tr)]
        if sz == 2:
            return ["int32_t n=(int32_t)(((uint32_t)(uint16_t)c->r[2]<<16)|(uint16_t)c->r[0]);int16_t d=(int16_t)%s;if(!d)%s;if(d==-1&&n==INT32_MIN)%s;int32_t q=n/d;if(q!=(int16_t)q)%s;c->r[0]=(c->r[0]&~0xFFFFull)|(uint16_t)q;c->r[2]=(c->r[2]&~0xFFFFull)|(uint16_t)(n%%d);" % (s, tr, tr, tr)]
        if sz == 4:
            return ["int64_t n=(int64_t)(((uint64_t)(uint32_t)c->r[2]<<32)|(uint32_t)c->r[0]);int32_t d=(int32_t)%s;if(!d)%s;if(d==-1&&n==INT64_MIN)%s;int64_t q=n/d;if(q!=(int32_t)q)%s;c->r[0]=(uint32_t)q;c->r[2]=(uint32_t)(n%%d);" % (s, tr, tr, tr)]
        return ["int64_t d=(int64_t)%s;if(!d)%s;__int128 n=(__int128)(((unsigned __int128)c->r[2]<<64)|c->r[0]);__int128 q=n/d;if(q!=(int64_t)q)%s;c->r[0]=(uint64_t)q;c->r[2]=(uint64_t)(n%%d);" % (s, tr, tr)]

    def bittest(self, mn, o):
        sz = o[0].size
        W = 8 * sz
        T = UT[sz]
        L = []
        if o[0].type == X86_OP_MEM:
            if o[0].mem.base == X86_REG_RIP and mn != "bt":
                self.flags.add("ripwrite")
            if o[1].type == X86_OP_REG:
                L.append("%s i=(%s)%s;uint64_t ea=%s+(uint64_t)((int64_t)i>>%d)*%d;unsigned n=(unsigned)i&%d;" % (
                    ST[sz], ST[sz], self.rd(o[1]), self.ea(o[0]), {16: 4, 32: 5, 64: 6}[W], sz, W - 1))
            else:
                L.append("uint64_t ea=%s;unsigned n=%d;" % (self.ea(o[0]), o[1].imm & (W - 1)))
            L.append("%s a=LD%d(ea);cf=(a>>n)&1;" % (T, W))
            w = lambda v: "ST%d(ea,%s);" % (W, v)  # noqa: E731
        else:
            L.append("unsigned n=(unsigned)(%s)&%d;%s a=%s;cf=(a>>n)&1;" % (self.rd(o[1], 1 if o[1].type == X86_OP_IMM else None), W - 1, T, self.rd(o[0])))
            w = lambda v: self.wr(o[0], v)  # noqa: E731
        one = "((%s)1<<n)" % T
        if mn == "bts":
            L.append(w("a|%s" % one))
        elif mn == "btr":
            L.append(w("a&~%s" % one))
        elif mn == "btc":
            L.append(w("a^%s" % one))
        return L

    i_bt = i_bts = i_btr = i_btc = bittest

    def i_bsf(self, mn, o):
        sz = o[0].size
        f = "__builtin_ctzll((uint64_t)a)"
        return ["%s a=%s;if(a==0){zf=1;}else{zf=0;%s}" % (UT[sz], self.rd(o[1], sz), self.wr(o[0], f))]

    def i_bsr(self, mn, o):
        sz = o[0].size
        f = "(63-__builtin_clzll((uint64_t)a))"
        return ["%s a=%s;if(a==0){zf=1;}else{zf=0;%s}" % (UT[sz], self.rd(o[1], sz), self.wr(o[0], f))]

    def i_tzcnt(self, mn, o):
        sz = o[0].size
        W = 8 * sz
        return ["%s a=%s;%s r=a?(%s)__builtin_ctzll((uint64_t)a):%d;cf=(a==0);zf=(r==0);" % (UT[sz], self.rd(o[1], sz), UT[sz], UT[sz], W), self.wr(o[0], "r")]

    def i_lzcnt(self, mn, o):
        sz = o[0].size
        W = 8 * sz
        return ["%s a=%s;%s r=a?(%s)(__builtin_clzll((uint64_t)a)-%d):%d;cf=(a==0);zf=(r==0);" % (UT[sz], self.rd(o[1], sz), UT[sz], UT[sz], 64 - W, W), self.wr(o[0], "r")]

    def i_popcnt(self, mn, o):
        sz = o[0].size
        return ["%s a=%s;cf=0;of=0;sf=0;af=0;pf=0;zf=(a==0);" % (UT[sz], self.rd(o[1], sz)), self.wr(o[0], "__builtin_popcountll((uint64_t)a)")]

    def i_cmpxchg(self, mn, o):
        sz = o[0].size
        T, S = UT[sz], ST[sz]
        acc = (0, sz, False)
        src = self.rd(o[1])
        flags = "cf=a<b;of=(%s)((a^b)&(a^r))<0;af=((a^b^r)>>4)&1;%s" % (S, ZSP % S)
        if o[0].type == X86_OP_MEM:
            return ["uint64_t ea=%s;%s a=%s,e=a;" % (self.ea(o[0]), T, self.reg_rd(acc)),
                    "int ok=__atomic_compare_exchange_n((%s*)ea,&e,%s,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);" % (AT[sz], src),
                    "%s b=e;%s r=a-b;%s" % (T, T, flags),
                    "if(!ok){%s}" % self.reg_wr(acc, "e")]
        return ["%s a=%s,b=%s;%s r=a-b;%s" % (T, self.reg_rd(acc), self.rd(o[0]), T, flags),
                "if(zf){%s}else{%s}" % (self.wr(o[0], src), self.reg_wr(acc, "b"))]

    def i_xadd(self, mn, o):
        sz = o[0].size
        T, S = UT[sz], ST[sz]
        flags = "cf=r<a;of=(%s)((a^r)&(b^r))<0;af=((a^b^r)>>4)&1;%s" % (S, ZSP % S)
        if o[0].type == X86_OP_MEM:
            return ["uint64_t ea=%s;%s b=%s;%s a=__atomic_fetch_add((%s*)ea,b,__ATOMIC_SEQ_CST);%s r=a+b;%s" % (self.ea(o[0]), T, self.rd(o[1]), T, AT[sz], T, flags),
                    self.wr(o[1], "a")]
        return ["%s a=%s,b=%s;%s r=a+b;%s" % (T, self.rd(o[0]), self.rd(o[1]), T, flags), self.wr(o[1], "a"), self.wr(o[0], "r")]

    # ---- flags
    def i_clc(self, mn, o):
        return ["cf=0;"]

    def i_stc(self, mn, o):
        return ["cf=1;"]

    def i_cmc(self, mn, o):
        return ["cf=!cf;"]

    def i_cld(self, mn, o):
        return ["c->df=0;"]

    def i_std(self, mn, o):
        return ["c->df=1;"]

    def i_lahf(self, mn, o):
        return ["c->r[0]=(c->r[0]&~0xFF00ull)|((FLAGS_PACK()&0xD7)|2)<<8;"]

    def i_sahf(self, mn, o):
        return ["uint64_t v=(c->r[0]>>8)&0xFF;cf=v&1;pf=(v>>2)&1;af=(v>>4)&1;zf=(v>>6)&1;sf=(v>>7)&1;"]

    def i_pushfq(self, mn, o):
        return ["c->r[4]-=8;STK64(c->r[4],FLAGS_PACK());"]

    def i_popfq(self, mn, o):
        return ["FLAGS_UNPACK(LDK64(c->r[4]));c->r[4]+=8;"]

    # ---- string instructions
    def string(self, mn, o):
        kind = mn[:4]
        sz = {"b": 1, "w": 2, "d": 4, "q": 8}[mn[4]]
        W = 8 * sz
        T, S = UT[sz], ST[sz]
        acc = self.reg_rd((0, sz, False))
        self.flags.add("string")
        step = "int64_t d=c->df?-%d:%d;" % (sz, sz)
        cmpf = "%s r=a-b;cf=a<b;of=(%s)((a^b)&(a^r))<0;af=((a^b^r)>>4)&1;%s" % (T, S, ZSP % S)
        if kind == "movs":
            body = "ST%d(c->r[7],LD%d(c->r[6]));c->r[6]+=d;c->r[7]+=d;" % (W, W)
        elif kind == "stos":
            body = "ST%d(c->r[7],%s);c->r[7]+=d;" % (W, acc)
        elif kind == "lods":
            body = self.reg_wr((0, sz, False), "LD%d(c->r[6])" % W) + "c->r[6]+=d;"
        elif kind == "scas":
            body = "%s a=%s,b=LD%d(c->r[7]);%sc->r[7]+=d;" % (T, acc, W, cmpf)
        elif kind == "cmps":
            body = "%s a=LD%d(c->r[6]),b=LD%d(c->r[7]);%sc->r[6]+=d;c->r[7]+=d;" % (T, W, W, cmpf)
        else:
            raise Unsupported(mn)
        if not self.rep:
            return [step, "{%s}" % body]
        self.flags.add("rep")
        if kind in ("scas", "cmps"):
            stop = "if(%szf)break;" % ("!" if self.rep == "e" else "")
            return [step, "while(c->r[1]){c->r[1]--;{%s}%s}" % (body, stop)]
        if kind in ("movs", "stos"):
            # one REP MOVS / REP STOS: plain accesses, then one barrier when it ends (see rt.h)
            body = body.replace("ST%d(" % W, "STS%d(" % W).replace("LD%d(" % W, "LDS%d(" % W)
            return [step, "while(c->r[1]){%sc->r[1]--;}RT_STR_END();" % body]
        return [step, "while(c->r[1]){%sc->r[1]--;}" % body]

    i_movsb = i_movsw = i_movsq = i_stosb = i_stosw = i_stosd = i_stosq = string
    i_lodsb = i_lodsw = i_lodsd = i_lodsq = i_scasb = i_scasw = i_scasd = i_scasq = string
    i_cmpsb = i_cmpsw = i_cmpsq = string

    # ---- control flow
    def i_call(self, mn, o):
        I = self.I
        ret = I.address + I.size
        push = "c->r[4]-=8;STK64(c->r[4],%#xull);" % ret
        if o[0].type == X86_OP_IMM:
            t = o[0].imm & M64
            if t == ret:
                return [push]                      # call $+5 : just pushes the address
            if not self.pe.is_code(t):
                raise Unsupported("call outside code")
            self.add_entry(t)
            self.flags.add("call")
            return [push + "f_%x(c);" % t]
        if o[0].type == X86_OP_MEM and o[0].mem.base == X86_REG_RIP and o[0].mem.index == 0:
            slot = (I.address + I.size + o[0].mem.disp) & M64
            idx = self.pe.iat.get(slot)
            if idx is not None:
                self.flags.add("import")
                self.imports_used.add(idx)
                return [push + "rt_import_call(c,%d);" % (idx + self.imp_off)]
        self.flags.add("icall")
        return ["uint64_t t=%s;" % self.rd(o[0], 8), push + "RT_ICALL(c,t);"]

    def i_ret(self, mn, o):
        self.falls = False
        n = 8 + (o[0].imm if o else 0)
        return ["c->r[4]+=%d;return;" % n]

    i_retf = None

    def branch(self, t):
        """C statement transferring control to guest address t (local goto or tail call)."""
        if t in self.entries and t != self.fn_entry:
            self.flags.add("tailcall")
            return "{f_%x(c);return;}" % t
        if not self.pe.is_code(t):
            return "rt_bad_jump(c,%#xull,%#xull);" % (self.I.address, t)
        self.targets.append(t)
        return "goto L_%x;" % t

    def i_jmp(self, mn, o):
        I = self.I
        self.falls = False
        if o[0].type == X86_OP_IMM:
            return [self.branch(o[0].imm & M64)]
        if o[0].type == X86_OP_MEM and o[0].mem.base == X86_REG_RIP and o[0].mem.index == 0:
            slot = (I.address + I.size + o[0].mem.disp) & M64
            idx = self.pe.iat.get(slot)
            if idx is not None:
                self.flags.add("import")
                self.imports_used.add(idx)
                return ["rt_import_call(c,%d);return;" % (idx + self.imp_off)]
        table = self.jump_table(I, o[0])
        val = self.rd(o[0], 8)
        if table:
            self.n_tables += 1
            cases = []
            for t in sorted(set(table)):
                self.targets.append(t)
                cases.append("case %#xull:goto L_%x;" % (t, t))
            return ["uint64_t t=%s;" % val, "switch(t){%sdefault:rt_bad_jump(c,%#xull,t);}" % ("".join(cases), I.address)]
        # Not a recognised table: decided when the program runs. The function gets one
        # dispatch block (see lift_function) that jumps to any instruction of this function
        # and otherwise treats the target as another function (a tail call).
        self.flags.add("ijmp")
        self.n_ijmp_unresolved += 1
        return ["ijt=%s;" % val, "goto L_ij;"]

    def i_jcc(self, mn, o):
        return ["if(%s)%s" % (CC[mn[1:]], self.branch(o[0].imm & M64))]

    def i_jrcxz(self, mn, o):
        return ["if(c->r[1]==0)%s" % self.branch(o[0].imm & M64)]

    def i_jecxz(self, mn, o):
        return ["if((uint32_t)c->r[1]==0)%s" % self.branch(o[0].imm & M64)]

    def i_loop(self, mn, o):
        cond = {"loop": "", "loope": "&&zf", "loopne": "&&!zf"}[mn]
        return ["c->r[1]--;if(c->r[1]!=0%s)%s" % (cond, self.branch(o[0].imm & M64))]

    i_loope = i_loopne = i_loop

    def i_int3(self, mn, o):
        self.falls = False
        self.flags.add("trap")
        return ["rt_trap(c,%#xull,TRAP_INT3);" % self.I.address]

    def i_ud2(self, mn, o):
        self.falls = False
        self.flags.add("trap")
        return ["rt_trap(c,%#xull,TRAP_UD);" % self.I.address]

    def i_hlt(self, mn, o):
        self.falls = False
        self.flags.add("trap")
        return ["rt_trap(c,%#xull,TRAP_HLT);" % self.I.address]

    def i_int(self, mn, o):
        self.falls = False
        self.flags.add("trap")
        return ["rt_trap(c,%#xull,TRAP_INT);" % self.I.address]

    def i_cpuid(self, mn, o):
        self.flags.add("cpu")
        return ["rt_cpuid(c);"]

    def i_rdtsc(self, mn, o):
        self.flags.add("cpu")
        return ["uint64_t t=rt_rdtsc();c->r[0]=(uint32_t)t;c->r[2]=t>>32;"]

    def i_xgetbv(self, mn, o):
        self.flags.add("cpu")
        return ["c->r[0]=3;c->r[2]=0;"]

    # ---- SSE
    def x_bin(self, mn, o):
        if mn in APPROX:
            self.flags.add("approx")
        d = self.xmm(o[0])
        return ["c->x[%d]=%s(c->x[%d],%s);" % (d, PACKED_BIN[mn], d, self.x128(o[1]))]

    def x_conv(self, mn, o):
        return ["c->x[%d]=x_%s(%s);" % (self.xmm(o[0]), mn, self.x128(o[1]))]

    def x_imm1(self, mn, o):
        return ["c->x[%d]=%s(%s,%d);" % (self.xmm(o[0]), PACKED_IMM1[mn], self.x128(o[1]), o[2].imm & 0xFF)]

    def x_imm2(self, mn, o):
        d = self.xmm(o[0])
        imm = o[2].imm & 0xFF
        if mn in ("cmpps", "cmppd"):
            imm &= self.cmpmask
        return ["c->x[%d]=%s(c->x[%d],%s,%d);" % (d, PACKED_IMM2[mn], d, self.x128(o[1]), imm)]

    def x_shift(self, mn, o):
        d = self.xmm(o[0])
        n = "%dull" % (o[1].imm & 0xFF) if o[1].type == X86_OP_IMM else "(%s).q[0]" % self.x128(o[1])
        return ["c->x[%d]=x_%s(c->x[%d],%s);" % (d, mn, d, n)]

    def i_pslldq(self, mn, o):
        d = self.xmm(o[0])
        return ["c->x[%d]=x_%s(c->x[%d],%d);" % (d, mn, d, o[1].imm & 0xFF)]

    i_psrldq = i_pslldq

    def x_sbin(self, mn, o):
        fld, ld, fn, ty = SCALAR_BIN[mn]
        d = self.xmm(o[0])
        return ["%s b=%s;c->x[%d].%s[0]=%s(c->x[%d].%s[0],b);" % (ty, self.xscalar(o[1], fld, ld), d, fld, fn, d, fld)]

    def x_sun(self, mn, o):
        if mn in APPROX:
            self.flags.add("approx")
        fld, ld, fn = SCALAR_UN[mn]
        return ["c->x[%d].%s[0]=%s(%s);" % (self.xmm(o[0]), fld, fn, self.xscalar(o[1], fld, ld))]

    def cmp_scalar(self, o, kind, pred):
        d = self.xmm(o[0])
        if kind == "ss":
            return ["float b=%s;c->x[%d].d[0]=f32_cmp(c->x[%d].f[0],b,%d)?0xFFFFFFFFu:0;" % (self.xscalar(o[1], "f", "LDF32"), d, d, pred)]
        return ["double b=%s;c->x[%d].q[0]=f64_cmp(c->x[%d].pd[0],b,%d)?~0ull:0;" % (self.xscalar(o[1], "pd", "LDF64"), d, d, pred)]

    def x_cmpalias(self, mn, o):
        kind, pred = mn[-2:], CMP_PRED_VEX.index(mn[3:-2])
        if kind in ("ss", "sd"):
            return self.cmp_scalar(o, kind, pred)
        d = self.xmm(o[0])
        return ["c->x[%d]=x_cmp%s(c->x[%d],%s,%d);" % (d, kind, d, self.x128(o[1]), pred)]

    def i_cmpss(self, mn, o):
        return self.cmp_scalar(o, "ss", o[2].imm & self.cmpmask)

    def i_cmpsd(self, mn, o):
        if not self.is_xmm(o[0]):
            return self.string(mn, o)
        return self.cmp_scalar(o, "sd", o[2].imm & self.cmpmask)

    def movfull(self, mn, o):
        if self.is_xmm(o[0]):
            return ["c->x[%d]=%s;" % (self.xmm(o[0]), self.x128(o[1]))]
        if o[0].type != X86_OP_MEM:
            raise Unsupported(mn)
        return ["STX(%s,c->x[%d]);" % (self.ea(o[0]), self.xmm(o[1]))]

    i_movaps = i_movups = i_movapd = i_movupd = i_movdqa = i_movdqu = i_lddqu = movfull
    i_movntdq = i_movntps = i_movntpd = movfull

    def i_movss(self, mn, o):
        if self.is_xmm(o[0]):
            d = self.xmm(o[0])
            if self.is_xmm(o[1]):
                return ["c->x[%d].d[0]=c->x[%d].d[0];" % (d, self.xmm(o[1]))]
            return ["c->x[%d]=(XMM){.d={LDX32(%s),0,0,0}};" % (d, self.ea(o[1]))]
        return ["STX32(%s,c->x[%d].d[0]);" % (self.ea(o[0]), self.xmm(o[1]))]

    def i_movsd(self, mn, o):
        if not (self.is_xmm(o[0]) or self.is_xmm(o[1])):
            return self.string(mn, o)
        if self.is_xmm(o[0]):
            d = self.xmm(o[0])
            if self.is_xmm(o[1]):
                return ["c->x[%d].q[0]=c->x[%d].q[0];" % (d, self.xmm(o[1]))]
            return ["c->x[%d]=(XMM){.q={LDX64(%s),0}};" % (d, self.ea(o[1]))]
        return ["STX64(%s,c->x[%d].q[0]);" % (self.ea(o[0]), self.xmm(o[1]))]

    def i_movd(self, mn, o):
        if self.is_xmm(o[0]):
            return ["c->x[%d]=(XMM){.d={%s,0,0,0}};" % (self.xmm(o[0]), self.rd(o[1], 4))]
        return [self.wr(o[0], "c->x[%d].d[0]" % self.xmm(o[1]))]

    def i_movq(self, mn, o):
        if self.is_xmm(o[0]):
            src = "c->x[%d].q[0]" % self.xmm(o[1]) if self.is_xmm(o[1]) else self.rd(o[1], 8)
            return ["c->x[%d]=(XMM){.q={%s,0}};" % (self.xmm(o[0]), src)]
        return [self.wr(o[0], "c->x[%d].q[0]" % self.xmm(o[1]))]

    def movhalf(self, mn, o):
        h = 0 if mn[3] == "l" else 1
        if self.is_xmm(o[0]):
            if o[1].type != X86_OP_MEM:
                raise Unsupported(mn)
            return ["c->x[%d].q[%d]=LDX64(%s);" % (self.xmm(o[0]), h, self.ea(o[1]))]
        return ["STX64(%s,c->x[%d].q[%d]);" % (self.ea(o[0]), self.xmm(o[1]), h)]

    i_movlps = i_movlpd = i_movhps = i_movhpd = movhalf

    def i_movlhps(self, mn, o):
        return ["c->x[%d].q[1]=c->x[%d].q[0];" % (self.xmm(o[0]), self.xmm(o[1]))]

    def i_movhlps(self, mn, o):
        return ["c->x[%d].q[0]=c->x[%d].q[1];" % (self.xmm(o[0]), self.xmm(o[1]))]

    def i_movddup(self, mn, o):
        return ["uint64_t v=(%s).q[0];c->x[%d].q[0]=v;c->x[%d].q[1]=v;" % (self.x128(o[1]), self.xmm(o[0]), self.xmm(o[0]))]

    def movmsk(self, mn, o):
        return [self.wr(o[0], "x_%s(c->x[%d])" % (mn, self.xmm(o[1])))]

    i_movmskps = i_movmskpd = i_pmovmskb = movmsk

    def comi(self, mn, o):
        if mn.endswith("ss"):
            return ["FCOMI(c->x[%d].f[0],%s);" % (self.xmm(o[0]), self.xscalar(o[1], "f", "LDF32"))]
        return ["FCOMI(c->x[%d].pd[0],%s);" % (self.xmm(o[0]), self.xscalar(o[1], "pd", "LDF64"))]

    i_comiss = i_ucomiss = i_comisd = i_ucomisd = comi

    def i_cvtsi2ss(self, mn, o):
        sz = o[1].size
        return ["c->x[%d].f[0]=(float)(%s)%s;" % (self.xmm(o[0]), ST[sz], self.rd(o[1]))]

    def i_cvtsi2sd(self, mn, o):
        sz = o[1].size
        return ["c->x[%d].pd[0]=(double)(%s)%s;" % (self.xmm(o[0]), ST[sz], self.rd(o[1]))]

    def cvt2si(self, mn, o):
        sz = o[0].size
        src = self.xscalar(o[1], "f", "LDF32") if "ss" in mn else self.xscalar(o[1], "pd", "LDF64")
        fn = "%s_to_i%d_%s" % ("f32" if "ss" in mn else "f64", 8 * sz, "trunc" if mn.startswith("cvtt") else "rne")
        return [self.wr(o[0], "(%s)%s(%s)" % (UT[sz], fn, src))]

    i_cvttss2si = i_cvttsd2si = i_cvtss2si = i_cvtsd2si = cvt2si

    def i_cvtss2sd(self, mn, o):
        return ["c->x[%d].pd[0]=f32_to_f64(%s);" % (self.xmm(o[0]), self.xscalar(o[1], "f", "LDF32"))]

    def i_cvtsd2ss(self, mn, o):
        return ["c->x[%d].f[0]=f64_to_f32(%s);" % (self.xmm(o[0]), self.xscalar(o[1], "pd", "LDF64"))]

    def i_pextrw(self, mn, o):
        return [self.wr(o[0], "(uint32_t)c->x[%d].w[%d]" % (self.xmm(o[1]), o[2].imm & 7))]

    def i_pinsrw(self, mn, o):
        return ["c->x[%d].w[%d]=(uint16_t)%s;" % (self.xmm(o[0]), o[2].imm & 7, self.rd(o[1], 2))]

    def i_pextrd(self, mn, o):
        return [self.wr(o[0], "c->x[%d].d[%d]" % (self.xmm(o[1]), o[2].imm & 3))]

    def i_pextrq(self, mn, o):
        return [self.wr(o[0], "c->x[%d].q[%d]" % (self.xmm(o[1]), o[2].imm & 1))]

    def i_pextrb(self, mn, o):
        return [self.wr(o[0], "(uint32_t)c->x[%d].b[%d]" % (self.xmm(o[1]), o[2].imm & 15))]

    def i_pinsrd(self, mn, o):
        return ["c->x[%d].d[%d]=%s;" % (self.xmm(o[0]), o[2].imm & 3, self.rd(o[1], 4))]

    def i_pinsrq(self, mn, o):
        return ["c->x[%d].q[%d]=%s;" % (self.xmm(o[0]), o[2].imm & 1, self.rd(o[1], 8))]

    def i_pinsrb(self, mn, o):
        return ["c->x[%d].b[%d]=(uint8_t)%s;" % (self.xmm(o[0]), o[2].imm & 15, self.rd(o[1], 1))]

    # ---- x87 (a stack of doubles; see rt.h)
    def st_index(self, op):
        if op.type != X86_OP_REG:
            raise Unsupported("x87 register expected")
        name = self.md.reg_name(op.reg)
        if name == "st":
            return 0
        if name.startswith("st(") and name.endswith(")"):
            return int(name[3:-1])
        if name.startswith("st") and name[2:].isdigit():
            return int(name[2:])
        raise Unsupported("x87 register %s" % name)

    def i_fld(self, mn, o):
        if o[0].type == X86_OP_MEM:
            ea = self.ea(o[0])
            if o[0].size == 4:
                return ["rt_fpush(c,(double)LDF32(%s));" % ea]
            if o[0].size == 8:
                return ["rt_fpush(c,LDF64(%s));" % ea]
            if o[0].size == 10:
                return ["rt_fpush(c,rt_f80_load(%s));" % ea]
            raise Unsupported("fld size")
        return ["{double t_=RT_ST(c,%d);rt_fpush(c,t_);}" % self.st_index(o[0])]

    def i_fst(self, mn, o):
        pop = ["rt_fpop(c);"] if mn == "fstp" else []
        if o[0].type == X86_OP_MEM:
            if o[0].mem.base == X86_REG_RIP:
                self.flags.add("ripwrite")
            ea = self.ea(o[0])
            if o[0].size == 4:
                return ["ST32(%s,f2u(f64_to_f32(RT_ST(c,0))));" % ea] + pop
            if o[0].size == 8:
                return ["ST64(%s,d2u(RT_ST(c,0)));" % ea] + pop
            if o[0].size == 10 and pop:
                return ["rt_f80_store(%s,RT_ST(c,0));" % ea] + pop
            raise Unsupported("fst size")
        return ["RT_ST(c,%d)=RT_ST(c,0);" % self.st_index(o[0])] + pop

    i_fstp = i_fst

    def i_fild(self, mn, o):
        if o[0].type != X86_OP_MEM or o[0].size not in (2, 4, 8):
            raise Unsupported("fild operand")
        n = 8 * o[0].size
        return ["rt_fpush(c,(double)(int%d_t)LD%d(%s));" % (n, n, self.ea(o[0]))]

    def i_fist(self, mn, o):
        if o[0].type != X86_OP_MEM or o[0].size not in (2, 4, 8):
            raise Unsupported("fist operand")
        if o[0].mem.base == X86_REG_RIP:
            self.flags.add("ripwrite")
        n = 8 * o[0].size
        v = "__builtin_trunc(RT_ST(c,0))" if mn == "fisttp" else "rt_fround(c,RT_ST(c,0))"
        return ["ST%d(%s,(uint%d_t)rt_f2i(%s,%d));" % (n, self.ea(o[0]), n, v, n)] + (["rt_fpop(c);"] if mn != "fist" else [])

    i_fistp = i_fist
    i_fisttp = i_fist

    def i_ffree(self, mn, o):
        self.st_index(o[0])
        return []                                    # the register is only marked empty; nothing reads the tags

    def i_fnclex(self, mn, o):
        return ["c->fsw&=0x7F00;"]

    def i_fninit(self, mn, o):
        return ["c->fcw=0x037F;c->fsw=0;c->ftop=0;"]

    def i_fnstcw(self, mn, o):
        return ["ST16(%s,c->fcw);" % self.ea(o[0])]

    def i_fldcw(self, mn, o):
        return ["c->fcw=LD16(%s);" % self.ea(o[0])]

    def i_fnstsw(self, mn, o):
        if o[0].type == X86_OP_MEM:
            return ["ST16(%s,rt_fsw(c));" % self.ea(o[0])]
        return [self.wr(o[0], "rt_fsw(c)")]

    def i_fldz(self, mn, o):
        return ["rt_fpush(c,0.0);"]

    def i_fld1(self, mn, o):
        return ["rt_fpush(c,1.0);"]

    def i_fxch(self, mn, o):
        i = self.st_index(o[-1]) if o else 1
        return ["{double t_=RT_ST(c,0);RT_ST(c,0)=RT_ST(c,%d);RT_ST(c,%d)=t_;}" % (i, i)]

    def i_fchs(self, mn, o):
        return ["RT_ST(c,0)=-RT_ST(c,0);"]

    def i_fabs(self, mn, o):
        return ["RT_ST(c,0)=__builtin_fabs(RT_ST(c,0));"]

    def i_fprem(self, mn, o):
        return ["rt_fprem(c,%d);" % (1 if mn == "fprem1" else 0)]

    i_fprem1 = i_fprem

    # ---- SSE4.1 widening moves and variable blends
    def widen(self, mn, o):
        need = {"bw": 8, "bd": 4, "bq": 2, "wd": 8, "wq": 4, "dq": 8}[mn[-2:]]
        if o[1].type == X86_OP_REG:
            src = "c->x[%d]" % self.xmm(o[1])
        elif o[1].type == X86_OP_MEM:
            src = "((XMM){.q={LD%d(%s),0}})" % (8 * need, self.ea(o[1]))
        else:
            raise Unsupported("widening source")
        return ["c->x[%d]=x_%s(%s);" % (self.xmm(o[0]), mn, src)]

    i_pmovzxbw = i_pmovzxbd = i_pmovzxbq = i_pmovzxwd = i_pmovzxwq = i_pmovzxdq = widen
    i_pmovsxbw = i_pmovsxbd = i_pmovsxbq = i_pmovsxwd = i_pmovsxwq = i_pmovsxdq = widen

    def blendv(self, mn, o):
        d = self.xmm(o[0])
        return ["c->x[%d]=x_%s(c->x[%d],%s,c->x[0]);" % (d, mn, d, self.x128(o[1]))]

    i_blendvpd = i_blendvps = i_pblendvb = blendv

    def i_fxsave(self, mn, o):
        return ["rt_fxsave(c,%s);" % self.ea(o[0])]

    def i_fxrstor(self, mn, o):
        return ["rt_fxrstor(c,%s);" % self.ea(o[0])]

    i_fxsave64 = i_fxsave
    i_fxrstor64 = i_fxrstor

    def i_movsldup(self, mn, o):
        d = self.xmm(o[0])
        return ["XMM v=%s;c->x[%d].d[0]=v.d[0];c->x[%d].d[1]=v.d[0];c->x[%d].d[2]=v.d[2];c->x[%d].d[3]=v.d[2];" % (self.x128(o[1]), d, d, d, d)]

    def i_movshdup(self, mn, o):
        d = self.xmm(o[0])
        return ["XMM v=%s;c->x[%d].d[0]=v.d[1];c->x[%d].d[1]=v.d[1];c->x[%d].d[2]=v.d[3];c->x[%d].d[3]=v.d[3];" % (self.x128(o[1]), d, d, d, d)]

    def i_ldmxcsr(self, mn, o):
        # reserved bits set: the processor refuses the value (general protection fault)
        return ["uint32_t v=LD32(%s);if(v&0xFFFF0000u)rt_trap(c,%#xull,TRAP_UD);rt_mxcsr_set(c,v);" % (self.ea(o[0]), self.I.address)]

    def i_stmxcsr(self, mn, o):
        return ["ST32(%s,rt_mxcsr_get(c));" % self.ea(o[0])]

    # ---------------------------------------------------------------- jump tables
    def jump_table(self, I, op):
        """Recover the targets of a compiler-generated switch jump table, or None."""
        if os.environ.get("RECOMP_NO_TABLES"):      # test switch: exercise the run-time fallback for every table
            return None
        r = self._jump_table_pattern(I, op)
        if r or op.type != X86_OP_REG:
            return r
        # Unrecognised instruction sequence (for example unoptimised code that reloads the
        # table address and sign-extends with cdqe). Try every table address the function
        # materialised: 32-bit offsets relative to the table, then absolute pointers.
        pe = self.pe
        base = pe.image_base
        lo, hi = self.fn_range(I.address)
        cands = []
        for j in reversed(self.run[-24:]):
            if j.mnemonic == "lea" and len(j.operands) == 2 and j.operands[1].mem.base == X86_REG_RIP:
                cands.append((j.address + j.size + j.operands[1].mem.disp) & M64)
        for tvs in self.fn_leas.values():
            cands.extend(sorted(tvs))
        seen = set()
        for tv in cands:
            if tv in seen or tv == base or not pe.in_image(tv):
                continue
            seen.add(tv)
            for size, conv in ((4, lambda off, tv=tv: (tv + pe.s32(off)) & M64), (8, lambda off: pe.u64(off))):
                out = []
                for i in range(512):
                    off = tv - base + size * i
                    if off < 0 or off + size > pe.size_of_image:
                        break
                    t = conv(off)
                    if not (lo <= t < hi) or not pe.is_code(t):
                        break
                    out.append(t)
                if len(out) >= 2:
                    return out
        return None

    def _jump_table_pattern(self, I, op):
        pe = self.pe
        base = pe.image_base
        lo, hi = self.fn_range(I.address)
        run = self.run[-24:]

        def bound():
            # nearest `cmp reg, imm` followed by ja/jae in the preceding instructions
            for k in range(len(run) - 1, 0, -1):
                j = run[k]
                if j.mnemonic in ("ja", "jae", "jbe", "jb") and run[k - 1].mnemonic in ("cmp", "sub"):
                    ops = run[k - 1].operands
                    if len(ops) == 2 and ops[1].type == X86_OP_IMM:
                        n = ops[1].imm & 0xFFFFFFFF
                        if n < 4096:
                            return n + 1 if j.mnemonic in ("ja", "jbe") else n
            return None

        def collect(table_va, entry_size, to_target):
            n = bound()
            limit = n if n else 512
            out = []
            for i in range(limit):
                off = table_va - base + entry_size * i
                if off < 0 or off + entry_size > pe.size_of_image:
                    break
                t = to_target(off)
                if not (lo <= t < hi) or not pe.is_code(t):
                    break
                out.append(t)
            return out or None

        if op.type == X86_OP_MEM:
            m = op.mem
            if m.index and m.scale == 8 and m.base != X86_REG_RIP:
                tv = m.disp & M64
                if not m.base and pe.in_image(tv):
                    return collect(tv, 8, lambda off: pe.u64(off))
                if m.base and 0 < m.disp < pe.size_of_image:
                    return collect(base + m.disp, 8, lambda off: pe.u64(off))
            return None
        if op.type != X86_OP_REG:
            return None
        jr = self.reg(op.reg)[0]
        # walk back: jmp R ; R = R + B  (or B + R) ; load of a 32-bit table entry
        addk = None
        for k in range(len(run) - 1, -1, -1):
            j = run[k]
            ops = j.operands
            if not ops or ops[0].type != X86_OP_REG:
                continue
            if self.reg(ops[0].reg)[0] != jr:
                continue
            if j.mnemonic == "add" and len(ops) == 2 and ops[1].type == X86_OP_REG:
                addk = (k, self.reg(ops[1].reg)[0])
            elif j.mnemonic == "mov" and len(ops) == 2 and ops[1].type == X86_OP_MEM and ops[1].mem.scale == 8 and ops[1].mem.index:
                m = ops[1].mem
                tv = m.disp & M64
                if not m.base and pe.in_image(tv):
                    return collect(tv, 8, lambda off: pe.u64(off))
            break
        if addk is None:
            return None
        k, other = addk
        for kk in range(k - 1, -1, -1):
            j = run[kk]
            ops = j.operands
            if len(ops) != 2 or ops[0].type != X86_OP_REG or ops[1].type != X86_OP_MEM:
                continue
            dreg = self.reg(ops[0].reg)[0]
            if dreg not in (jr, other):
                continue
            m = ops[1].mem
            if j.mnemonic not in ("movsxd", "mov") or not m.index or m.scale != 4 or ops[1].size != 4:
                if j.mnemonic == "lea":
                    continue
                return None
            if m.disp and 0 < m.disp < pe.size_of_image:
                # MSVC: [imagebase_reg + idx*4 + table_rva], entries are RVAs
                return collect(base + m.disp, 4, lambda off: base + pe.u32(off))
            # GCC/clang: lea Rb,[rip+T] ; movsxd R,[Rb+idx*4] ; add R,Rb  -> T + s32
            breg = self.reg(m.base)[0] if m.base else None
            for k3 in range(kk - 1, -1, -1):
                j3 = run[k3]
                o3 = j3.operands
                if j3.mnemonic == "lea" and len(o3) == 2 and o3[0].type == X86_OP_REG and self.reg(o3[0].reg)[0] == breg \
                        and o3[1].mem.base == X86_REG_RIP:
                    tv = (j3.address + j3.size + o3[1].mem.disp) & M64
                    if tv == base:
                        return None
                    return collect(tv, 4, lambda off, tv=tv: (tv + pe.s32(off)) & M64)
            # the table base was loaded earlier in the function (hoisted out of a loop)
            tvs = self.fn_leas.get(breg, ())
            if len(tvs) == 1:
                tv = next(iter(tvs))
                if tv != base:
                    return collect(tv, 4, lambda off, tv=tv: (tv + pe.s32(off)) & M64)
            return None
        return None

    def sweep_range(self, entry):
        """Address range that belongs to the function at entry: its unwind record, or up to
        the next known function for leaf functions that have none."""
        i = bisect.bisect_right(self.pdata_begin, entry) - 1
        if i >= 0:
            b = self.pdata_begin[i]
            e = self.pdata_end[b]
            if b <= entry < e:
                return b, e
        j = bisect.bisect_right(self.pdata_begin, entry)
        hi = self.pdata_begin[j] if j < len(self.pdata_begin) else entry + 0x4000
        return entry, min(hi, entry + 0x4000)

    BAD_IN_CODE = frozenset(("in", "out", "insb", "insd", "insw", "outsb", "outsd", "outsw", "hlt", "cli", "sti", "iretd", "iretq",
                             "iret", "retf", "ljmp", "lcall", "int", "into", "salc", "int1", "sysret", "sysexit", "wrmsr", "rdmsr"))

    def plausible_block(self, a, lo, hi, insns):
        """Does straight-line decoding from a look like compiler output that ends properly
        (reaches translated code or a jump/return) without leaving the function?"""
        pe = self.pe
        off = a - pe.image_base
        n = 0
        for I in self.md.disasm(pe.image[off:off + 4096], a):
            if I.address in insns:
                return n > 0
            if I.address >= hi:
                return False
            short = I.mnemonic.rpartition(" ")[2]
            if short in self.BAD_IN_CODE:
                return False
            n += 1
            if short in ("ret", "int3", "ud2"):
                return True
            if short == "jmp":
                o = I.operands[0]
                return o.type != X86_OP_IMM or pe.is_code(o.imm & M64)
            if short[0] == "j" and I.operands and I.operands[0].type == X86_OP_IMM:
                t = I.operands[0].imm & M64
                if not (lo <= t < hi):
                    return False
        return False

    # ---------------------------------------------------------------- one function
    # ---------------------------------------------------------------- registers as local variables
    # The CPU structure is memory, and the C compiler must assume that any store the program makes may land in
    # it. With the registers there, every use of a register is a load and every change a store. Here a function
    # keeps the registers it uses in local variables instead (rr0..rr15, xx0..xx15), which the compiler keeps in
    # machine registers: they are read from the structure when the function starts and after every call (a load
    # whose value is never used costs nothing: the compiler drops it), and the ones changed since are written
    # back before every call and before returning. Which ones were changed is worked out here, over the
    # function's branches. An instruction whose C text hands `c` to a helper that works on the registers itself
    # is left as it was, with everything written back before it and read again after it; a function with
    # anything this pass does not know is left wholly as it was.
    L_RE_R = re.compile(r"c->r\[(\d+)\]")
    L_RE_X = re.compile(r"c->x\[(\d+)\]")
    L_RE_LOC = re.compile(r"\b(rr|xx)(\d+)\b")
    L_RE_FN = re.compile(r"\b([A-Za-z_][A-Za-z_0-9]*)\(c\b(?!->)")
    L_RE_BAREC = re.compile(r"(?<![A-Za-z_0-9>.])c\b(?!->)")
    L_RE_GOTO = re.compile(r"goto L_([0-9a-f]+);")
    L_RE_LEFT = re.compile(r"c->[rx]\b")                 # a use of the register arrays that is not a plain c->r[3]
    L_RE_MACRO = re.compile(r"\b([A-Z][A-Z_0-9]*)\(")     # macros used by the text (listed in the report)
    L_RE_EVENT = re.compile(r"\b(f_[0-9a-f]+|rt_call|RT_ICALL|rt_import_call|rt_trap|rt_unsupported|rt_bad_jump)\(c\b|\breturn;")
    L_CALLS = ("rt_call", "RT_ICALL", "rt_import_call")
    L_NORET = ("rt_trap", "rt_unsupported", "rt_bad_jump")
    L_QUIET = ("rt_zup", "rt_fpush", "rt_fpop", "rt_fprem", "rt_fround", "rt_fsw", "rt_mxcsr_get", "rt_mxcsr_set", "RT_ST")
    L_ASSIGN = ("+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++", "--")

    @classmethod
    def l_bit(cls, kind, n):
        return 1 << (int(n) + (16 if kind == "xx" else 0))

    @classmethod
    def l_scan(cls, t):
        """(registers named in the text, registers the text may change), as bit sets."""
        uses = defs = 0
        for m in cls.L_RE_LOC.finditer(t):
            b = cls.l_bit(m.group(1), m.group(2))
            uses |= b
            i = m.start()
            j = i - 1
            while j >= 0 and t[j] in " (":
                j -= 1
            if j >= 0 and (t[j] == "&" or t[j - 1:j + 1] in ("++", "--")):
                defs |= b                                   # address taken (or an "and": counted too), or ++x / --x
                continue
            k = m.end()
            bare_field = False
            while k < len(t):                               # the rest of the operand: .field and [index]
                if t[k] == ".":
                    k += 1
                    while k < len(t) and (t[k].isalnum() or t[k] == "_"):
                        k += 1
                    bare_field = True                       # an array field with no index is a pointer into the register
                elif t[k] == "[":
                    bare_field = False
                    depth = 0
                    while k < len(t):
                        if t[k] == "[":
                            depth += 1
                        elif t[k] == "]":
                            depth -= 1
                            if depth == 0:
                                k += 1
                                break
                        k += 1
                else:
                    break
            while k < len(t) and t[k] == " ":
                k += 1
            rest = t[k:k + 3]
            if bare_field or (rest[:1] == "=" and rest[1:2] != "=") or any(rest.startswith(op) for op in cls.L_ASSIGN):
                defs |= b
        return uses, defs

    @staticmethod
    def l_names(bits):
        return [("rr%d" % i, "c->r[%d]" % i) for i in range(16) if bits >> i & 1] + \
               [("xx%d" % i, "c->x[%d]" % i) for i in range(16) if bits >> (16 + i) & 1]

    def localize(self, entry, items):
        """items: [label or None, C text] in order. Returns the function's body lines, or None to leave it as it is."""
        n = len(items)
        mode, text, uses, defs = [0] * n, [None] * n, [0] * n, [0] * n
        for k, (_lab, t) in enumerate(items):
            fns = set(self.L_RE_FN.findall(t))
            known = {f for f in fns if f.startswith("f_") or f in self.L_CALLS or f in self.L_NORET or f in self.L_QUIET}
            t2 = self.L_RE_X.sub(r"xx\1", self.L_RE_R.sub(r"rr\1", t))
            bare = len(self.L_RE_BAREC.findall(t))
            passed = len(self.L_RE_FN.findall(t))
            self.l_macros.update(self.L_RE_MACRO.findall(t))
            if self.L_RE_LEFT.search(t2) or fns - known or bare != passed:
                # works on the registers in the structure itself: stays as it is
                if "goto " in t or "return" in t or "switch(" in t or self.L_RE_LOC.search(t):
                    return None
                mode[k] = 1
                text[k] = t
                continue
            if "ijt" in t or "L_ij" in t:
                return None
            text[k] = t2
            uses[k], defs[k] = self.l_scan(t2)
        used = 0
        for k in range(n):
            used |= uses[k]
        if not used:
            return None
        index = {lab: k for k, (lab, _t) in enumerate(items) if lab is not None}
        succ, uncond = [None] * n, [False] * n
        for k in range(n):
            t = text[k]
            sk = {k + 1} if k + 1 < n else set()
            if not mode[k]:
                for g in self.L_RE_GOTO.findall(t):
                    if int(g, 16) not in index:
                        return None
                    sk.add(index[int(g, 16)])
                # a plain call instruction: after it everything has been written back and read again
                m = self.L_RE_EVENT.search(t)
                if m and m.group(1) and m.group(1) not in self.L_NORET and not re.search(r"\b(if|while|for|switch|do)\b|\?", t[:m.start()]) \
                        and not self.l_scan(t[m.end():])[1] and "return;" not in t[m.end():] and "goto " not in t:
                    uncond[k] = True
            succ[k] = sk
        dirty_in = [0] * n
        work = list(range(n))
        while work:
            k = work.pop()
            out = 0 if (mode[k] or uncond[k]) else dirty_in[k] | defs[k]
            for j in succ[k]:
                if out & ~dirty_in[j]:
                    dirty_in[j] |= out
                    work.append(j)
        names = self.l_names(used)
        reload_expr = ",".join("%s=%s" % (loc, mem) for loc, mem in names)

        check = self.local_regs == "check"

        def flush(bits, sep):
            f = sep.join("%s=%s" % (mem, loc) for loc, mem in self.l_names(bits & used))
            if check and (used & ~bits):
                # every register not written back must already be the same in the structure
                f += (sep if f else "") + "rt_local_check(c,%#xull,%s)" % (entry, "&".join(
                    "(%s==%s)" % (loc, mem) if loc.startswith("rr") else "!memcmp(&%s,&%s,16)" % (loc, mem) for loc, mem in self.l_names(used & ~bits)))
            return f

        lines = ["#define RL_ %s" % reload_expr]
        gp = ["%s=%s" % (loc, mem) for loc, mem in names if loc.startswith("rr")]
        xm = ["%s=%s" % (loc, mem) for loc, mem in names if loc.startswith("xx")]
        decl = ("uint64_t %s;" % ",".join(gp) if gp else "") + ("XMM %s;" % ",".join(xm) if xm else "")
        body = []
        for k, (lab, _t) in enumerate(items):
            t = text[k]
            pfx = "L_%x:;" % lab if lab is not None else ""
            if mode[k]:
                f = flush(dirty_in[k], ";")
                body.append("%s{%s%s%sRL_;}" % (pfx, f + ";" if f else "", t, "" if t.rstrip().endswith((";", "}")) else ";"))
                continue
            cur = dirty_in[k] | defs[k]
            res, pos = [], 0
            while True:
                m = self.L_RE_EVENT.search(t, pos)
                if not m:
                    res.append(t[pos:])
                    break
                res.append(t[pos:m.start()])
                if m.group(1) is None:                       # return;
                    f = flush(cur, ";")
                    res.append("{%s;return;}" % f if f else "return;")
                    pos = m.end()
                    continue
                depth, e = 0, m.end() - 2                    # at the opening parenthesis of the call
                while True:
                    ch = t[e]
                    if ch == "(":
                        depth += 1
                    elif ch == ")":
                        depth -= 1
                        if depth == 0:
                            break
                    e += 1
                call = t[m.start():e + 1]
                f = flush(cur, ",")
                if m.group(1) in self.L_NORET:
                    res.append("(%s,%s)" % (f, call) if f else call)
                else:
                    res.append("(%s%s,RL_)" % (f + "," if f else "", call))
                    # everything is written back and read again here. Only when nothing can have gone round the
                    # call is the list of changed registers empty afterwards.
                    if not re.search(r"\b(if|while|for|switch|do)\b|\?", t[:m.start()]) and not self.l_scan(t[e + 1:])[1]:
                        cur = 0
                pos = e + 1
            body.append(pfx + "".join(res))
        return lines, decl, body

    def lift_function(self, entry):
        pe = self.pe
        base = pe.image_base
        img = pe.image
        self.fn_entry = entry
        self.fn_leas = {}
        self.flags = set()
        self.imports_used = set()
        insns = {}
        labels = {entry}
        work = [entry]
        n_uns = [0]

        def drain():
            while work:
                a = work.pop()
                self.run = []
                stop = False
                while not stop:
                    if a in insns:
                        break
                    if not pe.is_code(a):
                        insns[a] = (0, ["rt_bad_jump(c,%#xull,%#xull);" % (a, a)], False)
                        break
                    off = a - base
                    ndec = 0
                    for I in self.md.disasm(img[off:off + 512], a):
                        ia = I.address
                        if ia in insns:
                            stop = True
                            break
                        ndec += 1
                        o_ = ia - base
                        short = I.mnemonic.rpartition(" ")[2]
                        if short in ("lea", "mov", "push", "movabs"):
                            self.note_code_refs(I)
                        self.note_data_refs(I)
                        try:
                            lines, falls, targets = self.emit(I)
                            if self.seen[o_] == 0:
                                self.seen[o_] = 1
                                self.mnemonics[short] += 1
                        except (Unsupported, KeyError, IndexError, TypeError, AttributeError) as ex:
                            key = short if isinstance(ex, Unsupported) else short + "?"
                            if self.seen[o_] == 0:
                                self.seen[o_] = 2
                                self.unsupported[key] += 1
                                self.unsupported_shapes[self.shape(I, short)] += 1
                            n_uns[0] += 1
                            self.flags.add("unsupported")
                            lines = ['rt_unsupported(c,%#xull,"%s");' % (ia, I.mnemonic)]
                            falls = short not in ("jmp", "ret", "retf", "iretq")
                            targets = []
                        for k in range(o_, o_ + I.size):
                            self.covered[k] = 1
                        insns[ia] = (I.size, lines, falls)
                        self.run.append(I)
                        for t in targets:
                            labels.add(t)
                            if t not in insns:
                                work.append(t)
                        a = ia + I.size
                        if not falls:
                            stop = True
                            break
                    else:
                        if ndec == 0:
                            insns[a] = (1, ['rt_unsupported(c,%#xull,"(undecodable)");' % a], False)
                            self.flags.add("unsupported")
                            n_uns[0] += 1
                            if self.seen[a - base] == 0:
                                self.seen[a - base] = 2
                                self.unsupported["(undecodable)"] += 1
                            stop = True

        drain()
        if "ijmp" in self.flags:
            # Code reachable only through the unresolved jump (switch cases behind a table the
            # patterns did not recognise): translate the untranslated parts of this function.
            lo, hi = self.sweep_range(entry)
            a = lo
            while a < hi:
                if a in insns:
                    a += max(insns[a][0], 1)
                    continue
                if a != entry and a in self.entries:
                    break
                if img[a - base] in (0xCC, 0x90):
                    a += 1
                    continue
                if not self.plausible_block(a, lo, hi, insns):
                    nxt = [x for x in insns if x > a and x < hi]
                    if not nxt:
                        break
                    a = min(nxt)
                    continue
                work.append(a)
                drain()
                a += max(insns[a][0], 1) if a in insns else 1
            for a, (size, _l, _f) in insns.items():
                if size:
                    labels.add(a)
        order = sorted(insns)
        # fallthrough into an address that is not emitted next needs an explicit goto
        for i, a in enumerate(order):
            size, lines, falls = insns[a]
            if falls:
                nxt = a + size
                if i + 1 >= len(order) or order[i + 1] != nxt:
                    labels.add(nxt)
        head = ["void f_%x(CPU*c){" % entry, "uint8_t cf=0,pf=0,af=0,zf=0,sf=0,of=0;(void)cf;(void)pf;(void)af;(void)zf;(void)sf;(void)of;"]
        items = []                               # [label or None, C text], in the order they are written out
        if order[0] != entry:
            items.append([None, "goto L_%x;" % entry])
        for i, a in enumerate(order):
            size, lines, falls = insns[a]
            items.append([a if a in labels else None, "{%s}" % "".join(lines)])
            if falls:
                nxt = a + size
                if i + 1 >= len(order) or order[i + 1] != nxt:
                    if nxt in insns:
                        items.append([None, "goto L_%x;" % nxt])
                    else:
                        items.append([None, "rt_bad_jump(c,%#xull,%#xull);" % (a, nxt)])
        loc = self.localize(entry, items) if self.local_regs and "ijmp" not in self.flags else None
        if loc:
            self.n_local += 1
            out = [loc[0][0], head[0], head[1] + loc[1]] + loc[2] + ["}", "#undef RL_"]
        else:
            self.n_not_local += 1
            out = list(head)
            if "ijmp" in self.flags:
                out.append("uint64_t ijt=0;")
            out += [("L_%x:;" % lab if lab is not None else "") + t for lab, t in items]
            if "ijmp" in self.flags:
                cases = "".join("case %#xull:goto L_%x;" % (a, a) for a in order if insns[a][0])
                out.append("L_ij:;switch(ijt){%sdefault:rt_call(c,ijt);return;}" % cases)
            out.append("}")
        self.close_data_refs()
        self.fn_meta[entry] = {"n": len(order), "unsupported": n_uns[0], "flags": sorted(self.flags),
                               "imports": sorted(self.imports_used)}
        return "\n".join(out)

    # ---------------------------------------------------------------- whole image
    def lift_all(self, sink, extra_entries=True, progress=None):
        done = 0
        while True:
            while self.queue:
                e = self.queue.popleft()
                text = self.lift_function(e)
                sink(e, text)
                done += 1
                if progress and done % 5000 == 0:
                    progress(done, len(self.queue))
            if not extra_entries:
                break
            # Functions nothing called directly, reachable only through a pointer: addresses
            # taken by instructions, code addresses stored in relocated data slots (vtables,
            # callback tables) and, for images without relocations, pointer-sized data that
            # holds a code address. Repeat until no new function shows up.
            pe = self.pe
            cands = set(self.addr_taken)
            self.addr_taken = set()
            if not self.data_scanned:
                self.data_scanned = True
                for slot in pe.reloc_targets:
                    off = slot - pe.image_base
                    if 0 <= off <= pe.size_of_image - 8:
                        v = pe.u64(off)
                        if pe.is_code(v):
                            cands.add(v)
                if not pe.reloc_targets:
                    lo, hi = pe.image_base, pe.image_base + pe.size_of_image
                    img = pe.image
                    for sec in pe.sections:
                        if sec.executable:
                            continue
                        end = min(sec.va + sec.vsize, pe.size_of_image) - 7
                        for off in range(sec.va, end, 8):
                            v = int.from_bytes(img[off:off + 8], "little")
                            if lo <= v < hi and pe.is_code(v):
                                cands.add(v)
            added = 0
            for v in sorted(cands):
                o_ = v - pe.image_base
                # skip addresses in the middle of an instruction that is already translated
                if v in self.entries or (self.covered[o_] and self.seen[o_] == 0):
                    continue
                self.add_entry(v)
                added += 1
            self.n_addr_entries += added
            if not added:
                break
        return done


def sanitize(s):
    return "".join(ch if ch.isalnum() else "_" for ch in s)


def imp_symbol(dll, name):
    d = dll.upper()
    if d.endswith(".DLL"):
        d = d[:-4]
    return "imp_%s_%s" % (sanitize(d), sanitize(name))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("--out", required=True)
    ap.add_argument("--stats-only", action="store_true", help="do not write C, only the coverage report")
    ap.add_argument("--chunk", type=int, default=400, help="functions per generated C file")
    ap.add_argument("--no-reloc-entries", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--module", default="", help="name of a library (DLL) recompiled next to the program: its tables get this name")
    ap.add_argument("--module-index", type=int, default=0, help="1, 2, ... for libraries; 0 is the program")
    ap.add_argument("--regs", choices=("local", "mem", "check"), default=os.environ.get("RECOMP_REGS", "local"),
                    help="local: each function keeps the registers it uses in local variables; mem: every use goes to the CPU structure; "
                         "check: as local, and the program stops if a register that was not written back differs from the structure")
    a = ap.parse_args()
    if bool(a.module) != bool(a.module_index):
        ap.error("--module and --module-index go together")

    data = open(a.exe, "rb").read()
    pe = PE(data)
    L = Lifter(pe)
    L.imp_off = a.module_index << 16
    L.local_regs = a.regs if a.regs != "mem" else ""
    os.makedirs(a.out, exist_ok=True)
    chunks = []
    cur = {"f": None, "n": 0}

    def sink(entry, text):
        if a.stats_only:
            return
        if cur["f"] is None or cur["n"] >= a.chunk:
            if cur["f"]:
                cur["f"].close()
            name = "lift_%04d.c" % len(chunks)
            chunks.append(name)
            cur["f"] = open(os.path.join(a.out, name), "w")
            cur["f"].write('#include "rt.h"\n#include "funcs.h"\n')
            cur["n"] = 0
        cur["f"].write(text)
        cur["f"].write("\n")
        cur["n"] += 1

    def progress(done, queued):
        if not a.quiet:
            print("  lifted %d functions (%d queued)" % (done, queued), file=sys.stderr, flush=True)

    nfun = L.lift_all(sink, extra_entries=not a.no_reloc_entries, progress=progress)
    L.finish_keep()
    if cur["f"]:
        cur["f"].close()

    entries = sorted(L.entries)
    if not a.stats_only:
        with open(os.path.join(a.out, "funcs.h"), "w") as f:
            f.write("/* generated */\n#ifndef RECOMP_FUNCS_H\n#define RECOMP_FUNCS_H\n")
            f.write("void rt_import_call(CPU*c,unsigned idx);\n")
            for e in entries:
                f.write("void f_%x(CPU*c);\n" % e)
            f.write("#endif\n")
        with open(os.path.join(a.out, "table.c"), "w") as f:
            f.write('#include "rt.h"\n#include "rt_host.h"\n#include "funcs.h"\n')
            syms = []
            for dll, name, va in pe.imports:
                s = imp_symbol(dll, name)
                if s not in syms:
                    f.write("void %s(CPU*c) __attribute__((weak));\n" % s)
                syms.append(s)
            if not a.module:
                f.write("const RtFunc rt_funcs[]={\n")
                for e in entries:
                    f.write("{%#xull,f_%x},\n" % (e, e))
                f.write("};\nconst unsigned rt_nfuncs=%d;\n" % len(entries))
                f.write("const RtImport rt_imports[]={\n")
                for (dll, name, va), s in zip(pe.imports, syms):
                    f.write('{"%s","%s",%#xull,%s},\n' % (dll, name, va, s))
                f.write("{0,0,0,0}};\nconst unsigned rt_nimports=%d;\n" % len(pe.imports))
                f.write("const uint64_t rt_entry=%#xull;\nconst uint64_t rt_image_base=%#xull;\nconst uint64_t rt_image_size=%#xull;\n" % (
                    pe.entry, pe.image_base, pe.size_of_image))
                f.write("const uint64_t rt_tls_callbacks[]={%s0};\n" % "".join("%#xull," % v for v in pe.tls_callbacks))
            else:
                m = sanitize(a.module)
                f.write("static const RtFunc m_funcs[]={\n")
                for e in entries:
                    f.write("{%#xull,f_%x},\n" % (e, e))
                f.write("};\nstatic const RtImport m_imports[]={\n")
                for (dll, name, va), s in zip(pe.imports, syms):
                    f.write('{"%s","%s",%#xull,%s},\n' % (dll, name, va, s))
                f.write("{0,0,0,0}};\nstatic const RtExport m_exports[]={\n")
                for name in sorted(pe.exports):
                    f.write('{"%s",%#xull},\n' % (name, pe.exports[name]))
                f.write("{0,0}};\nstatic const uint64_t m_tls_callbacks[]={%s0};\n" % "".join("%#xull," % v for v in pe.tls_callbacks))
                f.write("extern const unsigned char pe_blob_%s[],pe_blob_%s_end[];\n" % (m, m))
                f.write('const RtModule rt_mod_%s={"%s",%d,m_funcs,%d,m_imports,%d,m_exports,%d,%#xull,%#xull,%#xull,m_tls_callbacks,pe_blob_%s,pe_blob_%s_end};\n' % (
                    m, a.module, a.module_index, len(entries), len(pe.imports), len(pe.exports), pe.entry, pe.image_base, pe.size_of_image, m, m))
        # Bytes of the original file that hold translated instructions: file offset and length of each run. The build
        # blanks them (strip_code.py), so the packaged program carries none of the original machine code.
        with open(os.path.join(a.out, "code_ranges.txt"), "w") as f:
            for sec in pe.sections:
                if not sec.executable:
                    continue
                n = min(sec.raw_size, sec.vsize) if sec.vsize else sec.raw_size
                k = 0
                cov = L.covered
                keep = L.keep
                while k < n:
                    if cov[sec.va + k] and not keep[sec.va + k]:
                        b = k
                        while k < n and cov[sec.va + k] and not keep[sec.va + k]:
                            k += 1
                        f.write("%d %d\n" % (sec.raw_off + b, k - b))
                    else:
                        k += 1
        with open(os.path.join(a.out, "tables.txt"), "w") as f:
            f.write("%d tables that the program reads from inside its code sections are kept (%d bytes)\n" % (L.n_keep_tables, sum(L.keep)))

    # coverage report
    code_bytes = sum(min(s.vsize or s.raw_size, s.raw_size or s.vsize) for s in pe.sections if s.executable)
    n_ok = sum(1 for b in L.seen if b == 1)
    n_bad = sum(1 for b in L.seen if b == 2)
    clean = sum(1 for m in L.fn_meta.values() if m["unsupported"] == 0)
    flagc = collections.Counter()
    for m in L.fn_meta.values():
        for fl in m["flags"]:
            flagc[fl] += 1
    report = {
        "file_bytes": len(data),
        "image_base": "%#x" % pe.image_base,
        "sections": [{"name": s.name, "vsize": s.vsize, "exec": s.executable, "write": s.writable} for s in pe.sections],
        "code_bytes": code_bytes,
        "code_bytes_lifted": sum(L.covered),
        "functions": nfun,
        "functions_from_unwind_table": sum(1 for b, e, ch in pe.pdata if not ch),
        "functions_from_taken_addresses": L.n_addr_entries,
        "functions_fully_translated": clean,
        "instructions": n_ok + n_bad,
        "instructions_translated": n_ok,
        "instructions_unsupported": n_bad,
        "translated_pct": round(100.0 * n_ok / max(1, n_ok + n_bad), 4),
        "unsupported_by_mnemonic": dict(L.unsupported.most_common(80)),
        "unsupported_by_shape": dict(L.unsupported_shapes.most_common(400)),
        "distinct_mnemonics_translated": len(L.mnemonics),
        "top_mnemonics": dict(L.mnemonics.most_common(40)),
        "jump_tables_recovered": L.n_tables,
        "tables_inside_code_kept": L.n_keep_tables,
        "table_bytes_inside_code_kept": sum(L.keep),
        "indirect_jumps_unresolved": L.n_ijmp_unresolved,
        "registers": a.regs,
        "functions_with_local_registers": L.n_local,
        "functions_left_on_the_structure": L.n_not_local,
        "macros_in_function_text": dict(sorted(L.l_macros.items())),
        "function_flags": dict(flagc.most_common()),
        "imports": len(pe.imports),
        "import_dlls": dict(collections.Counter(d.lower() for d, n, v in pe.imports)),
        "imports_by_dll": {d: sorted(n for d2, n, v in pe.imports if d2.lower() == d) for d in sorted(set(d.lower() for d, n, v in pe.imports))},
        "exports": len(pe.exports),
        "tls_directory": bool(pe.dirs[9][0]),
        "chunks": chunks,
    }
    json.dump(report, open(os.path.join(a.out, "report.json"), "w"), indent=1)
    meta = {"%x" % e: m for e, m in L.fn_meta.items()}
    json.dump(meta, open(os.path.join(a.out, "meta.json"), "w"))
    if not a.quiet:
        print(json.dumps({k: report[k] for k in ("functions", "functions_fully_translated", "instructions",
                                                 "instructions_translated", "translated_pct",
                                                 "jump_tables_recovered", "indirect_jumps_unresolved")}, indent=1))
        if report["unsupported_by_mnemonic"]:
            print("unsupported:", dict(list(report["unsupported_by_mnemonic"].items())[:25]))
            print("unsupported, with operands:", report["unsupported_by_shape"])
            print("functions with an unsupported instruction:", sorted("%x:%d" % (e, m["unsupported"]) for e, m in L.fn_meta.items() if m["unsupported"]))


if __name__ == "__main__":
    main()
