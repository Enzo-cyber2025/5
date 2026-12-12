#!/usr/bin/env bash
# Data inside the package: builds a package with data files in it (android/game/embed_data.py), checks the
# package (ZIP structure read back by another ZIP reader, signature), then runs a recompiled Windows program
# that reads the files in many ways, once from ordinary files and once from inside the package. Both outputs
# must be equal, and the digests must be the ones computed here from the files.
# Rounds: "small" (a 5 MB file kept in 1 MiB pieces), "odd" (pieces of 1,000,000 bytes that start anywhere in
# the package, so views are copies), and with `big` a 4.4 GiB file in 1 GiB pieces, which makes the package a
# ZIP64 file.
#   run.sh <work dir> [big]
#   needs: pip install capstone==5.0.6 ziglang==0.13.0, openssl
set -euo pipefail
W="$(realpath -m "${1:-/tmp/recomp-embed}")"; BIG="${2:-}"; HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; LIFTER="$HERE/../../lifter"
EMBED="$HERE/../../android/game/embed_data.py"
rm -rf "$W"; mkdir -p "$W"
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector -fno-sanitize=undefined \
  -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 -o "$W/main.exe" "$HERE/main.c" "$HERE/../src/mini.c" -lkernel32
python3 "$LIFTER/lift.py" "$W/main.exe" --out "$W/lift" --quiet
cc -O1 -w -fno-strict-aliasing -fwrapv -ffp-contract=off -I "$RT" -I "$W/lift" -DPE_PATH="\"$W/main.exe\"" -o "$W/embed-test" "$W"/lift/*.c \
  "$RT"/rt.c "$RT"/rt_diag.c "$RT"/win32.c "$RT"/win32_ext*.c "$RT"/gl_host.c "$RT"/gl_thunks.c "$RT"/vk_bridge.c "$RT"/win32_recomp.c "$RT"/main_cli.c "$RT"/blob.S -lpthread -lm -ldl
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$W/key.pem" -out "$W/cert.pem" -days 30 -subj "/CN=recomp test" > /dev/null 2>&1
python3 - "$W" <<'PY'
import os, random, sys, zipfile
w = sys.argv[1]
with zipfile.ZipFile(os.path.join(w, "base.apk"), "w") as z:           # stands for what aapt2 makes: a manifest, resources, a library
    z.writestr(zipfile.ZipInfo("AndroidManifest.xml"), b"\x03\x00\x08\x00" + bytes(700), zipfile.ZIP_DEFLATED)
    z.writestr(zipfile.ZipInfo("resources.arsc"), bytes(range(256)) * 5, zipfile.ZIP_STORED)
    z.writestr(zipfile.ZipInfo("lib/arm64-v8a/libets2.so"), random.Random(1).randbytes(300000) + bytes(400000), zipfile.ZIP_DEFLATED)
    z.writestr(zipfile.ZipInfo("res/mipmap-xxxhdpi-v4/a-rather-long-name-so-that-the-manifest-line-must-be-wrapped-once.png"), b"png", zipfile.ZIP_STORED)
PY
round() {   # <name> <size of base.scs in bytes> <piece size> [alignment of the data in the package]
  local n="$1" size="$2" piece="$3" D="$W/$1/data" T="$W/$1"
  export EMBED_TEST_ALIGN="${4:-16384}"
  mkdir -p "$D/sub" "$D/bin/win_x64" "$T/plain/c" "$T/inside/c"
  python3 - "$D" "$size" "$piece" <<'PY'
import os, random, sys
d, size, piece = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
r = random.Random(7)
open(os.path.join(d, "def.scs"), "wb").write(r.randbytes(100000))
open(os.path.join(d, "sub", "beta.bin"), "wb").write(r.randbytes(300001))
open(os.path.join(d, "empty.bin"), "wb").close()
open(os.path.join(d, "bin", "win_x64", "not-data.exe"), "wb").write(b"x")       # the bin folder is not data
open(os.path.join(d, "locale.scs.part"), "wb").write(b"x")                      # nor is what a download left behind
with open(os.path.join(d, "base.scs"), "wb") as f:                              # mostly holes, with data at both ends, in the middle and around 4 GiB
    f.truncate(size)
    for at in [0, 65536 - 100, size // 2 - 5000, (1 << 32) - 3000, size - 200000] + [k * piece - 70000 for k in range(1, 9)] + [k * 1000000 - 500 for k in range(1, 4)]:
        if 0 <= at < size - 10000:
            f.seek(at); f.write(r.randbytes(min(150000, size - at)))
PY
  python3 "$EMBED" build --base "$W/base.apk" --data "$D" --key "$W/key.pem" --cert "$W/cert.pem" --out "$T/full.apk" --piece "$piece" | tee "$T/build.txt"
  grep -q "of the entries are pieces" "$T/build.txt" || { echo "no file was split into pieces"; return 1; }
  python3 "$EMBED" verify "$T/full.apk" --cert "$W/cert.pem" --data "$D" | tee "$T/verify.txt"
  grep -q "every entry signed and intact" "$T/verify.txt"
  if command -v unzip > /dev/null; then unzip -tq "$T/full.apk" | tail -1; fi          # a third ZIP reader
  if command -v jarsigner > /dev/null; then                                             # Java's own check of the JAR signature
    jarsigner -verify "$T/full.apk" > "$T/jarsigner.txt" 2>&1 || true
    if grep -q "^jar verified" "$T/jarsigner.txt"; then echo "jarsigner: jar verified"; else echo "jarsigner does not accept the signature:"; head -5 "$T/jarsigner.txt" | cut -c1-300; return 1; fi
  else echo "jarsigner: not on this machine"; fi
  mkdir "$T/plain/c/game"                                # as the app does it: links to the data entries, without bin and download leftovers
  for e in "$D"/*; do case "$(basename "$e")" in bin|*.part|*.ok|*.state|*.tmp) ;; *) ln -s "$e" "$T/plain/c/game/";; esac; done
  ln -s "$T/standins" "$T/inside/c/game"
  RECOMP_ROOT="$T/plain" "$W/embed-test" > "$T/plain.txt" 2> "$T/plain.err" || { echo "plain run failed"; tail -5 "$T/plain.err"; return 1; }
  RECOMP_LOG=2 RECOMP_ROOT="$T/inside" RECOMP_EMBED="$T/full.apk|assets/game/|$T/standins" "$W/embed-test" > "$T/inside.txt" 2> "$T/inside.err" || { echo "run with the data inside the package failed"; tail -5 "$T/inside.err"; return 1; }
  grep -h "RECOMP_EMBED" "$T/inside.err" | head -2
  grep -c "MapViewOfFile.*inside the package" "$T/inside.err" | sed 's/^/views of files inside the package: /' || true
  [ "$(du -sk "$T/standins" | cut -f1)" -lt 64 ] || { echo "the stand-ins take space on disk: $(du -sk "$T/standins")"; return 1; }
  python3 - "$D" "$T/plain.txt" <<'PY'
import os, sys
d, out = sys.argv[1], open(sys.argv[2]).read()
def fnv(p):
    h = 0xCBF29CE484222325
    size = os.path.getsize(p)
    if size > (64 << 20):
        return None                                   # the big round: too slow here; the two runs are still compared with each other
    for b in open(p, "rb").read():
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h
bad = 0
for n in ("def.scs", "sub/beta.bin", "base.scs"):
    p = os.path.join(d, n); want = fnv(p)
    line = " in a row: bytes %d digest %s" % (os.path.getsize(p), want) if want else " in a row: bytes %d digest " % os.path.getsize(p)
    if line not in out:
        print("the plain run did not read %s right (wanted:%s)" % (n, line)); bad = 1
if " same as in a row 0" in out or "open: ok 0" not in out or out.count("open: ok 1") != 6 or "view 0" in out or "whole 0" in out or "border0 view 1" not in out:
    print("the plain run is not as expected (mapped view or open results)"); bad = 1
sys.exit(bad)
PY
  if cmp "$T/plain.txt" "$T/inside.txt"; then echo "files test ($n, base.scs $size bytes in pieces of $piece, package $(stat -c %s "$T/full.apk") bytes): ok, $(wc -l < "$T/plain.txt") lines equal from ordinary files and from inside the package"
  else diff "$T/plain.txt" "$T/inside.txt" | head -20; return 1; fi
  rm -f "$T/full.apk" "$D/base.scs"
}
round small 5000000 1048576
round odd 5000000 1000000 4
if [ "$BIG" = big ]; then round big 4724464025 1073741824; fi
