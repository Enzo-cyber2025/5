#!/usr/bin/env bash
# Runs the static recompiler over the demo executables and writes text reports only.
set -uo pipefail
OUT="$RUNNER_TEMP/demo-report"; mkdir -p "$OUT"
for arch in x64; do
  exe="demo-exe/eurotrucks2_${arch}.exe"
  [ -f "$exe" ] || continue
  {
    echo "file: eurotrucks2.exe (${arch}), official ETS2 demo"
    echo "bytes: $(stat -c %s "$exe")"
    echo "sha256: $(sha256sum "$exe" | cut -d' ' -f1)"
  } > "$OUT/exe-${arch}.txt"
  cat "$OUT/exe-${arch}.txt"
  /usr/bin/time -v python3 recomp/lifter/lift.py "$exe" --out "$RUNNER_TEMP/lift-${arch}" --stats-only \
    > "$OUT/lift-${arch}.log" 2> "$OUT/lift-${arch}.err"
  echo "lift exit $?" | tee -a "$OUT/lift-${arch}.log"
  tail -c 3000 "$OUT/lift-${arch}.err"
  cp "$RUNNER_TEMP/lift-${arch}/report.json" "$OUT/report-${arch}.json" 2>/dev/null || true
  head -c 4000 "$OUT/report-${arch}.json" 2>/dev/null
done
exit 0
