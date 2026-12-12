#!/usr/bin/env python3
"""Adds the instruction to each line of a DIFF_WHY listing (see diff_host.h).

    diff_why.py program.exe listing.txt

For a line "... at pc 0x140001016, ..." prints the same line followed by the instruction at that address,
when the address is inside the program.
"""
import re
import struct
import sys

from capstone import CS_ARCH_X86, CS_MODE_64, Cs

data = open(sys.argv[1], "rb").read()
nt = struct.unpack_from("<I", data, 0x3C)[0]
nsec = struct.unpack_from("<H", data, nt + 6)[0]
optsz = struct.unpack_from("<H", data, nt + 20)[0]
base = struct.unpack_from("<Q", data, nt + 24 + 24)[0]
secs = []
for i in range(nsec):
    o = nt + 24 + optsz + 40 * i
    vs, va, rs, ra = struct.unpack_from("<IIII", data, o + 8)
    secs.append((base + va, base + va + max(vs, rs), ra, rs))
md = Cs(CS_ARCH_X86, CS_MODE_64)


def insn(addr):
    for lo, hi, ra, rs in secs:
        if lo <= addr < hi and addr - lo < rs:
            off = ra + addr - lo
            for ins in md.disasm(data[off:off + 16], addr):
                return "%s %s" % (ins.mnemonic, ins.op_str)
    return None


for line in open(sys.argv[2]):
    line = line.rstrip("\n")
    m = re.search(r"at pc (0x[0-9a-f]+)", line)
    t = insn(int(m.group(1), 16)) if m else None
    print(line + ("; instruction: " + t if t else ""))
