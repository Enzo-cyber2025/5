#!/usr/bin/env bash
# Bit-for-bit comparison (see diff_common.h) over the test programs of recomp/tests.
#   diff_tests.sh record <dir with clang-*/t*.exe> <out dir> [states per function]     x86-64 only: runs the original code
#   diff_tests.sh replay <out dir> <report.txt>                                        any processor: runs the recompiled code
#       DIFF_CF=-DRT_STRICT_LOADS: every load of the original is performed (see rt.h); without it the C compiler
#       leaves out loads whose value is not used, and a function that the original leaves through a fault there returns
# The out dir (programs + records) can be carried from an x86-64 machine to an ARM64 one.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; TOP="$(cd "$HERE/../.." && pwd)"; RT="$TOP/recomp/runtime"
PY="${PY:-python3}"; CC="${CC:-cc}"
mode="$1"
if [ "$mode" = record ]; then
  SRC="$2"; OUT="$3"; SEEDS="${4:-16}"; mkdir -p "$OUT"
  $CC -O1 -w -I "$RT" -I "$HERE" -o "$OUT/diff_native" "$HERE/diff_native.c" "$RT/rt.c" -lpthread -lm || exit 1
  for exe in "$SRC"/clang-*/t*.exe; do
    name="$(basename "$(dirname "$exe")")__$(basename "$exe" .exe)"
    # a program that needs processor features this machine lacks cannot be run as the original here
    need="$(grep -o 'needs-cpu:[a-z0-9_ ]*' "$TOP/recomp/tests/src/$(basename "$exe" .exe).c" 2>/dev/null | head -1 | cut -d: -f2)"
    lack=""; for f in $need; do grep -m1 '^flags' /proc/cpuinfo | grep -qw "$f" || lack="$lack $f"; done
    if [ -n "$lack" ]; then echo "$name: left out, this processor lacks$lack"; continue; fi
    cp "$exe" "$OUT/$name.exe"
    rm -rf "$OUT/tmp"; $PY "$TOP/recomp/lifter/lift.py" "$exe" --out "$OUT/tmp" --stats-only --quiet > /dev/null
    $PY -c "import json,sys; print('\n'.join(sorted(json.load(open(sys.argv[1])))))" "$OUT/tmp/meta.json" > "$OUT/$name.funcs"
    "$OUT/diff_native" "$exe" "$OUT/$name.funcs" "$OUT/$name.vec" "$SEEDS" > "$OUT/$name.native.txt" || { echo "$name: the original could not be run"; rm -f "$OUT/$name.vec"; fail=1; }
    echo "$name: $(head -1 "$OUT/$name.native.txt" | sed 's/.*processor: //')"
  done
  rm -rf "$OUT/tmp" "$OUT/diff_native"
  exit "${fail:-0}"
fi
if [ "$mode" = replay ]; then
  OUT="$2"; REP="$3"; W="$(mktemp -d)"; : > "$REP"
  # -foptimize-sibling-calls: a jump from one function into another stays a jump (gcc only does that from -O2 on)
  CF="-O1 -g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -foptimize-sibling-calls -w ${DIFF_CF:-}"
  strict=0; case "${DIFF_CF:-}" in *RT_STRICT_LOADS*) strict=1;; esac
  tot_same=0; tot_differ=0; tot_sa=0; tot_sd=0; tot_sm=0; progs=0; bad=0
  printf '%-22s %10s %10s %12s %12s\n' "program" "identical" "DIFFERENT" "both stop" "ONLY ORIG." | tee -a "$REP"
  for exe in "$OUT"/*.exe; do
    name="$(basename "$exe" .exe)"
    [ -f "$OUT/$name.vec" ] || continue
    rm -rf "$W/l"; $PY "$TOP/recomp/lifter/lift.py" "$exe" --out "$W/l" --quiet > /dev/null
    if ! $CC $CF -I "$RT" -I "$HERE" -I "$W/l" -o "$W/replay" "$HERE/diff_replay.c" "$W"/l/lift_*.c "$W/l/table.c" "$RT/rt.c" -lpthread -lm 2> "$W/cc.err"; then
      echo "$name: does not compile: $(head -2 "$W/cc.err")" | tee -a "$REP"; bad=$((bad + 1)); continue
    fi
    "$W/replay" "$exe" "$OUT/$name.vec" "$W/detail.txt" > "$W/out.txt" 2>&1
    r="$(grep '^RESULT' "$W/out.txt")"
    grep -E '^calls left out|^  [a-z].* -> ' "$W/out.txt" | grep -vE '^  (returned +-> returned|invalid memory access +-> invalid memory access|call into the operating system +-> call into the operating system) ' > "$W/odd.txt" || true
    if [ -z "$r" ]; then echo "$name: the comparison did not finish: $(tail -1 "$W/out.txt")" | tee -a "$REP"; bad=$((bad + 1)); continue; fi
    same=$(echo "$r" | sed 's/.* same=\([0-9]*\).*/\1/'); differ=$(echo "$r" | sed 's/.* differ=\([0-9]*\).*/\1/')
    sa=$(echo "$r" | sed 's/.* stop_agree=\([0-9]*\).*/\1/'); sd=$(echo "$r" | sed 's/.* stop_differ=\([0-9]*\).*/\1/'); sm=$(echo "$r" | sed 's/.* smashed=\([0-9]*\).*/\1/')
    printf '%-22s %10s %10s %12s %12s\n' "$name" "$same" "$differ" "$sa" "$sd" | tee -a "$REP"
    [ -s "$W/detail.txt" ] && head -12 "$W/detail.txt" | sed 's/^/      /' | tee -a "$REP"
    [ "$differ" = 0 ] && [ "$sd" = 0 ] || sed 's/^/      /' "$W/odd.txt" | tee -a "$REP"
    tot_same=$((tot_same + same)); tot_differ=$((tot_differ + differ)); tot_sa=$((tot_sa + sa)); tot_sd=$((tot_sd + sd)); tot_sm=$((tot_sm + sm)); progs=$((progs + 1))
    if [ "$differ" != 0 ]; then bad=$((bad + 1)); elif [ "$sd" != 0 ] && [ "$strict" = 1 ]; then bad=$((bad + 1)); fi
  done
  printf '%-22s %10s %10s %12s %12s\n' "TOTAL ($progs programs)" "$tot_same" "$tot_differ" "$tot_sa" "$tot_sd" | tee -a "$REP"
  echo "build: $CC $CF" | tee -a "$REP"
  echo "processor of this run: $(uname -m). identical = the original returned and so did the recompiled code, with every compared bit equal;" | tee -a "$REP"
  echo "both stop = neither returned normally from that starting state; the two capital columns are disagreements." | tee -a "$REP"
  echo "calls where a function overwrote its own return address (original dies at its ret, recompiled returns; inherent, counted apart): $tot_sm" | tee -a "$REP"
  [ "$strict" = 1 ] || echo "this build lets the C compiler drop loads whose value is unused: ONLY ORIG. (a stack probe that faults in the original) is expected here and not counted as a failure; DIFFERENT is" | tee -a "$REP"
  echo "programs with a disagreement or that could not be compared: $bad" | tee -a "$REP"
  rm -rf "$W"
  if [ "$progs" = 0 ]; then echo "nothing was compared" | tee -a "$REP"; exit 1; fi
  [ "$bad" = 0 ]; exit $?
fi
echo "usage: $0 record|replay ..."; exit 64
