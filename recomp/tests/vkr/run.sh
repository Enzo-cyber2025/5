#!/usr/bin/env bash
# Test of runtime/vkr.c, the renderer written on Vulkan (test program, not the game): its shaders are turned into
# SPIR-V by ci/shader_pack.py as the game's are, then a few drawings with known results are checked pixel by pixel.
#   run.sh <work dir>       needs: a Vulkan 1.3 library with a device (any, a software one will do), glslangValidator,
#                           the Vulkan headers (VULKAN_INCLUDE, or the system's)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; W="${1:-/tmp/vkr-test}"; mkdir -p "$W/sh"
cp "$HERE/t.vert" "$HERE/t.frag" "$W/sh/"
python3 "$HERE/../../ci/shader_pack.py" pack "$W/t.vkpack" "$W/pack-report.txt" "$W/sh" > "$W/pack.log" 2>&1 || { cat "$W/pack.log"; echo "RESULT vkr test: the test shaders could not be converted"; exit 1; }
grep -E "^RESULT|turned into" "$W/pack-report.txt"
INC=(); [ -n "${VULKAN_INCLUDE:-}" ] && INC=(-I "$VULKAN_INCLUDE")
${CC:-cc} -O1 -g -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -Wno-format-truncation "${INC[@]}" -o "$W/test_vkr" "$HERE/test_vkr.c" "$RT/vkr.c" -ldl -lm 2> "$W/build.err" \
  || { head -30 "$W/build.err"; echo "RESULT vkr test: BUILD FAILED"; exit 1; }
grep -c "warning" "$W/build.err" | sed 's/^/compiler warnings: /'
LIB="${VULKAN_LIB:-libvulkan.so.1}"
"$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" "$W/last.ppm" > "$W/out.txt" 2>&1; rc=$?
grep -E "^\[vkr\] (renderer|REPORT|NOT DONE|SHADER|Vulkan|the screen|device|VALIDATION|RECOMP_VKR)|^WRONG|^RESULT|^no function|^memory:|^the screen|^device type" "$W/out.txt" | cut -c1-900
[ $rc = 0 ] || [ $rc = 1 ] || [ $rc = 3 ] || echo "RESULT vkr test: the test program stopped with status $rc"
# once more as on a device whose Vulkan cannot sample BC (S3TC) textures: the renderer unpacks them itself
RECOMP_VKR_NO_BC=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-nobc.txt" 2>&1; rc2=$?
grep -E "^WRONG|^RESULT" "$W/out-nobc.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, without BC textures:/' | cut -c1-300
# once more with the device taken as 2 frames behind (RECOMP_VKR_LATE): a software device finishes every command buffer at
# once, so what the renderer does while the device is busy never runs here otherwise. Every check above again, and check 13.
RECOMP_VKR_LATE=2 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-late.txt" 2>&1; rc4=$?
grep -E "^WRONG|^RESULT|^\[vkr\] (LATE|BUFFERS|RECOMP_VKR_LATE)" "$W/out-late.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, device taken as 2 frames behind:/' | cut -c1-900
[ $rc4 = 0 ] || [ $rc4 = 3 ] || echo "RESULT vkr test, device taken as 2 frames behind: status $rc4"
# and once more under Khronos' checking layer, where the machine has it (VKR_VALIDATE=1): it reads every Vulkan call the renderer
# makes and says where one breaks the rules, also rules that a software device does not mind and a phone's driver may
if [ "${VKR_VALIDATE:-0}" = 1 ]; then
  RECOMP_VKR_VALIDATE=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-val.txt" 2>&1; rc3=$?
  if grep -q "checked by Khronos' validation layer" "$W/out-val.txt"; then
    echo "--- under the validation layer: kinds of messages $(grep -cE '^\[vkr\] VALIDATION (error|warning)' "$W/out-val.txt"), messages in all $(sed -n 's/.*validation messages: \([0-9]*\).*/\1/p' "$W/out-val.txt" | tail -1)"
    grep -E '^\[vkr\] validation layer' "$W/out-val.txt" | head -2 | cut -c1-300
    grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/out-val.txt" | head -40 | cut -c1-760
    grep -E "^WRONG|^RESULT" "$W/out-val.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, under the validation layer:/' | cut -c1-300
    echo "RESULT vkr validation: $(grep -cE '^\[vkr\] VALIDATION (error|warning)' "$W/out-val.txt") kinds of messages (status $rc3); control: $(grep -q 'reported: the layer is checking' "$W/out-val.txt" && echo "the layer reported the call that breaks a rule on purpose" || echo "NOT REPORTED, the layer was not checking")"
  else echo "RESULT vkr validation: NOT RUN (no validation layer on this machine)"; grep -E 'RECOMP_VKR_VALIDATE' "$W/out-val.txt" | head -2; fi
fi
[ $rc != 0 ] && exit $rc
[ $rc2 != 0 ] && exit $rc2
exit $rc4
