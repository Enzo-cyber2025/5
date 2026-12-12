#!/usr/bin/env bash
# Sound test: recompiles a small Windows program that plays through Core Audio (WASAPI) and checks
# that the runtime's sound layer (win32_ext6.c) received what it played.
#   run.sh <work dir>      needs: pip install capstone==5.0.6 ziglang==0.13.0
set -euo pipefail
W="$(realpath -m "${1:-/tmp/recomp-audio}")"; HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; LIFTER="$HERE/../../lifter"
rm -rf "$W"; mkdir -p "$W"
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector -fno-sanitize=undefined \
  -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 -o "$W/main.exe" "$HERE/main.c" "$HERE/../src/mini.c" -lole32 -lkernel32
python3 "$LIFTER/lift.py" "$W/main.exe" --out "$W/lift" --quiet
cc -O1 -w -fno-strict-aliasing -fwrapv -ffp-contract=off -I "$RT" -I "$W/lift" -DPE_PATH="\"$W/main.exe\"" -o "$W/audio-test" "$W"/lift/*.c \
  "$RT"/rt.c "$RT"/rt_diag.c "$RT"/win32.c "$RT"/win32_ext*.c "$RT"/gl_host.c "$RT"/gl_thunks.c "$RT"/vk_bridge.c "$RT"/win32_recomp.c "$RT"/main_cli.c "$RT"/blob.S -lpthread -lm -ldl
RECOMP_AUDIO=null "$W/audio-test" > "$W/out.txt" 2> "$W/err.txt" || true
cat > "$W/expected.txt" <<'TXT'
create enumerator: 00000000
default output: 00000000
activate client: 00000000
mix format: 00000000
format: 48000 Hz, 2 channels, 32 bits
initialize: 00000000
buffer size: 00000000
buffer frames: 1920
set event: 00000000
render service: 00000000
start: 00000000
stop: 00000000
wrote half a second of sound: yes
woken by the device: yes
TXT
cmp "$W/out.txt" "$W/expected.txt"
grep -a "\[audio\] stream stopped" "$W/err.txt"
grep -a -q "peak level since the last report 0\.[45]" "$W/err.txt" && echo "sound test: ok (the runtime received the wave at the level the program wrote)"
