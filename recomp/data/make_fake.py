#!/usr/bin/env python3
"""Builds a small stand-in for the installer, with the same structure (a zip of stored Inno Setup
slices, each file its own raw LZMA2 stream, one of them crossing two slice borders), plus its
layout text. Used to test inno_data.c where the real 6 GB installer is not available.
  make_fake.py <out dir>   -> fake.zip, layout.txt, expect/<files>"""
import hashlib, lzma, os, random, struct, sys, zipfile

out = sys.argv[1]
os.makedirs(out + "/expect", exist_ok=True)
rnd = random.Random(7)
def blob(n, kind):
    if kind == 0: return bytes(rnd.getrandbits(8) for _ in range(n))                 # does not compress
    words = [bytes(rnd.getrandbits(8) for _ in range(rnd.randint(3, 9))) for _ in range(200)]
    b = bytearray()
    while len(b) < n: b += rnd.choice(words)
    return bytes(b[:n])
files = [("a_small.scs", blob(12016, 1)), ("b_text.scs", blob(900000, 1)), ("c_empty_like.scs", b"x"),
         ("d_big.scs", blob(700000, 0) + blob(3000000, 1) + blob(500000, 0)), ("e_last.scs", blob(40000, 1))]
SLICE = 600000                       # the big file crosses two borders
stream = bytearray()                 # the slices' payload, one after another (headers not counted)
recs = []
for name, data in files:
    props = 0x10                     # dictionary 1 MiB... (2 | (p & 1)) << (p / 2 + 11)
    d = (2 | (props & 1)) << (props // 2 + 11)
    raw = lzma.compress(data, format=lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA2, "dict_size": d}])
    comp = bytes([props]) + raw
    recs.append((name, len(stream), len(comp), len(data), hashlib.sha1(data).hexdigest()))
    stream += b"zlb\x1a" + comp
    open(f"{out}/expect/{name}", "wb").write(data)
slices = []
pos = 0
while pos < len(stream):
    part = stream[pos:pos + SLICE - 12]
    pos += len(part)
    slices.append(b"idska32\x1a" + struct.pack("<I", len(part) + 12) + bytes(part))
with zipfile.ZipFile(out + "/fake.zip", "w", zipfile.ZIP_STORED) as z:
    for i, s in enumerate(slices): z.writestr(f"setup-{i + 1}.bin", s)
    z.writestr(zipfile.ZipInfo("setup.exe"), b"MZ" + bytes(5000), zipfile.ZIP_DEFLATED)
lines = [f"zip {os.path.getsize(out + '/fake.zip')}"]
with zipfile.ZipFile(out + "/fake.zip") as z, open(out + "/fake.zip", "rb") as f:
    for i in z.infolist()[:len(slices)]:
        f.seek(i.header_offset + 26)
        n, m = struct.unpack("<HH", f.read(4))
        lines.append(f"slice {i.header_offset + 30 + n + m} {i.file_size}")
for name, at, csize, size, sha in recs:
    sl, off = divmod(at, SLICE - 12)
    lines.append(f"file {name} {sl} {off + 12} {csize} {size} {sha}")
open(out + "/layout.txt", "w").write("\n".join(lines) + "\n")
print(f"{len(slices)} slices, {len(files)} files")
