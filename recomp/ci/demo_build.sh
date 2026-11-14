#!/usr/bin/env bash
# Recompiles the whole demo executable to C, compiles that C for this machine (ARM64 on the
# CI runner), links it with the runtime and starts it to see how far it gets. Only text
# reports leave the runner; the generated C and the binary are derived from the game and
# are never uploaded.
set -uo pipefail
OUT="$RUNNER_TEMP/demo-build-report"; mkdir -p "$OUT"
EXE="$PWD/demo-exe/eurotrucks2_x64.exe"; L="$RUNNER_TEMP/lift"; RT="$PWD/recomp/runtime"
J="$(nproc)"
{
  echo "machine: $(uname -m), $J cores, $(cc --version | head -1)"
  t0=$(date +%s)
  python3 recomp/lifter/lift.py "$EXE" --out "$L" --chunk 300 --quiet
  echo "lift exit: $? in $(( $(date +%s) - t0 )) s"
  echo "generated C files: $(ls "$L"/lift_*.c | wc -l)"
  echo "generated C bytes: $(cat "$L"/lift_*.c "$L"/table.c "$L"/funcs.h | wc -c)"
} 2>&1 | tee "$OUT/build.log"
cd "$L"
t0=$(date +%s)
ls lift_*.c table.c | xargs -P "$J" -I{} sh -c \
  "timeout 2400 cc -O0 -g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -w -I '$RT' -I . -c {} -o {}.o 2> {}.err || echo {} >> fails.txt"
{
  echo "compile time: $(( $(date +%s) - t0 )) s"
  echo "objects: $(ls *.o 2>/dev/null | wc -l)"
  echo "files that failed to compile: $( [ -f fails.txt ] && wc -l < fails.txt || echo 0 )"
  if [ -f fails.txt ]; then
    for f in $(head -5 fails.txt); do echo "--- $f"; grep -m 6 "error" "$f.err" | cut -c1-300; done
    grep -h "error:" *.err | sed 's/^[^:]*:[0-9]*:[0-9]*: //' | cut -c1-120 | sort | uniq -c | sort -rn | head -15
  fi
} 2>&1 | tee -a "$OUT/build.log"
if [ ! -f fails.txt ]; then
  t0=$(date +%s)
  cc -O1 -w -I "$RT" -I . -DPE_PATH="\"$EXE\"" -o demo.bin *.o "$RT"/rt.c "$RT"/win32.c "$RT"/vk_bridge.c "$RT"/win32_recomp.c "$RT"/main_cli.c "$RT"/blob.S \
    -lpthread -lm -ldl > link.err 2>&1
  {
    echo "link exit: $? in $(( $(date +%s) - t0 )) s"
    head -c 1500 link.err
    [ -f demo.bin ] && echo "recompiled binary: $(stat -c %s demo.bin) bytes, $(readelf -h demo.bin | grep Machine | sed 's/ *Machine: *//')"
  } 2>&1 | tee -a "$OUT/build.log"
  if [ -f demo.bin ]; then
    RECOMP_TRACE_IMPORTS=400 timeout 120 ./demo.bin > run.out 2> run.err
    {
      echo "run exit: $?"
      echo "--- Windows API calls made by the recompiled game before it stopped: $(grep -c '^\[api\]' run.err)"
      grep '^\[api\]' run.err | head -60
      echo "--- last lines"
      tail -c 600 run.out; echo; grep -v '^\[api\]' run.err | tail -5
    } 2>&1 | cut -c1-300 | tee "$OUT/run.log"
  fi
fi
exit 0
