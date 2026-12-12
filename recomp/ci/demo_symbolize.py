#!/usr/bin/env python3
"""Adds function names to host addresses in a stop report of the recompiled program.

The report says "libets2.so+0x1234" (or "demo.bin+0x1234"); the names come from `nm -n` of that
same file. Names of the runtime's own functions are words; a translated function of the game is
f_<its address in the original executable>.

usage: demo_symbolize.py symbols.txt < report > report-with-names"""
import bisect, re, sys

addrs, names = [], []
for line in open(sys.argv[1], errors="replace"):
    p = line.split()
    if len(p) >= 3 and p[1] in "TtWw":
        try:
            a = int(p[0], 16)
        except ValueError:
            continue
        if a:
            addrs.append(a)
            names.append(p[2])
order = sorted(range(len(addrs)), key=lambda i: addrs[i])
addrs = [addrs[i] for i in order]
names = [names[i] for i in order]

def name(off):
    i = bisect.bisect_right(addrs, off) - 1
    if i < 0 or off - addrs[i] > (1 << 20):
        return None
    return "%s+%#x" % (names[i], off - addrs[i])

pat = re.compile(r"\b(libets2\.so|demo\.bin)\+0x([0-9a-f]+)")
for line in sys.stdin:
    m = pat.search(line)
    if m:
        n = name(int(m.group(2), 16))
        if n:
            line = line.rstrip("\n") + "   [" + n + "]\n"
    sys.stdout.write(line)
