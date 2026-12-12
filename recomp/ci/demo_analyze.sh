#!/usr/bin/env bash
# Runs the static recompiler over the demo executables and writes text reports only.
set -uo pipefail
OUT="$RUNNER_TEMP/demo-report"; mkdir -p "$OUT"
# Stops seen on Android (where the package has no instruction bytes): the saved report of each one is
# matched against the executable here, a short listing of the function and of its callers.
for crash in recomp/ci/demo_crash_*.txt; do
  [ -f "$crash" ] && [ -f demo-exe/eurotrucks2_x64.exe ] || continue
  n="$(basename "$crash" .txt)"
  { echo "from $crash:"; head -3 "$crash"; python3 recomp/ci/demo_crashsite.py demo-exe/eurotrucks2_x64.exe "$crash" 140 2>&1 | head -420; } | cut -c1-200 > "$OUT/crashsite-${n#demo_crash_}.txt"
done
for arch in x64; do
  exe="demo-exe/eurotrucks2_${arch}.exe"
  [ -f "$exe" ] || continue
  {
    echo "file: eurotrucks2.exe (${arch}), official ETS2 demo"
    echo "bytes: $(stat -c %s "$exe")"
    echo "sha256: $(sha256sum "$exe" | cut -d' ' -f1)"
  } > "$OUT/exe-${arch}.txt"
  # Which graphics interfaces does this executable know? (names of libraries and of entry points only)
  {
    echo "graphics interfaces named inside the executable (count of text matches):"
    for w in opengl32.dll d3d11.dll d3d9.dll d3d12.dll dxgi.dll vulkan-1.dll vkCreateInstance vkCreateDevice wglCreateContext D3D11CreateDevice Direct3DCreate9 D3D12CreateDevice; do
      n=$( { strings -a -n 6 "$exe"; strings -a -n 6 -e l "$exe"; } | grep -c -i -F "$w")
      echo "  $w: $n"
    done
    echo "renderer names the -rdevice option accepts, as far as the text shows:"
    { strings -a -n 2 "$exe"; strings -a -n 2 -e l "$exe"; } | grep -x -i -E 'gl|dx9|dx11|dx12|vulkan|vk|opengl|directx|null' | sort | uniq -c | sed 's/^/  /'
    echo "text mentioning vulkan (first 10):"
    { strings -a -n 6 "$exe"; strings -a -n 6 -e l "$exe"; } | grep -i vulkan | head -10 | cut -c1-120 | sed 's/^/  /'
  } >> "$OUT/exe-${arch}.txt" 2>&1
  cat "$OUT/exe-${arch}.txt"
  # The game's own renderer: the C++ classes of the executable that belong to drawing (names, base classes, tables of
  # virtual functions). Text only; the start of a renderer written by hand (see ci/render_map.py).
  python3 recomp/ci/render_map.py rtti "$exe" "$OUT" 2>&1 | tail -n 5
  head -n 8 "$OUT/render-classes.txt" 2>/dev/null
  /usr/bin/time -v python3 recomp/lifter/lift.py "$exe" --out "$RUNNER_TEMP/lift-${arch}" --stats-only \
    > "$OUT/lift-${arch}.log" 2> "$OUT/lift-${arch}.err"
  echo "lift exit $?" | tee -a "$OUT/lift-${arch}.log"
  tail -c 3000 "$OUT/lift-${arch}.err"
  cp "$RUNNER_TEMP/lift-${arch}/report.json" "$OUT/report-${arch}.json" 2>/dev/null || true
  head -c 4000 "$OUT/report-${arch}.json" 2>/dev/null
done
# The game's own libraries that are recompiled into the same binary (see demo_libs.sh): the same count, with the
# full list of what is not translated (the build log keeps only the first twelve names).
for lib in fmod fmodstudio; do
  f="demo-exe/$lib.dll"
  [ -f "$f" ] || { echo "library $lib.dll: not among the extracted files" > "$OUT/lift-$lib.log"; continue; }
  python3 recomp/lifter/lift.py "$f" --out "$RUNNER_TEMP/lift-$lib" --stats-only > "$OUT/lift-$lib.log" 2> "$OUT/lift-$lib.err"
  echo "lift exit $?" | tee -a "$OUT/lift-$lib.log"
  grep -E '"(functions|instructions|instructions_translated|translated_pct)"|^unsupported' "$OUT/lift-$lib.log" | cut -c1-3000
done
exit 0
