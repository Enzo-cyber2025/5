#!/usr/bin/env python3
"""Two small operations on a PE32+ file, used by the build of a recompiled program.

    pe_tool.py rebase in.dll out.dll 0x190000000     give a library another preferred address
    pe_tool.py strip  in.exe code_ranges.txt out     blank the bytes that hold translated instructions

rebase: two libraries built for the same address (0x180000000 is the usual one) cannot both sit there.
The file gets a new ImageBase and every absolute address named by its relocation table is moved, so
the recompiler and the runtime can treat it like any other image.

strip: code_ranges.txt comes from lift.py (file offset and length of every run of instructions it
translated). Those bytes become zero. What the runtime embeds afterwards is data only: headers,
data sections, and the parts of the code section that are not instructions (tables, padding).
"""
import os
import struct
import sys


def rebase(src, dst, new_base):
    d = bytearray(open(src, "rb").read())
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    opt = pe + 24
    nsec, opt_size = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    old = struct.unpack_from("<Q", d, opt + 24)[0]
    delta = new_base - old
    secs = []
    so = opt + opt_size
    for i in range(nsec):
        vsize, va, raw_size, raw_off = struct.unpack_from("<IIII", d, so + 8)
        secs.append((va, max(vsize, raw_size), raw_off, raw_size))
        so += 40

    def off(rva):
        for va, span, raw_off, raw_size in secs:
            if va <= rva < va + span:
                return raw_off + (rva - va) if rva - va < raw_size else None
        return None

    rva, size = struct.unpack_from("<II", d, opt + 112 + 8 * 5)
    n = 0
    if rva and delta:
        o, end = off(rva), off(rva) + size
        while o + 8 <= end:
            page, bsz = struct.unpack_from("<II", d, o)
            if bsz < 8:
                break
            for i in range((bsz - 8) // 2):
                ent = struct.unpack_from("<H", d, o + 8 + 2 * i)[0]
                if ent >> 12 == 10:
                    fo = off(page + (ent & 0xFFF))
                    if fo is not None:
                        v = struct.unpack_from("<Q", d, fo)[0]
                        struct.pack_into("<Q", d, fo, (v + delta) & 0xFFFFFFFFFFFFFFFF)
                        n += 1
            o += bsz
    elif delta:
        sys.exit("%s has no relocation table: it cannot be moved" % src)
    struct.pack_into("<Q", d, opt + 24, new_base)
    open(dst, "wb").write(d)
    print("rebase: %#x -> %#x, %d addresses moved" % (old, new_base, n))


def strip(src, ranges, dst):
    d = bytearray(open(src, "rb").read())
    n = 0
    for line in open(ranges):
        o, k = (int(x) for x in line.split())
        d[o:o + k] = bytes(k)
        n += k
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec, opt_size = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    so = pe + 24 + opt_size
    code = left = pad = 0
    for i in range(nsec):
        vsize, va, raw_size, raw_off = struct.unpack_from("<IIII", d, so + 8)
        if struct.unpack_from("<I", d, so + 36)[0] & 0x20000000:
            m = min(raw_size, vsize) if vsize else raw_size
            code += m
            left += m - d[raw_off:raw_off + m].count(0)
            pad += d[raw_off:raw_off + m].count(0xCC)
        so += 40
    notes = os.path.join(os.path.dirname(os.path.abspath(ranges)), "tables.txt")
    if os.path.exists(notes):
        print("strip: " + open(notes).read().strip())
    open(dst, "wb").write(d)
    print("strip: %d instruction bytes blanked out of %d bytes of code sections; %d non-zero bytes stay there (tables, padding, bytes never reached as instructions)" % (n, code, left))
    print("strip: of the %d bytes that stay, %d are the filler byte 0xCC that compilers put between functions; %d are other bytes (tables the program reads, and bytes no path of the program reaches as instructions)" % (left, pad, left - pad))


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "rebase":
        rebase(sys.argv[2], sys.argv[3], int(sys.argv[4], 0))
    elif len(sys.argv) == 5 and sys.argv[1] == "strip":
        strip(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)
