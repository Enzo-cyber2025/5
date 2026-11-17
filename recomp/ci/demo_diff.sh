#!/usr/bin/env bash
# Bit-for-bit comparison of the game's own functions: original machine code against the recompiled code.
#   demo_diff.sh record <out dir> [states per function]   x86-64 runner: every function of the executable is run
#                                                         as the ORIGINAL machine code; a record of digests is written
#   demo_diff.sh replay <record dir> <report dir>         ARM64 runner: the same calls on the RECOMPILED code
#                                                         (objects in $RUNNER_TEMP/lift, see demo_build.sh), compared
# The record holds digests only (16 bits per register, 64 bits for memory): nothing of the game leaves the runner.
set -uo pipefail
TOP="$PWD"; RT="$TOP/recomp/runtime"; DF="$TOP/recomp/diff"; EXE="$TOP/demo-exe/eurotrucks2_x64.exe"
mode="$1"
if [ "$mode" = record ]; then
  OUT="$2"; SEEDS="${3:-8}"; mkdir -p "$OUT"; W="$(mktemp -d)"
  python3 recomp/lifter/lift.py "$EXE" --out "$W/s" --stats-only --quiet > /dev/null || { echo "function list: failed"; exit 1; }
  python3 -c "import json,sys; print('\n'.join(sorted(json.load(open(sys.argv[1])))))" "$W/s/meta.json" > "$W/funcs.txt"
  cc -O1 -w -I "$RT" -I "$DF" -o "$W/diff_native" "$DF/diff_native.c" "$RT/rt.c" -lpthread -lm || exit 1
  {
    echo "executable: $(stat -c %s "$EXE") bytes, sha256 $(sha256sum "$EXE" | cut -d' ' -f1)"
    echo "processor: $(grep -m1 'model name' /proc/cpuinfo | sed 's/.*: //'), $(nproc) cores"
    echo "functions listed by the recompiler: $(wc -l < "$W/funcs.txt")"
  } | tee "$OUT/native.txt"
  "$W/diff_native" "$EXE" "$W/funcs.txt" "$OUT/game.vec" "$SEEDS" 2>&1 | tee -a "$OUT/native.txt"
  rc=${PIPESTATUS[0]}
  echo "record: $(stat -c %s "$OUT/game.vec" 2>/dev/null || echo 0) bytes" | tee -a "$OUT/native.txt"
  rm -rf "$W"
  exit "$rc"
fi
if [ "$mode" = replay ]; then
  REC="$2"; OUT="$3"; L="$RUNNER_TEMP/lift"; W="$(mktemp -d)"; mkdir -p "$OUT"
  [ -f "$REC/native.txt" ] && cp "$REC/native.txt" "$OUT/original.txt"
  if [ ! -f "$L/objects.ok" ] || [ ! -f "$REC/game.vec" ]; then echo "nothing to compare: objects or record missing" | tee "$OUT/compare.txt"; exit 1; fi
  {
    echo "recompiled code: $(ls "$L"/*.o | wc -l) objects compiled by $(cc --version | head -1) for $(uname -m)"
    echo "processor: $(lscpu | grep -m1 'Model name' | sed 's/.*: *//'), $(nproc) cores"
  } | tee "$OUT/compare.txt"
  cc -O1 -w -I "$RT" -I "$DF" -I "$L" -o "$W/replay" "$DF/diff_replay.c" "$L"/*.o "$L/table.c" "$RT/rt.c" -lpthread -lm > "$W/link.err" 2>&1 \
    || { echo "link failed:"; head -20 "$W/link.err"; } | tee -a "$OUT/compare.txt"
  [ -x "$W/replay" ] || exit 1
  "$W/replay" "$EXE" "$REC/game.vec" "$OUT/differences.txt" 2>&1 | tee -a "$OUT/compare.txt"
  rc=${PIPESTATUS[0]}
  rm -rf "$W"
  exit "$rc"
fi
echo "usage: $0 record|replay ..."; exit 64
