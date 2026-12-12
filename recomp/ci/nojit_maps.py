#!/usr/bin/env python3
"""Reads the memory maps of the game's process, sampled during a session (/proc/<pid>/maps once a minute), and
reports every piece of executable memory: which file it comes from, whether it was ever writable at the same time,
and whether it is memory that comes from no file at all (the only kind where code made while running could live).

    nojit_maps.py maps.txt

It cannot say who made a piece of anonymous executable memory: it names what the system names. Android itself keeps
such memory in every app for its Java runtime, and a Vulkan driver that draws on the processor builds its pixel
routines there. The game's translated code is in libets2.so, which must show up as read from the package file,
executable and never writable; the library also refuses and counts its own requests for executable memory (see the
log lines under the table).
"""
import collections
import re
import sys


def kind(name):
    n = name.lower()
    if "libets2.so" in n:
        return "A", "the translated game (libets2.so, read from the package)"
    if "base.apk" in n or "/data/app/" in n:
        return "B", "other files of this package (Mesa, the Vulkan pass-through)"
    if any(k in n for k in ("jit", "dalvik", ".oat", ".odex", ".art", ".vdex", "/apex/com.android.art")):
        return "D", "Android's Java runtime (in every Android app)"
    if n.startswith(("/system/", "/apex/", "/vendor/", "/odm/", "/product/", "/system_ext/")):
        return "C", "libraries of the Android system and of its graphics driver"
    if n in ("[vdso]", "[vectors]", "[sigpage]", "[uprobes]"):
        return "C", "libraries of the Android system and of its graphics driver"
    if n == "" or n.startswith("[anon") or n.startswith("/memfd") or n.startswith("/dev/ashmem") or "(deleted)" in n:
        return "E", "memory that is not a file (anonymous)"
    return "F", "other"


def main():
    samples, cur = [], None
    for line in open(sys.argv[1], errors="replace"):
        if line.startswith("@sample"):
            cur = (int(line.split()[1]), [])
            samples.append(cur)
            continue
        m = re.match(r"([0-9a-f]+)-([0-9a-f]+) (\S{4}) \S+ \S+ \S+\s*(.*)$", line.rstrip("\n"))
        if m and cur is not None:
            cur[1].append((int(m.group(1), 16), int(m.group(2), 16), m.group(3), m.group(4).strip()))
    samples = [s for s in samples if s[1]]
    if not samples:
        print("no memory map could be read during the session")
        return 1
    print("memory maps of the game's process: %d samples, seconds %d to %d of the session" % (len(samples), samples[0][0], samples[-1][0]))
    agg = collections.OrderedDict()
    wx_anywhere = 0
    for _t, maps in samples:
        per = collections.Counter()
        wx = collections.Counter()
        for a, b, perms, name in maps:
            if "x" not in perms:
                continue
            per[name] += b - a
            if "w" in perms:
                wx[name] += b - a
                wx_anywhere += 1
        for name, n in per.items():
            e = agg.setdefault(name, [0, 0, 0])
            e[0] = max(e[0], n)
            e[1] += 1
            e[2] = max(e[2], wx.get(name, 0))
    groups = collections.defaultdict(list)
    for name, (n, seen, wx) in agg.items():
        k, title = kind(name)
        groups[(k, title)].append((name, n, seen, wx))
    print()
    print("executable memory, by where it comes from (largest size seen; in how many samples; bytes writable at the same time)")
    for (k, title) in sorted(groups):
        rows = sorted(groups[(k, title)], key=lambda r: -r[1])
        print("%s. %s: %d entries, %d bytes" % (k, title, len(rows), sum(r[1] for r in rows)))
        show = rows if k in ("A", "B", "E", "F") else rows[:6]
        for name, n, seen, wx in show:
            print("     %-78s %11d  %3d/%d  %s" % ((name or "(no name)")[:78], n, seen, len(samples), ("WRITABLE+EXECUTABLE %d" % wx) if wx else "-"))
        if len(show) < len(rows):
            print("     ... and %d more" % (len(rows) - len(show)))
    a_rows = [r for (k, _t), rows in groups.items() if k == "A" for r in rows]
    e_rows = [r for (k, _t), rows in groups.items() if k == "E" for r in rows]
    print()
    if a_rows:
        print("the translated game: %d bytes executable, read from the package file, present in %d of %d samples, writable at the same time: %s" % (
            sum(r[1] for r in a_rows), max(r[2] for r in a_rows), len(samples), "NO, never" if not any(r[3] for r in a_rows) else "YES"))
    else:
        print("the translated game: libets2.so was NOT seen among the executable memory")
    print("executable memory that comes from no file: %d entries, %d bytes at most; of the system's Java runtime: %d entries" % (
        len(e_rows), sum(r[1] for r in e_rows), sum(len(rows) for (k, _t), rows in groups.items() if k == "D")))
    print("pieces of memory writable and executable at the same time, over all samples: %d" % wx_anywhere)
    return 0


if __name__ == "__main__":
    sys.exit(main())
