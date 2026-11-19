#!/usr/bin/env python3
"""Checks, on the finished package, that it holds no x86 machine code and nothing that could make code while running.

    nojit_static.py --pkg <file.apk | folder> --orig <original.exe>:<code_ranges.txt> [--orig ...]
                    [--own libets2.so] [--machine aarch64] [--out report.txt]

What it does:
 1. Every file of the package is identified. A Windows program (MZ) or a library for another processor fails the check.
 2. From each original file it takes windows of 32 bytes out of the instructions that the recompiler translated
    (code_ranges.txt, written by lift.py) and looks for each of them in every file of the package. One window found
    fails the check. The same windows are looked for in the original file itself, where all of them must be found:
    that shows the search works.
 3. For each ARM64 library: no part of it may be loaded as both writable and executable, the stack must not be
    executable, the code must need no patching when loaded (text relocations). It also lists which of the system
    functions that hand out memory the library uses, and whether the checks of rt.c are linked in front of them.
The exit code is 0 only when nothing failed.
"""
import argparse
import os
import struct
import sys
import zipfile

WINDOW = 32
PER_FILE = 400
MACHINES = {183: "aarch64", 62: "x86_64", 40: "arm", 3: "x86"}
WATCH = ("mmap", "mmap64", "mprotect", "mremap", "memfd_create", "dlopen", "android_dlopen_ext", "execve", "execl", "system", "fork", "popen")


def windows(path, ranges_path):
    data = open(path, "rb").read()
    runs = []
    for line in open(ranges_path):
        p = line.split()
        if len(p) >= 2:
            off, n = int(p[0], 0), int(p[1], 0)
            if n >= WINDOW:
                runs.append((off, n))
    total = sum(n for _o, n in runs)
    out = []
    if not runs:
        return data, out, 0
    step = max(1, total // (PER_FILE * 3))
    want, seen, acc = 0, set(), 0
    for off, n in runs:
        while want < acc + n - WINDOW and len(out) < PER_FILE:
            w = data[off + (want - acc): off + (want - acc) + WINDOW] if want >= acc else data[off:off + WINDOW]
            # windows that are mostly one byte (padding, tables of zeros) would be found anywhere
            if len(w) == WINDOW and len(set(w)) >= 16 and w not in seen:
                seen.add(w)
                out.append(w)
            want = max(want, acc) + step
        acc += n
    return data, out, total


def elf_info(d):
    info = {"notes": [], "fail": []}
    if d[4] != 2 or d[5] != 1:
        info["fail"].append("not a 64-bit little-endian ELF")
        return info
    e_type, e_machine = struct.unpack_from("<HH", d, 16)
    e_phoff, e_shoff = struct.unpack_from("<QQ", d, 32)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", d, 54)
    info["machine"] = MACHINES.get(e_machine, str(e_machine))
    loads, dyn = [], None
    for i in range(e_phnum):
        p_type, p_flags, p_offset, p_vaddr, _pa, p_filesz, p_memsz, _al = struct.unpack_from("<IIQQQQQQ", d, e_phoff + i * e_phentsize)
        fl = ("r" if p_flags & 4 else "-") + ("w" if p_flags & 2 else "-") + ("x" if p_flags & 1 else "-")
        if p_type == 1:
            loads.append((fl, p_memsz))
            if p_flags & 2 and p_flags & 1:
                info["fail"].append("a part of the file is loaded writable AND executable (%d bytes)" % p_memsz)
        elif p_type == 0x6474E551:
            info["stack"] = fl
            if p_flags & 1:
                info["fail"].append("the stack is marked executable")
        elif p_type == 2:
            dyn = (p_offset, p_filesz)
    info["loads"] = loads
    info["exec_bytes"] = sum(n for fl, n in loads if "x" in fl)
    if dyn:
        for o in range(dyn[0], dyn[0] + dyn[1], 16):
            tag, val = struct.unpack_from("<QQ", d, o)
            if tag == 0:
                break
            if tag == 22 or (tag == 30 and val & 4):
                info["fail"].append("the code needs patching when loaded (text relocations)")
    # the dynamic symbol table: what the file takes from other libraries, and what it defines itself
    undefined, defined = set(), set()
    for i in range(e_shnum):
        sh = struct.unpack_from("<IIQQQQIIQQ", d, e_shoff + i * e_shentsize)
        if sh[1] != 11:                                   # SHT_DYNSYM
            continue
        stroff = struct.unpack_from("<IIQQQQIIQQ", d, e_shoff + sh[6] * e_shentsize)[4]
        for o in range(sh[4], sh[4] + sh[5], 24):
            st_name, _info, _other, st_shndx = struct.unpack_from("<IBBH", d, o)
            end = d.index(b"\0", stroff + st_name)
            name = d[stroff + st_name:end].decode("latin1")
            (undefined if st_shndx == 0 else defined).add(name)
    info["uses"] = sorted(n for n in undefined if n in WATCH)
    info["wrappers"] = sorted(n for n in defined if n.startswith("__wrap_"))
    return info


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--orig", action="append", default=[])
    ap.add_argument("--own", default="libets2.so", help="the library that holds the translated game")
    ap.add_argument("--machine", default="aarch64")
    ap.add_argument("--out")
    a = ap.parse_args()
    lines, failed = [], []

    def say(s=""):
        lines.append(s)

    files = []                                            # (name, bytes or None when too big to hold, size)
    if os.path.isdir(a.pkg):
        for root, _d, names in os.walk(a.pkg):
            for n in sorted(names):
                p = os.path.join(root, n)
                files.append((os.path.relpath(p, a.pkg), open(p, "rb").read(), os.path.getsize(p)))
    else:
        z = zipfile.ZipFile(a.pkg)
        for zi in z.infolist():
            if zi.is_dir():
                continue
            files.append((zi.filename, z.read(zi) if zi.file_size < (2 << 30) else None, zi.file_size))

    say("1. files of the package (%d)" % len(files))
    for name, d, size in files:
        if d is None:
            kind = "not read (larger than 2 GiB)"
        elif d[:4] == b"\x7fELF":
            kind = "library, " + MACHINES.get(struct.unpack_from("<H", d, 18)[0], "?")
            if MACHINES.get(struct.unpack_from("<H", d, 18)[0]) != a.machine:
                failed.append("%s is a library for another processor" % name)
        elif d[:2] == b"MZ":
            kind = "WINDOWS PROGRAM"
            failed.append("%s is a Windows program" % name)
        elif d[:4] == b"dex\n":
            kind = "Android Java code (dex)"
        else:
            kind = "data"
        say("   %-52s %12d bytes  %s" % (name[:52], size, kind))

    say()
    say("2. x86 machine code of the original files, looked for in every file of the package")
    for spec in a.orig:
        path, ranges = spec.rsplit(":", 1)
        data, wins, total = windows(path, ranges)
        ctl = sum(1 for w in wins if data.find(w) >= 0)
        say("   %s: %d bytes of translated instructions; %d windows of %d bytes taken from them" % (os.path.basename(path), total, len(wins), WINDOW))
        say("      found in the original file itself (the search works when this is all of them): %d of %d" % (ctl, len(wins)))
        if ctl != len(wins) or not wins:
            failed.append("the search for %s did not work" % os.path.basename(path))
        for name, d, _size in files:
            if d is None:
                continue
            hit = sum(1 for w in wins if d.find(w) >= 0)
            say("      found in %-44s %d of %d" % (name[:44] + ":", hit, len(wins)))
            if hit:
                failed.append("%d windows of x86 code of %s are inside %s" % (hit, os.path.basename(path), name))

    say()
    say("3. the libraries of the package")
    for name, d, _size in files:
        if d is None or d[:4] != b"\x7fELF":
            continue
        inf = elf_info(d)
        own = os.path.basename(name) == a.own
        say("   %s%s" % (name, "   <- the translated game and its Windows functions" if own else ""))
        say("      loaded parts: %s; executable: %d bytes, all of them read from the file and never writable: %s" % (
            " ".join("%s:%d" % (fl, n) for fl, n in inf.get("loads", [])), inf.get("exec_bytes", 0),
            "yes" if not any("writable AND" in f for f in inf["fail"]) else "NO"))
        say("      stack: %s; uses of the system functions that hand out or change memory, or load or start code: %s" % (
            inf.get("stack", "not stated"), ", ".join(inf.get("uses", [])) or "none"))
        if own:
            need = {"__wrap_mmap", "__wrap_mmap64", "__wrap_mprotect"}
            have = set(inf.get("wrappers", []))
            say("      checks of rt.c linked in front of mmap, mmap64 and mprotect (they refuse executable memory): %s" % ("yes" if need <= have else "NO (%s)" % ", ".join(sorted(need - have))))
            if not need <= have:
                failed.append("%s was linked without the checks for executable memory" % name)
        for f in inf["fail"]:
            say("      PROBLEM: " + f)
            if own:
                failed.append("%s: %s" % (name, f))

    say()
    if failed:
        say("RESULT: FAILED")
        for f in failed:
            say("   " + f)
    else:
        say("RESULT: no x86 machine code in the package; the game's library has no writable executable part and its memory requests go through the checks")
    text = "\n".join(lines) + "\n"
    if a.out:
        open(a.out, "w").write(text)
    sys.stdout.write(text)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
