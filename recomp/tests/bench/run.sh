#!/usr/bin/env bash
# Speed of recompiled code, on a test program (NOT the game): nine small workloads of the kind a game runs all
# the time. Builds the Windows program, recompiles it in several ways, runs each one three times and prints the
# best time of each workload. On an x86-64 machine the ORIGINAL machine code of the program is run as well
# (native_runner), which gives the speed to compare with. The results of every run must be the ones the original
# code gives (sums.txt, recorded from it); a different result fails the script.
#   run.sh <work dir>
set -euo pipefail
W="$(mkdir -p "$1" && cd "$1" && pwd)"
HERE="$(cd "$(dirname "$0")" && pwd)"; R="$(realpath "$HERE/../..")"; RT="$R/runtime"
CCX="${CC:-cc}"
ARCH="$(uname -m)"
if python3 -c "import ziglang" 2> /dev/null; then ZIG="python3 -m ziglang cc"; else ZIG="zig cc"; fi
# The translated C is compiled with clang, as the Android package is (NDK clang); LCC=cc uses the machine's compiler.
LCC="${LCC:-$ZIG}"
CF="-O1 -w -fno-strict-aliasing -fwrapv -ffp-contract=off"
echo "machine: $ARCH, $(nproc) cores; translated C compiled by: $($LCC --version | head -1); runtime by: $($CCX --version | head -1)"
cd "$W"
$ZIG -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector -fno-sanitize=undefined \
  -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 -o bench.exe "$HERE/main.c" "$R/tests/src/mini.c" -lkernel32
mkdir -p rt
for f in rt.c rt_diag.c win32.c $(cd "$RT" && ls win32_ext*.c) gl_host.c gl_thunks.c vk_bridge.c win32_recomp.c main_cli.c blob.S; do
  $CCX $CF -I "$RT" -DPE_PATH="\"$W/bench.exe\"" -c "$RT/$f" -o "rt/${f%.*}.o" &
  [ "$(jobs -r | wc -l)" -ge "$(nproc)" ] && wait -n
done
wait
# name : lifter option : extra compiler flags (comma separated)
#   structure   every register use goes to the CPU structure, and on ARM every memory access keeps the x86 order
#               between threads (how the recompiler worked before 19/11/2026, apart from the cheaper calls and checks)
#   all-ordered registers in local variables, every memory access ordered (ARM only: on x86 it is the same as local)
#   local       what the game is built with: registers in local variables; on ARM the stack slots of push/pop/call,
#               floats, vectors and REP MOVS/STOS are plain accesses, the rest is ordered
#   check       as local, and the program stops if a register was changed and not written back before a call
#   no-ordering no ordering at all (ARM only; NOT safe for programs with threads: only shows what the ordering costs)
ALL="-DRT_STACK_ORDERED,-DRT_VECTOR_ORDERED,-DRT_STRING_ORDERED"
VARIANTS="structure:mem:$ALL local:local: check:check:"
[ "$ARCH" != x86_64 ] && VARIANTS="structure:mem:$ALL all-ordered:local:$ALL local:local: check:check: no-ordering:local:-DRT_NO_TSO"
for v in $VARIANTS; do
  name=${v%%:*}; rest=${v#*:}; regs=${rest%%:*}; extra=$(echo "${rest#*:}" | tr ',' ' ')
  rm -rf "l-$name"; python3 "$R/lifter/lift.py" bench.exe --out "l-$name" --quiet --regs "$regs"
  mkdir -p "o-$name"
  for f in "l-$name"/*.c; do $LCC $CF $extra -I "$RT" -I "l-$name" -c "$f" -o "o-$name/$(basename "$f").o"; done
  $CCX -o "bench-$name" "o-$name"/*.o rt/*.o -lpthread -lm -ldl
  echo "$name: $(python3 -c "import json,sys; r=json.load(open(sys.argv[1])); print('%d functions, %d with the registers in local variables; machine code of the translated functions: %s bytes' % (r['functions'], r['functions_with_local_registers'], sys.argv[2]))" "l-$name/report.json" "$(size "o-$name"/lift_*.o | awk 'NR>1 {s+=$1} END {print s}')")"
done
RUNS=""
if [ "$ARCH" = x86_64 ]; then
  $CCX -O1 -w -I "$RT" -o native_runner "$R/tests/native_runner.c" "$RT/rt.c" "$RT/win32.c" "$RT/vk_bridge.c" -lpthread -lm -ldl
  for i in 1 2 3; do ./native_runner bench.exe > "out-original-$i.txt"; done
  RUNS="original"
fi
for v in $VARIANTS; do
  name=${v%%:*}
  for i in 1 2 3; do "./bench-$name" > "out-$name-$i.txt" 2> "err-$name-$i.txt" || { echo "$name: run $i stopped: $(tail -n 2 "err-$name-$i.txt")"; }; done
  RUNS="$RUNS $name"
done
python3 - "$HERE/sums.txt" $RUNS <<'PY'
import sys
want = [l.strip() for l in open(sys.argv[1]) if l.startswith("sum")]
names = sys.argv[2:]
best, bad = {}, []
for n in names:
    best[n] = {}
    for i in (1, 2, 3):
        lines = [l.strip() for l in open("out-%s-%d.txt" % (n, i))]
        if [l for l in lines if l.startswith("sum")] != want:
            bad.append("%s run %d" % (n, i))
        for l in lines:
            if l.startswith("time"):
                _t, w, us = l.split()
                best[n][w] = min(best[n].get(w, 1 << 60), int(us))
order = [l.split()[1] for l in want]
print()
print("best of three runs, milliseconds (test program, not the game)")
print("%-14s" % "workload" + "".join("%21s" % n for n in names))
for w in order:
    print("%-14s" % w + "".join("%21.1f" % (best[n].get(w, 0) / 1000.0) for n in names))
print("%-14s" % "all nine" + "".join("%21.1f" % (sum(best[n].get(w, 0) for w in order) / 1000.0) for n in names))
if "structure" in names and "local" in names:
    print()
    print("registers in local variables against registers in the structure: " + ", ".join(
        "%s %.2fx" % (w, best["structure"][w] / max(1, best["local"][w])) for w in order))
if "original" in names:
    print("recompiled (local) against the original x86 machine code:         " + ", ".join(
        "%s %.2fx" % (w, best["local"][w] / max(1, best["original"][w])) for w in order))
print()
if bad:
    print("RESULT: DIFFERENT RESULTS in " + ", ".join(bad))
    sys.exit(1)
print("RESULT: every run gave the results of the original code (%d runs of %d workloads)" % (3 * len(names), len(order)))
PY
