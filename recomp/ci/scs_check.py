#!/usr/bin/env python3
"""Is a game archive (.scs) whole? Reads the archive's own table of contents and checks every file in it.

An SCS archive ("HashFS" version 1) starts with a 20-byte header, holds the files one after another and ends with a
table of 32-byte entries: name hash, position, flags, CRC-32 of the content, size, stored size. For every entry this
script reads the stored bytes, unpacks them when the entry says they are packed, and compares length and CRC-32 with
what the table says. It also adds up header + stored files + table against the size of the archive: bytes that no
entry accounts for would show there, and so would a cut-off archive.

usage: scs_check.py <archive.scs> [...]     exit 1 when an archive has an entry that is wrong
"""
import os, struct, sys, time, zlib


def check(path):
    size_of_file = os.path.getsize(path)
    name = os.path.basename(path)
    with open(path, "rb") as f:
        head = f.read(20)
        if len(head) < 20 or head[:4] != b"SCS#":
            print("%s: not an SCS archive (first bytes %r)" % (name, head[:8]))
            return False
        _, version, _salt, method, count, start = struct.unpack("<4sHH4sII", head)
        if version != 1 or method != b"CITY":
            print("%s: archive version %d, hashing %r: this check knows version 1 / CITY" % (name, version, method))
            return False
        if start + count * 32 > size_of_file:
            print("%s: WRONG: the table of contents (%d entries at %d) lies beyond the end of the file (%d bytes): the archive is cut off" % (name, count, start, size_of_file))
            return False
        f.seek(start)
        table = f.read(count * 32)
        entries = sorted(struct.unpack_from("<QQIIII", table, i * 32) for i in range(count))
        hashes = len(set(e[0] for e in entries))
        entries.sort(key=lambda e: e[1])
        t0 = time.time()
        dirs = packed = beyond = bad_unpack = bad_len = bad_crc = locked = 0
        notes = []
        stored = unpacked = 0
        spans = []
        for _hash, off, flags, crc, size, zsize in entries:
            if flags & 1:
                dirs += 1
            if off + zsize > size_of_file:
                beyond += 1
                continue
            spans.append((off, off + zsize))
            f.seek(off)
            raw = f.read(zsize)
            stored += zsize
            if flags & 8:                                    # stored encrypted: only the game can read it; here only "it is there"
                locked += 1
                continue
            if flags & 2 and zsize == 0 and size == 0:        # an empty file or an empty folder listing: nothing stored
                packed += 1
            elif flags & 2:
                packed += 1
                try:
                    raw = zlib.decompress(raw)
                except zlib.error:
                    bad_unpack += 1
                    if len(notes) < 5:
                        notes.append("does not unpack: flags %#x, %d bytes stored, %d bytes of content stated" % (flags, zsize, size))
                    continue
            unpacked += len(raw)
            if len(raw) != size:
                bad_len += 1
                if len(notes) < 5:
                    notes.append("wrong length: flags %#x, %d bytes of content, %d stated" % (flags, len(raw), size))
            elif zlib.crc32(raw) != crc:
                bad_crc += 1
                if len(notes) < 5:
                    notes.append("wrong CRC-32: flags %#x, %d bytes of content" % (flags, size))
        # bytes of the archive that neither the header, an entry nor the table accounts for
        spans.append((0, 20)); spans.append((start, start + count * 32)); spans.sort()
        covered = end = 0
        overlap = 0
        for a, b in spans:
            if a < end:
                overlap += min(b, end) - a
                a = end
            if b > a:
                covered += b - a
                end = b
        gaps = size_of_file - covered
    wrong = beyond + bad_unpack + bad_len + bad_crc
    print("%s: %d bytes; table of contents: %d entries (%d distinct names; %d folders, %d files), %d stored packed" % (name, size_of_file, count, hashes, dirs, count - dirs, packed))
    print("  every entry read and unpacked in %d s: %d bytes stored -> %d bytes of content" % (time.time() - t0, stored, unpacked))
    print("  entries beyond the end of the file: %d; that do not unpack: %d; with the wrong length: %d; with the wrong CRC-32: %d" % (beyond, bad_unpack, bad_len, bad_crc))
    if locked:
        print("  entries stored encrypted (their bytes are there; the content can only be checked by the game): %d" % locked)
    for n in notes:
        print("    " + n)
    print("  bytes of the archive that no entry accounts for: %d of %d (padding between files counts here); bytes claimed twice: %d" % (gaps, size_of_file, overlap))
    print("  RESULT %s: %s" % (name, "whole: %d of %d entries are there%s" % (count, count, ", unpack and match their CRC-32" if not locked else "; %d unpack and match their CRC-32, %d are encrypted and only checked for being there" % (count - locked, locked)) if not wrong else "WRONG: %d of %d entries are damaged or missing" % (wrong, count)))
    return not wrong


def main():
    ok = True
    for p in sys.argv[1:]:
        try:
            ok = check(p) and ok
        except OSError as e:
            print("%s: %s" % (p, e)); ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
