#!/usr/bin/env python3
"""Takes from the official demo installer only what the build needs, without downloading the 6 GB.

The installer is a zip: three Inno Setup slices stored as they are, and the small setup program.
The game's executables are the first files of slice 1 (before base_cfg.scs, see data/inno_data.c),
so the setup program and the first megabytes of slice 1 are asked for by position (HTTP ranges).
Slice 1 is written as a sparse file of its real length; innoextract then takes out the files that
lie in the part that is really there.

  lean_installer.py <url> <dest dir> [bytes of slice 1 to fetch]
Prints positions, sizes and times only.
"""
import os, struct, subprocess, sys, time, zlib

URL, DEST = sys.argv[1], sys.argv[2]
NEED = int(sys.argv[3]) if len(sys.argv) > 3 else 17208606 + (256 << 10)
PARTS = 6
os.makedirs(DEST, exist_ok=True)
T0 = time.time()
def say(*a): print("[installer %4d s]" % (time.time() - T0), *a, flush=True)

def fetch(a, b):
    """bytes a..b-1 of the installer"""
    for attempt in range(4):
        r = subprocess.run(["curl", "-sS", "--fail", "-L", "--connect-timeout", "30", "--max-time", "600",
                            "-r", "%d-%d" % (a, b - 1), URL], capture_output=True)
        if r.returncode == 0 and len(r.stdout) == b - a: return r.stdout
        detail = r.stderr.decode("utf-8", "replace").strip().replace("\n", " ")[:240]
        say("range %d-%d: curl exit %d, %d of %d bytes%s, again" % (a, b - 1, r.returncode, len(r.stdout), b - a, "; " + detail if detail else ""))
        time.sleep(5 * (attempt + 1))
    sys.exit("the installer could not be read at %d-%d" % (a, b - 1))

def total_size():
    if URL.startswith("file://"): return os.path.getsize(URL[7:])
    r = subprocess.run(["curl", "-sSI", "-L", "--connect-timeout", "30", "--max-time", "60", URL], capture_output=True, text=True)
    n = [l.split(":", 1)[1].strip() for l in r.stdout.splitlines() if l.lower().startswith("content-length:")]
    if not n: sys.exit("the server did not state the installer's size")
    return int(n[-1])

SIZE = total_size()
say("installer: %d bytes" % SIZE)
tail_at = max(0, SIZE - (4 << 20)); tail = fetch(tail_at, SIZE)
e = tail.rfind(b"PK\x05\x06")
if e < 0: sys.exit("no end-of-archive record")
n_ent, cd_size, cd_at = struct.unpack_from("<HII", tail, e + 10)
loc = tail.rfind(b"PK\x06\x07", 0, e)
if loc >= 0 and (cd_at == 0xFFFFFFFF or cd_size == 0xFFFFFFFF or n_ent == 0xFFFF):
    z64_at = struct.unpack_from("<Q", tail, loc + 8)[0]
    z = tail[z64_at - tail_at:] if z64_at >= tail_at else fetch(z64_at, z64_at + 56)
    if z[:4] != b"PK\x06\x06": sys.exit("bad zip64 record")
    n_ent, cd_size, cd_at = struct.unpack_from("<QQQ", z, 32)
cd = tail[cd_at - tail_at: cd_at - tail_at + cd_size] if cd_at >= tail_at else fetch(cd_at, cd_at + cd_size)
entries, p = [], 0
for _ in range(n_ent):
    if cd[p:p + 4] != b"PK\x01\x02": sys.exit("bad directory entry")
    method, = struct.unpack_from("<H", cd, p + 10)
    csize, usize, n, m, k = struct.unpack_from("<IIHHH", cd, p + 20)
    lho, = struct.unpack_from("<I", cd, p + 42)
    name = cd[p + 46: p + 46 + n].decode("utf-8", "replace"); x = cd[p + 46 + n: p + 46 + n + m]; q = 0
    while q + 4 <= len(x):
        tag, ln = struct.unpack_from("<HH", x, q)
        if tag == 1:
            f = q + 4
            if usize == 0xFFFFFFFF: usize, = struct.unpack_from("<Q", x, f); f += 8
            if csize == 0xFFFFFFFF: csize, = struct.unpack_from("<Q", x, f); f += 8
            if lho == 0xFFFFFFFF: lho, = struct.unpack_from("<Q", x, f); f += 8
        q += 4 + ln
    entries.append((name, method, csize, usize, lho)); p += 46 + n + m + k
    say("entry: %s, method %d, %d -> %d bytes, at %d" % (name, method, csize, usize, lho))

def data_start(lho):
    h = tail[lho - tail_at: lho - tail_at + 30] if lho >= tail_at else fetch(lho, lho + 30)
    if h[:4] != b"PK\x03\x04": sys.exit("bad local header")
    n, m = struct.unpack_from("<HH", h, 26)
    return lho + 30 + n + m

exe = [x for x in entries if x[0].lower().endswith(".exe")]
s1 = [x for x in entries if x[0].lower().endswith("-1.bin")]
if len(exe) != 1 or len(s1) != 1: sys.exit("the installer does not look as expected (setup program: %d, slice 1: %d)" % (len(exe), len(s1)))
name, method, csize, usize, lho = exe[0]
ds = data_start(lho)
raw = tail[ds - tail_at: ds - tail_at + csize] if ds >= tail_at else fetch(ds, ds + csize)
if method == 8: raw = zlib.decompress(raw, -15)
elif method != 0: sys.exit("setup program packed in a way this script does not read (%d)" % method)
if len(raw) != usize or raw[:2] != b"MZ": sys.exit("setup program: %d bytes instead of %d" % (len(raw), usize))
open(os.path.join(DEST, os.path.basename(name)), "wb").write(raw)
say("setup program: %s, %d bytes" % (os.path.basename(name), len(raw)))

name, method, csize, usize, lho = s1[0]
if method != 0: sys.exit("slice 1 is not stored as it is (method %d)" % method)
ds = data_start(lho); need = min(NEED, usize)
step = -(-need // PARTS); ranges = [(ds + i, ds + min(i + step, need)) for i in range(0, need, step)]
t1 = time.time()
# Keep the requests sequential: the publisher's CDN rejected several simultaneous range reads.
parts = [fetch(*r) for r in ranges]
head = b"".join(parts)
say("slice 1: first %d of %d bytes in %d s (%d range requests)" % (len(head), usize, time.time() - t1, len(ranges)))
if head[:8] != b"idska32\x1a": sys.exit("slice 1 does not start as an Inno Setup slice")
path = os.path.join(DEST, os.path.basename(name))
with open(path, "wb") as f: f.write(head); f.truncate(usize)
say("slice 1 written sparse: %d bytes long, %d really there" % (os.path.getsize(path), len(head)))
