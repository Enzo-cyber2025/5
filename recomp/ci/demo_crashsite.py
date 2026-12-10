#!/usr/bin/env python3
"""After a crash of the recompiled program: show the original instructions of the function
that faulted and the call sites on the program's stack, so the cause can be found from the
CI report alone. Prints a short listing only (a crash excerpt, not the program).

usage: demo_crashsite.py program.exe run.err [max-instructions]"""
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "lifter"))
import capstone
from pe import PE

def main():
    exe, log = sys.argv[1], sys.argv[2]
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 60
    text = open(log, errors="replace").read()
    mark = None
    m = re.search(r"in translated function (0x[0-9a-f]+)", text)
    if m:
        func = int(m.group(1), 16)
    else:
        m = re.search(r"not a known function: (0x[0-9a-f]+)", text) or re.search(r"rt_bad_jump\D+(0x[0-9a-f]+)", text)
        stack = [int(x, 16) for x in re.findall(r"^\[stack\] (0x[0-9a-f]+)", text, re.M)]
        if not stack:
            return
        func = stack[0]
        if m:
            mark = int(m.group(1), 16)
            near = [f for f in stack if f <= mark < f + 0x8000]
            if near:
                func = near[0]
    pe = PE(open(exe, "rb").read())
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    # an instruction the translator does not know yet: show it with what surrounds it
    for um in list(re.finditer(r"instruction not translated yet at (0x[0-9a-f]+): (\S+)", text))[:2]:
        at = int(um.group(1), 16)
        starts = [b_ for b_, e_, _c in pe.pdata if b_ <= at < e_]
        lo = max(starts) if starts else at - 0x80
        rva = lo - pe.image_base
        sec = pe.rva_section(rva)
        if sec is None:
            continue
        raw = pe.data[sec.raw_off + (rva - sec.va):][:at - lo + 0x80]
        lines = [(i.address, "%x: %s %s" % (i.address, i.mnemonic, i.op_str)) for i in md.disasm(raw, lo)]
        print("instruction not translated: %s at %#x, in the function at %#x (%d instructions before it, 12 after):" % (um.group(2), at, lo, 40))
        idx = next((k for k, (a_, _t) in enumerate(lines) if a_ == at), None)
        if idx is None:
            idx = len(lines) - 1
        for a_, t in lines[max(0, idx - 40):idx + 13]:
            print("%s%s" % (">>" if a_ == at else "  ", t))

    def code(va, n):
        rva = va - pe.image_base
        s = pe.rva_section(rva)
        if s is None:
            return b""
        off = s.raw_off + (rva - s.va)
        return pe.data[off:off + n]

    print("function %#x, first %d instructions:" % (func, limit))
    count = 0
    for ins in md.disasm(code(func, limit * 15), func):
        print("%s%x: %s %s" % (">>" if ins.address == mark else "  ", ins.address, ins.mnemonic, ins.op_str))
        count += 1
        if count >= limit:
            break
    funcs = sorted(set(int(x, 16) for x in re.findall(r"^\[stack\] (0x[0-9a-f]+)", text, re.M)))
    # more of the picture: the next functions on the call stack, and any address the report asks for
    # with a line "[also] 0x<address> <instructions>"; "[data] 0x<address>" shows a pointer stored in the image
    more = [(int(x, 16), 26) for x in re.findall(r"^\[stack\] (0x[0-9a-f]+)", text, re.M)[1:4]]
    more += [(int(a_, 16), int(n_)) for a_, n_ in re.findall(r"^\[also\] (0x[0-9a-f]+) (\d+)", text, re.M)]
    done = {func}
    for va, n in more:
        if va in done:
            continue
        done.add(va)
        print("function %#x, first %d instructions:" % (va, n))
        for k, ins in enumerate(md.disasm(code(va, n * 15), va)):
            if k >= n:
                break
            print("  %x: %s %s" % (ins.address, ins.mnemonic, ins.op_str))
    for a_ in re.findall(r"^\[data\] (0x[0-9a-f]+)", text, re.M):
        raw = code(int(a_, 16), 8)
        if len(raw) == 8:
            print("pointer stored at %s: %#x" % (a_, int.from_bytes(raw, "little")))

    def before(ret, n):
        """the last n instructions before a return address, decoded from the start of its function"""
        starts = [f for f in funcs if f <= ret < f + 0x4000]
        if not starts:
            return []
        f = max(starts)
        lines = [(i.address, "%x: %s %s" % (i.address, i.mnemonic, i.op_str)) for i in md.disasm(code(f, ret - f), f)]
        return [t for a_, t in lines if a_ < ret][-n:]

    shown = 0
    seen = set()
    for m in re.finditer(r"^\[gstack\] \+(0x[0-9a-f]+|0) (0x[0-9a-f]+)", text, re.M):
        ret = int(m.group(2), 16)
        if ret in seen or len(seen) >= 22:
            continue
        # a return address follows a call: try the usual call lengths
        for back in (5, 6, 2, 3, 7):
            ins = next(md.disasm(code(ret - back, back), ret - back), None)
            if ins is not None and ins.mnemonic == "call" and ins.size == back:
                seen.add(ret)
                print("stack +%s: returns to %#x after  %x: call %s" % (m.group(1), ret, ins.address, ins.op_str))
                lines = before(ret, 45) if shown < 5 else []     # only for callers that are on the call stack
                if lines:
                    shown += 1
                    for t in lines:
                        print("      " + t)
                break

main()
