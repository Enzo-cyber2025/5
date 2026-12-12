#!/usr/bin/env bash
# Controller test: recompiles a small Windows program that reads a controller through XInput and
# checks what the runtime's XInput (win32_ext7.c) answers with and without a controller.
#   run.sh <work dir>      needs: pip install capstone==5.0.6 ziglang==0.13.0
set -euo pipefail
W="$(realpath -m "${1:-/tmp/recomp-pad}")"; HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; LIFTER="$HERE/../../lifter"
rm -rf "$W"; mkdir -p "$W"
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector -fno-sanitize=undefined \
  -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 -o "$W/main.exe" "$HERE/main.c" "$HERE/../src/mini.c" -lkernel32
python3 "$LIFTER/lift.py" "$W/main.exe" --out "$W/lift" --quiet
cc -O1 -w -fno-strict-aliasing -fwrapv -ffp-contract=off -I "$RT" -I "$W/lift" -DPE_PATH="\"$W/main.exe\"" -o "$W/pad-test" "$W"/lift/*.c \
  "$RT"/rt.c "$RT"/rt_diag.c "$RT"/win32.c "$RT"/win32_ext*.c "$RT"/gl_host.c "$RT"/gl_thunks.c "$RT"/vk_bridge.c "$RT"/win32_recomp.c "$RT"/main_cli.c "$RT"/blob.S -lpthread -lm -ldl
RECOMP_PAD=test "$W/pad-test" > "$W/with.txt" 2> "$W/with.err" || true
"$W/pad-test" > "$W/without.txt" 2> "$W/without.err" || true
echo "8010 -100 200 -300 400 5 250" > "$W/pad.txt"                      # the state file used by live test sessions
RECOMP_PAD_FILE="$W/pad.txt" "$W/pad-test" > "$W/file.txt" 2> "$W/file.err" || true
cat > "$W/head.txt" <<'TXT'
xinput1_4.dll: loaded
xinput1_3.dll: loaded
xinput9_1_0.dll: loaded
xinput_none.dll: not there
functions: found
TXT
{ cat "$W/head.txt"; cat <<'TXT'
controller 0: capabilities 0, state 0, type 1, buttons 1001, triggers 64 255, left stick -32768 12345, right stick 32767 -1, packet 7
controller 1: capabilities 1167, state 1167
controller 2: capabilities 1167, state 1167
controller 3: capabilities 1167, state 1167
controller 4: capabilities 160, state 160
TXT
} > "$W/expected-with.txt"
{ cat "$W/head.txt"; cat <<'TXT'
controller 0: capabilities 1167, state 1167
controller 1: capabilities 1167, state 1167
controller 2: capabilities 1167, state 1167
controller 3: capabilities 1167, state 1167
controller 4: capabilities 160, state 160
TXT
} > "$W/expected-without.txt"
{ cat "$W/head.txt"; cat <<'TXT'
controller 0: capabilities 0, state 0, type 1, buttons 8010, triggers 5 250, left stick -100 200, right stick -300 400, packet 1
controller 1: capabilities 1167, state 1167
controller 2: capabilities 1167, state 1167
controller 3: capabilities 1167, state 1167
controller 4: capabilities 160, state 160
TXT
} > "$W/expected-file.txt"
cmp "$W/file.txt" "$W/expected-file.txt" &&
cmp "$W/with.txt" "$W/expected-with.txt" && cmp "$W/without.txt" "$W/expected-without.txt" && echo "controller test: ok (XInput answers with a controller and without one)"
