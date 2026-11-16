#!/usr/bin/env bash
# Library test: a program and a DLL, both recompiled and linked into one native binary.
#   run.sh <work dir>      needs: pip install capstone==5.0.6 ziglang==0.13.0, an x86-64 or ARM64 host with cc
# Checks: the library is moved to another address (pe_tool.py rebase), its start routine runs, calls
# cross the border in both directions, and the output is the same when the embedded images carry no
# instruction bytes (pe_tool.py strip).
set -euo pipefail
W="$(realpath -m "${1:-/tmp/recomp-dll}")"; HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; LIFTER="$HERE/../../lifter"
rm -rf "$W"; mkdir -p "$W"
Z="python3 -m ziglang cc -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector -fno-sanitize=undefined"
$Z -shared -Wl,-e,DllMain -Wl,--image-base=0x180000000 -Wl,--out-implib,"$W/libtlib.a" -o "$W/tlib.dll" "$HERE/lib.c" -lkernel32
$Z -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 -o "$W/main.exe" "$HERE/main.c" "$HERE/../src/mini.c" "$W/libtlib.a" -lkernel32
python3 "$LIFTER/pe_tool.py" rebase "$W/tlib.dll" "$W/tlib.moved.dll" 0x190000000
python3 "$LIFTER/lift.py" "$W/tlib.moved.dll" --out "$W/lift-tlib" --module tlib --module-index 1 --quiet
python3 "$LIFTER/lift.py" "$W/main.exe" --out "$W/lift-main" --quiet
python3 "$LIFTER/pe_tool.py" strip "$W/main.exe" "$W/lift-main/code_ranges.txt" "$W/main.nocode.exe"
python3 "$LIFTER/pe_tool.py" strip "$W/tlib.moved.dll" "$W/lift-tlib/code_ranges.txt" "$W/tlib.nocode.dll"
printf '#include "rt_host.h"\nextern const RtModule rt_mod_tlib;\nconst RtModule *const rt_extra_modules[] = {&rt_mod_tlib, 0};\n' > "$W/modules.c"
CF="-O1 -w -fno-strict-aliasing -fwrapv -ffp-contract=off"
build() {   # <program image> <library image> <output>
  cc $CF -I "$RT" -I "$W/lift-tlib" -c "$W/lift-tlib/lift_0000.c" -o "$W/tl0.o"
  cc $CF -I "$RT" -I "$W/lift-tlib" -c "$W/lift-tlib/table.c" -o "$W/tlt.o"
  cc -c -DPE_PATH="\"$2\"" -DPE_SYM=pe_blob_tlib -DPE_SYM_END=pe_blob_tlib_end "$RT/blob.S" -o "$W/tlb.o"
  cc $CF -I "$RT" -I "$W/lift-main" -DPE_PATH="\"$1\"" -o "$3" "$W"/lift-main/*.c "$W/tl0.o" "$W/tlt.o" "$W/tlb.o" "$W/modules.c" \
    "$RT/rt.c" "$RT/win32.c" "$RT/vk_bridge.c" "$RT/win32_recomp.c" "$RT/main_cli.c" "$RT/blob.S" -lpthread -lm -ldl
}
build "$W/main.exe" "$W/tlib.moved.dll" "$W/with-code"
build "$W/main.nocode.exe" "$W/tlib.nocode.dll" "$W/without-code"
"$W/with-code" > "$W/a.txt" 2> "$W/a.err"
"$W/without-code" > "$W/b.txt" 2> "$W/b.err"
cat > "$W/expected.txt" <<'TXT'
start count 100
zero one two three 
add 42 count 101
apply 13
fn 42 63
sum 2147382253932
pick 99 111 122 133 133 122 111 111 133 99
TXT
cmp "$W/a.txt" "$W/expected.txt" && cmp "$W/b.txt" "$W/expected.txt" && echo "library test: ok (same output with and without the original instruction bytes)"
