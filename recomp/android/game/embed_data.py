#!/usr/bin/env python3
"""Puts the game's data files inside the Android package.

  embed_data.py build  --base unsigned.apk --data DIR --key key.pem --cert cert.pem --out full.apk
  embed_data.py verify full.apk [--cert cert.pem] [--data DIR]

The data files become entries assets/game/<name>, stored without compression and starting at a multiple of
16384 bytes, so the app reads them (and can map them) where they are; nothing is unpacked on the phone.
A file larger than the piece size (1 GiB) becomes several entries <name>.piece000, <name>.piece001, ...; the
app's runtime shows them to the game as the one file they are (runtime/win32_ext8.c).

The result is larger than 4 GiB, which a ZIP file can only be with the ZIP64 records. Two things follow:
  - Android's newer signatures (APK Signature Scheme v2/v3) cannot be used: the platform does not look for
    them in a ZIP64 file (ApkSigningBlockUtils: "ZIP64 APK not supported"). The package is signed with the
    JAR signature (v1) only, which Android accepts for apps whose targetSdkVersion is below 30.
  - zipalign and apksigner refuse ZIP64 files, so the ZIP file and the signature are written here
    (MANIFEST.MF, CERT.SF, and CERT.RSA made by openssl).
  - No single entry may reach 4 GiB: the code with which Android checks a JAR signature
    (android_util_jar_StrictJarFile.cpp) reads entries into a structure with 32-bit sizes and stops at an
    entry that does not fit. Hence the pieces. Only the offsets of the entries need the ZIP64 fields.
"""
import argparse, base64, hashlib, os, struct, subprocess, sys, tempfile, time, zipfile, zlib

PREFIX = "assets/game/"
ALIGN_DATA = int(os.environ.get("EMBED_TEST_ALIGN", 16384))        # tests also pack with another alignment; the app is built with 16384
PIECE = 1 << 30
CHUNK = 4 << 20
M32 = 0xFFFFFFFF
DOS_TIME, DOS_DATE = 0, (2021 - 1980) << 9 | 1 << 5 | 1            # one fixed date: the same input gives the same file
LEFTOVER = (".ok", ".part", ".state", ".tmp")                      # what the app's own download leaves behind


def b64(d):
    return base64.b64encode(d).decode()


def mf_lines(key, value):
    """One "Key: value" line of a JAR manifest; lines are at most 72 bytes, the rest continues after a space."""
    line = ("%s: %s" % (key, value)).encode()
    out = line[:70] + b"\r\n"
    line = line[70:]
    while line:
        out += b" " + line[:69] + b"\r\n"
        line = line[69:]
    return out


class Entry:
    def __init__(self, name, method, align, data=None, path=None, start=0, length=None):
        self.name, self.method, self.align, self.data, self.path = name, method, align, data, path
        self.start, self.length = start, length                        # a piece of the file at `path`
        self.crc = 0; self.size = 0; self.csize = 0; self.sha = b""; self.offset = 0; self.data_offset = 0; self.raw = None

    def blocks(self):
        with open(self.path, "rb") as f:
            f.seek(self.start)
            left = self.length
            while left is None or left > 0:
                b = f.read(CHUNK if left is None else min(CHUNK, left))
                if not b:
                    break
                if left is not None:
                    left -= len(b)
                yield b

    def measure(self):
        h = hashlib.sha256(); crc = 0
        if self.path:
            for b in self.blocks():
                h.update(b); crc = zlib.crc32(b, crc); self.size += len(b)
            self.csize = self.size
        else:
            h.update(self.data); crc = zlib.crc32(self.data); self.size = len(self.data)
            if self.method == 8:
                c = zlib.compressobj(6, zlib.DEFLATED, -15)
                self.raw = c.compress(self.data) + c.flush()
            else:
                self.raw = self.data
            self.csize = len(self.raw)
        self.crc, self.sha = crc & M32, h.digest()


def signature_files(entries, key, cert):
    mf = b"Manifest-Version: 1.0\r\nCreated-By: 1.0 (recomp embed_data.py)\r\n\r\n"
    sf_body = b""
    for e in entries:
        sec = mf_lines("Name", e.name) + mf_lines("SHA-256-Digest", b64(e.sha)) + b"\r\n"
        mf += sec
        sf_body += mf_lines("Name", e.name) + mf_lines("SHA-256-Digest", b64(hashlib.sha256(sec).digest())) + b"\r\n"
    sf = (b"Signature-Version: 1.0\r\nCreated-By: 1.0 (recomp embed_data.py)\r\n" +
          mf_lines("SHA-256-Digest-Manifest", b64(hashlib.sha256(mf).digest())) + b"\r\n" + sf_body)
    with tempfile.TemporaryDirectory() as t:
        open(os.path.join(t, "sf"), "wb").write(sf)
        r = subprocess.run(["openssl", "smime", "-sign", "-binary", "-noattr", "-md", "sha256", "-outform", "DER", "-signer", cert, "-inkey", key,
                            "-in", os.path.join(t, "sf"), "-out", os.path.join(t, "rsa")], capture_output=True, text=True)
        if r.returncode:
            sys.exit("openssl could not sign: " + r.stderr.strip()[:400])
        rsa = open(os.path.join(t, "rsa"), "rb").read()
    return mf, sf, rsa


def write_zip(out, entries):
    with open(out, "wb") as f:
        for e in entries:
            name = e.name.encode()
            big = e.size >= M32 or e.csize >= M32
            extra = struct.pack("<HHQQ", 1, 16, e.size, e.csize) if big else b""
            e.offset = f.tell()
            pad = (-(e.offset + 30 + len(name) + len(extra))) % e.align if e.method == 0 else 0
            if pad:                                                # the padding is an extra field of its own (the one zipalign writes)
                while pad < 6:
                    pad += e.align
                extra += struct.pack("<HHH", 0xD935, pad - 4, e.align) + b"\0" * (pad - 6)
            e.extra_local = extra
            f.write(struct.pack("<IHHHHHIIIHH", 0x04034B50, 45 if big else 20, 0, e.method, DOS_TIME, DOS_DATE, e.crc,
                                M32 if big else e.csize, M32 if big else e.size, len(name), len(extra)) + name + extra)
            e.data_offset = f.tell()
            if e.path:
                for b in e.blocks():
                    f.write(b)
            else:
                f.write(e.raw)
            if f.tell() - e.data_offset != e.csize:
                sys.exit("%s changed while it was being packed" % e.name)
        cd_off = f.tell()
        for e in entries:
            name = e.name.encode()
            x = b""
            if e.size >= M32: x += struct.pack("<Q", e.size)
            if e.csize >= M32: x += struct.pack("<Q", e.csize)
            if e.offset >= M32: x += struct.pack("<Q", e.offset)
            extra = struct.pack("<HH", 1, len(x)) + x if x else b""
            f.write(struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 45 if x else 20, 45 if x else 20, 0, e.method, DOS_TIME, DOS_DATE, e.crc,
                                min(e.csize, M32), min(e.size, M32), len(name), len(extra), 0, 0, 0, 0, min(e.offset, M32)) + name + extra)
        cd_size = f.tell() - cd_off
        n = len(entries)
        if n >= 0xFFFF or cd_size >= M32 or cd_off >= M32:
            z = f.tell()
            f.write(struct.pack("<IQHHIIQQQQ", 0x06064B50, 44, 45, 45, 0, 0, n, n, cd_size, cd_off))
            f.write(struct.pack("<IIQI", 0x07064B50, 0, z, 1))
        f.write(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, min(n, 0xFFFF), min(n, 0xFFFF), min(cd_size, M32), min(cd_off, M32), 0))
        return f.tell()


def data_files(d):
    out = []
    for root, dirs, files in os.walk(d):
        dirs[:] = sorted(x for x in dirs if not x.startswith(".") and not (root == d and x.lower() == "bin"))
        for n in sorted(files):
            if n.startswith(".") or n.lower().endswith(LEFTOVER):
                continue
            p = os.path.join(root, n)
            out.append((os.path.relpath(p, d).replace(os.sep, "/"), p))
    return out


def build(a):
    t0 = time.time()
    entries = []
    with zipfile.ZipFile(a.base) as z:
        for i in z.infolist():
            if i.is_dir() or i.filename.startswith("META-INF/"):
                continue
            entries.append(Entry(i.filename, 8 if i.compress_type == zipfile.ZIP_DEFLATED else 0, 4, data=z.read(i)))
    files = [] if a.data == "-" else data_files(a.data)          # "-": no data files (the small package, which fetches its data by itself)
    if a.data != "-" and not any(n.lower() == "base.scs" for n, _ in files):
        sys.exit("no base.scs in %s" % a.data)
    if a.piece < ALIGN_DATA or a.piece % ALIGN_DATA or a.piece >= M32:
        sys.exit("--piece must be a multiple of %d below 4 GiB" % ALIGN_DATA)
    files.sort(key=lambda x: (os.path.getsize(x[1]), x[0]))           # the big archive last
    pieces = 0
    for n, p in files:
        size = os.path.getsize(p)
        if size <= a.piece:
            entries.append(Entry(PREFIX + n, 0, ALIGN_DATA, path=p, start=0, length=size))
        else:
            count = (size + a.piece - 1) // a.piece
            pieces += count
            entries += [Entry("%s%s.piece%03d" % (PREFIX, n, k), 0, ALIGN_DATA, path=p, start=k * a.piece, length=min(a.piece, size - k * a.piece)) for k in range(count)]
    for e in entries:
        e.measure()
    mf, sf, rsa = signature_files(entries, a.key, a.cert)
    meta = [Entry("META-INF/MANIFEST.MF", 8, 4, data=mf), Entry("META-INF/CERT.SF", 8, 4, data=sf), Entry("META-INF/CERT.RSA", 8, 4, data=rsa)]
    for e in meta:
        e.measure()
    total = write_zip(a.out, meta + entries)
    data_bytes = sum(e.size for e in entries if e.path)
    print("package with the data inside: %d bytes (%.2f GiB), %d entries; %d data files, %d bytes%s; largest entry %d bytes; %s; written in %d s" % (
        total, total / 2.0**30, len(meta) + len(entries), len(files), data_bytes, ", %d of the entries are pieces of %d bytes" % (pieces, a.piece) if pieces else "",
        max(e.size for e in entries), "ZIP64" if total > M32 else "plain ZIP (below 4 GiB)", time.time() - t0))
    for e in entries:
        if e.path:
            print("  %-40s %12d bytes at offset %d" % (e.name, e.size, e.data_offset))


def parse_manifest(b):
    """Sections of a JAR manifest: list of (raw bytes of the section, {key: value})."""
    out = []
    for sec in b.split(b"\r\n\r\n"):
        if not sec.strip():
            continue
        attrs = {}
        for line in sec.replace(b"\r\n ", b"").split(b"\r\n"):
            if line:
                k, _, v = line.partition(b": ")
                attrs[k.decode()] = v.decode()
        out.append((sec + b"\r\n\r\n", attrs))
    return out


def verify(a):
    """Reads the package back with Python's own ZIP reader (not the writer above) and checks the JAR signature."""
    t0 = time.time()
    bad = []
    with zipfile.ZipFile(a.apk) as z:
        names = [i.filename for i in z.infolist()]
        mf, sf, rsa = z.read("META-INF/MANIFEST.MF"), z.read("META-INF/CERT.SF"), z.read("META-INF/CERT.RSA")
        with tempfile.TemporaryDirectory() as t:
            open(os.path.join(t, "sf"), "wb").write(sf); open(os.path.join(t, "rsa"), "wb").write(rsa)
            r = subprocess.run(["openssl", "smime", "-verify", "-noverify", "-binary", "-inform", "DER", "-in", os.path.join(t, "rsa"),
                                "-content", os.path.join(t, "sf"), "-out", os.devnull], capture_output=True, text=True)
            if r.returncode:
                bad.append("CERT.RSA does not sign CERT.SF: " + r.stderr.strip()[:200])
            if a.cert:
                r = subprocess.run(["openssl", "pkcs7", "-inform", "DER", "-in", os.path.join(t, "rsa"), "-print_certs"], capture_output=True, text=True)
                want = subprocess.run(["openssl", "x509", "-in", a.cert, "-noout", "-fingerprint", "-sha256"], capture_output=True, text=True).stdout.strip()
                open(os.path.join(t, "c.pem"), "w").write(r.stdout)
                got = subprocess.run(["openssl", "x509", "-in", os.path.join(t, "c.pem"), "-noout", "-fingerprint", "-sha256"], capture_output=True, text=True).stdout.strip()
                if not want or want != got:
                    bad.append("signed with another certificate (%s, expected %s)" % (got, want))
        sfs = parse_manifest(sf)
        if sfs[0][1].get("SHA-256-Digest-Manifest") != b64(hashlib.sha256(mf).digest()):
            bad.append("CERT.SF: digest of MANIFEST.MF differs")
        sf_of = {s[1]["Name"]: s[1].get("SHA-256-Digest") for s in sfs[1:]}
        listed = set()
        for raw, attrs in parse_manifest(mf)[1:]:
            n = attrs["Name"]; listed.add(n)
            if sf_of.get(n) != b64(hashlib.sha256(raw).digest()):
                bad.append("CERT.SF: digest of the section of %s differs" % n)
            h = hashlib.sha256()
            try:
                with z.open(n) as f:                               # zipfile checks the CRC as it reads
                    while True:
                        b = f.read(CHUNK)
                        if not b:
                            break
                        h.update(b)
            except Exception as ex:
                bad.append("%s: %s" % (n, ex)); continue
            if attrs.get("SHA-256-Digest") != b64(h.digest()):
                bad.append("%s: content differs from MANIFEST.MF" % n)
        unsigned = [n for n in names if not n.startswith("META-INF/") and n not in listed]
        if unsigned:
            bad.append("entries without a signature: %s" % unsigned[:5])
        data = [i for i in z.infolist() if i.filename.startswith(PREFIX)]
        whole = {}                                                 # file name -> [(piece number, size)]
        for i in data:
            n = i.filename[len(PREFIX):]
            stem, dot, tail = n.rpartition(".")
            if dot and tail.startswith("piece") and tail[5:].isdigit():
                whole.setdefault(stem, []).append((int(tail[5:]), i.file_size))
            else:
                whole.setdefault(n, []).append((-1, i.file_size))
        for n, ps in whole.items():
            ps.sort()
            if [k for k, _ in ps] not in ([-1], list(range(len(ps)))):
                bad.append("%s: pieces are not 000, 001, ... without gaps" % n)
        for i in z.infolist():
            if i.file_size >= M32 or i.compress_size >= M32:
                bad.append("%s: an entry of 4 GiB or more (%d bytes); Android's signature check cannot read it" % (i.filename, i.file_size))
        for i in data:
            with open(a.apk, "rb") as f:
                f.seek(i.header_offset); lh = f.read(30)
                off = i.header_offset + 30 + struct.unpack("<HH", lh[26:30])[0] + struct.unpack("<HH", lh[26:30])[1]
            if i.compress_type != 0 or off % ALIGN_DATA:
                bad.append("%s: compressed or not at a multiple of %d (offset %d)" % (i.filename, ALIGN_DATA, off))
        if a.data:
            for n, ps in whole.items():
                p = os.path.join(a.data, n)
                if not os.path.isfile(p) or os.path.getsize(p) != sum(sz for _, sz in ps):
                    bad.append("%s: not the size of the file in %s" % (n, a.data))
            missing = [n for n, _ in data_files(a.data) if n not in whole]
            if missing:
                bad.append("data files not in the package: %s" % missing[:5])
    size = os.path.getsize(a.apk)
    print("verify: %d bytes, %d entries (%d data files in %d entries, %d bytes; largest entry %d bytes), %s, read back in %d s: %s" % (
        size, len(names), len(whole), len(data), sum(i.file_size for i in data), max(i.file_size for i in z.infolist()), "ZIP64" if size > M32 else "plain ZIP", time.time() - t0,
        "every entry signed and intact" if not bad else "PROBLEMS"))
    for b in bad[:20]:
        print("  " + b)
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build"); b.add_argument("--base", required=True); b.add_argument("--data", required=True)
    b.add_argument("--key", required=True); b.add_argument("--cert", required=True); b.add_argument("--out", required=True)
    b.add_argument("--piece", type=int, default=PIECE, help="largest data entry in bytes; bigger files are split (default 1 GiB)")
    v = sub.add_parser("verify"); v.add_argument("apk"); v.add_argument("--cert"); v.add_argument("--data")
    a = ap.parse_args()
    sys.exit(build(a) if a.cmd == "build" else verify(a))


if __name__ == "__main__":
    main()
