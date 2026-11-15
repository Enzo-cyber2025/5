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
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 140
    text = open(log, errors="replace").read()
    m = re.search(r"in translated function (0x[0-9a-f]+)", text)
    if not m:
        return
    func = int(m.group(1), 16)
    pe = PE(open(exe, "rb").read())
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)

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
        print("  %x: %s %s" % (ins.address, ins.mnemonic, ins.op_str))
        count += 1
        if count >= limit:
            break
    seen = set()
    for m in re.finditer(r"^\[gstack\] \+(0x[0-9a-f]+|0) (0x[0-9a-f]+)", text, re.M):
        ret = int(m.group(2), 16)
        if ret in seen or len(seen) >= 12:
            continue
        # a return address follows a call: try the usual call lengths
        for back in (5, 6, 2, 3, 7):
            ins = next(md.disasm(code(ret - back, back), ret - back), None)
            if ins is not None and ins.mnemonic == "call" and ins.size == back:
                seen.add(ret)
                print("stack +%s: returns to %#x after  %x: call %s" % (m.group(1), ret, ins.address, ins.op_str))
                break

main()
