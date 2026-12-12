#!/usr/bin/env bash
# Programa de teste (not the game): the app's data fetch (android/game/fetch_files.c) on made-up files.
#   run.sh <work dir>
# Pieces of several sizes, files of one and of several pieces; the result must be byte for byte the files the pieces
# were cut from, after: one go; stops at many places; a source that gives up; a byte delivered wrong; a part file
# damaged on the device between two runs; a lost state file.
set -uo pipefail
W="$1"; HERE="$(cd "$(dirname "$0")" && pwd)"; G="$HERE/../../android/game"
rm -rf "$W"; mkdir -p "$W/src" "$W/orig"
cc -O2 -Wall -Wextra -I "$G" -o "$W/fetch_cli" "$HERE/fetch_cli.c" "$G/fetch_files.c" 2> "$W/cc.err"; echo "compiler exit $?, warnings: $(grep -c warning "$W/cc.err")"; head -5 "$W/cc.err"
[ -x "$W/fetch_cli" ] || { echo "RESULT fetch test: did not build"; exit 1; }
python3 - "$W" <<'PY'
import hashlib, os, random, sys
w = sys.argv[1]; random.seed(7)
PIECE = 3_000_000
files = [("small_a.scs", 12016), ("empty_tail.scs", PIECE), ("big.scs", 4 * PIECE + 775_113), ("small_b.scs", 1), ("two.scs", PIECE + 1)]
lines = []
for name, size in files:
    data = random.randbytes(size)
    open(os.path.join(w, "orig", name), "wb").write(data)
    if size <= PIECE:
        parts = [(name, data)]
    else:
        parts = [("%s.piece%03d" % (name, k), data[k * PIECE:(k + 1) * PIECE]) for k in range((size + PIECE - 1) // PIECE)]
    for asset, d in parts:
        open(os.path.join(w, "src", asset), "wb").write(d)
        lines.append("%s %d %s %s" % (hashlib.sha256(d).hexdigest(), len(d), asset, name))
open(os.path.join(w, "list.txt"), "w").write("\n".join(lines) + "\n")
print("made-up files: %d, pieces: %d, bytes: %d" % (len(files), len(lines), sum(s for _, s in files)))
PY
checks=0; wrong=0
same() {            # <dest dir> <what>
  local ok=1 f
  for f in "$W"/orig/*; do cmp -s "$f" "$1/$(basename "$f")" || ok=0; done
  [ -z "$(ls "$1" | grep -E '\.(part|state|tmp)$')" ] || ok=0
  checks=$((checks + 1))
  if [ "$ok" = 1 ]; then echo "ok: $2"; else echo "WRONG: $2"; wrong=$((wrong + 1)); ls -la "$1" | head -12; fi
}
C="$W/fetch_cli $W/list.txt $W/src"
$C "$W/d1" | sed 's/^/  /'; same "$W/d1" "in one go"
$C "$W/d1" | sed 's/^/  /'; same "$W/d1" "run again on finished files: nothing fetched"
checks=$((checks + 1)); [ "$($C "$W/d1" | grep -c '^result 0; .*delivered by the source in this run 0 bytes.*complete: yes')" = 1 ] && echo "ok: a second run fetches 0 bytes" || { echo "WRONG: a second run fetched bytes"; wrong=$((wrong + 1)); }
for at in 5000 3012016 3500000 6012016 7000000 9999999 12000000 15012017 15787130 15787131 18000000; do FETCH_STOP_AT=$at $C "$W/d2" > /dev/null 2>&1; done
$C "$W/d2" | sed 's/^/  /'; same "$W/d2" "stopped at 11 places (piece edges among them) and gone on"
FETCH_FAIL_AT=7654321 $C "$W/d3" | sed 's/^/  /'; $C "$W/d3" | sed 's/^/  /'; same "$W/d3" "the source gave up once in the middle of a piece"
FETCH_FLIP_AT=8000000 $C "$W/d4" | sed 's/^/  /'; same "$W/d4" "one byte delivered wrong: the piece is fetched again"
checks=$((checks + 1)); [ "$(FETCH_FLIP_AT=8000000 $C "$W/d4b" | sed -n 's/.*delivered by the source in this run \([0-9]*\) bytes.*/\1/p')" = "$(( $(cat "$W"/orig/* | wc -c) + 3000000 ))" ] && echo "ok: exactly one piece was fetched twice" || { echo "WRONG: not exactly one piece more"; wrong=$((wrong + 1)); }
FETCH_STOP_AT=10000000 $C "$W/d5" > /dev/null 2>&1
python3 - "$W/d5/big.scs.part" <<'PY'
import sys
f = open(sys.argv[1], "r+b"); f.seek(6_500_000); b = f.read(1); f.seek(6_500_000); f.write(bytes([b[0] ^ 1])); f.close()
PY
$C "$W/d5" | sed 's/^/  /'; same "$W/d5" "a byte of the part file changed on the device between two runs, in a piece not yet checked"
FETCH_STOP_AT=10000000 $C "$W/d6" > /dev/null 2>&1; rm -f "$W"/d6/*.state; $C "$W/d6" | sed 's/^/  /'; same "$W/d6" "the note of what was checked lost between two runs"
FETCH_STOP_AT=10000000 $C "$W/d7" > /dev/null 2>&1; echo 999999999 > "$W/d7/big.scs.state"; head -c 1000 /dev/urandom >> "$W/d7/big.scs.part"; $C "$W/d7" | sed 's/^/  /'; same "$W/d7" "a wrong note and bytes that do not belong at the end of the part"
python3 - "$W" <<'PY'
import os, sys
w = sys.argv[1]
d = bytearray(open(os.path.join(w, "src", "big.scs.piece002"), "rb").read()); d[5] ^= 1
os.makedirs(os.path.join(w, "badsrc"), exist_ok=True)
for n in os.listdir(os.path.join(w, "src")):
    os.link(os.path.join(w, "src", n), os.path.join(w, "badsrc", n)) if n != "big.scs.piece002" else open(os.path.join(w, "badsrc", n), "wb").write(d)
PY
out="$("$W/fetch_cli" "$W/list.txt" "$W/badsrc" "$W/d8")"; echo "  $out"
checks=$((checks + 1)); if echo "$out" | grep -q '^result -1: o trecho big.scs.piece002 chegou diferente' && [ ! -f "$W/d8/big.scs" ] && [ -f "$W/d8/small_a.scs" ]; then echo "ok: a piece that is wrong on the server is refused (3 tries), the file is not finished"; else echo "WRONG: a wrong piece was accepted"; wrong=$((wrong + 1)); fi
$C "$W/d8" | sed 's/^/  /'; same "$W/d8" "after that, with the right pieces: goes on and finishes"
echo "RESULT fetch test: $checks checks, $wrong wrong"
[ "$wrong" = 0 ]
