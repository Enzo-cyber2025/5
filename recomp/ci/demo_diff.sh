#!/usr/bin/env bash
# Bit-for-bit comparison of the game's own functions: original machine code against the recompiled code.
#   demo_diff.sh record <out dir> [states per function]   x86-64 runner: every function of the executable is run
#                                                         as the ORIGINAL machine code; a record of digests is written
#   demo_diff.sh replay <record dir> <report dir>         ARM64 runner: the executable is recompiled to C, compiled
#                                                         for this processor, and the same calls are made and compared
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
  REC="$2"; OUT="$3"; W="$RUNNER_TEMP/diff-work"; rm -rf "$W"; mkdir -p "$W" "$OUT"; J="$(nproc)"
  [ -f "$REC/native.txt" ] && cp "$REC/native.txt" "$OUT/original.txt"
  if [ ! -f "$REC/game.vec" ]; then echo "nothing to compare: no record of the original" | tee "$OUT/compare-strict.txt"; exit 1; fi
  t0=$(date +%s)
  python3 recomp/lifter/lift.py "$EXE" --out "$W/l" --chunk 300 --quiet > "$W/lift.log" 2>&1 || { echo "recompiler failed: $(tail -2 "$W/lift.log")" | tee "$OUT/compare-strict.txt"; exit 1; }
  echo "recompiled to C in $(( $(date +%s) - t0 )) s: $(ls "$W"/l/lift_*.c | wc -l) files"
  CF="-O1 -g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -foptimize-sibling-calls -w"
  rc=0
  # strict: every load of the original is performed (rt.h, RT_STRICT_LOADS). plain: the flags the game itself is built with.
  # flags: an experiment, not what the game is built with: the MXCSR status bits taken from the processor (rt.h, RT_HOST_FPFLAGS).
  for m in strict plain flags; do
    X=""; [ "$m" = strict ] && X="-DRT_STRICT_LOADS"; [ "$m" = flags ] && X="-DRT_STRICT_LOADS -DRT_HOST_FPFLAGS"
    O="$W/o-$m"; mkdir -p "$O"; t0=$(date +%s)
    ( cd "$W/l" && ls lift_*.c | xargs -P "$J" -I{} sh -c "cc $CF $X -I '$RT' -I . -c {} -o '$O'/{}.o 2> '$O'/{}.err || echo {} >> '$O'/fails.txt" )
    R="$OUT/compare-$m.txt"
    {
      echo "build ($m): cc $CF $X"
      echo "recompiled code: $(ls "$O"/*.o 2>/dev/null | wc -l) objects compiled in $(( $(date +%s) - t0 )) s by $(cc --version | head -1) for $(uname -m)"
      echo "processor: $(lscpu | grep -m1 'Model name' | sed 's/.*: *//'), $J cores"
    } | tee "$R"
    if [ -f "$O/fails.txt" ]; then echo "files that did not compile: $(wc -l < "$O/fails.txt")" | tee -a "$R"; rc=1; continue; fi
    if ! cc $CF $X -I "$RT" -I "$DF" -I "$W/l" -o "$W/replay-$m" "$DF/diff_replay.c" "$O"/*.o "$W/l/table.c" "$RT/rt.c" -lpthread -lm > "$W/link.err" 2>&1; then
      { echo "link failed:"; head -20 "$W/link.err"; } | tee -a "$R"; rc=1; continue
    fi
    t0=$(date +%s)
    "$W/replay-$m" "$EXE" "$REC/game.vec" "$OUT/differences-$m.txt" 2>&1 | tee -a "$R"
    r=${PIPESTATUS[0]}
    echo "comparison time: $(( $(date +%s) - t0 )) s" | tee -a "$R"
    grep -q '^RESULT' "$R" || { echo "the comparison did not finish (exit $r)" | tee -a "$R"; rc=1; }
    [ "$m" = strict ] && [ "$r" != 0 ] && rc=1
    rm -rf "$O" "$W/replay-$m"
  done
  rm -rf "$W"
  exit "$rc"
fi
echo "usage: $0 record|replay ..."; exit 64
