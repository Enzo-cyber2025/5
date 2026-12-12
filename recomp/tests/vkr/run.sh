#!/usr/bin/env bash
# Test of runtime/vkr.c, the renderer written on Vulkan (test program, not the game): its shaders are turned into
# SPIR-V by ci/shader_pack.py as the game's are, then a few drawings with known results are checked pixel by pixel.
#   run.sh <work dir>       needs: a Vulkan 1.3 library with a device (any, a software one will do), glslangValidator,
#                           the Vulkan headers (VULKAN_INCLUDE, or the system's)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; W="${1:-/tmp/vkr-test}"; mkdir -p "$W/sh"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -o "$W/test_policy" "$HERE/test_policy.c" || { echo "RESULT Xclipse Vulkan policy: BUILD FAILED"; exit 1; }
"$W/test_policy" || exit 1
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
grep -E "^\[vkr\] (COPIES|COPYLATE)" "$W/out-late.txt" | sed -n '1,3p;$p' | cut -c1-700
# new memory made loud (RECOMP_VKR_DIRTY=1): does any picture of the test depend on memory nobody wrote? Reported, not counted for the status.
RECOMP_VKR_DIRTY=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-dirty.txt" 2>&1; rc6=$?
grep -E "^WRONG|^RESULT|^\[vkr\] (DIRTY|RECOMP_VKR_DIRTY)" "$W/out-dirty.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, new memory made loud:/; s/^WRONG/new memory loud: WRONG/' | head -12 | cut -c1-300
[ $rc6 = 0 ] || [ $rc6 = 1 ] || echo "RESULT vkr test, new memory made loud: status $rc6"
# the control of check 14: copies between buffers done as before (RECOMP_VKR_COPY_PLAIN=1). The check must then be WRONG,
# or it could not tell the renderer of before from the one of now. Its result does not count for the status.
RECOMP_VKR_COPY_PLAIN=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-plain.txt" 2>&1; rc5=$?
grep -E "^WRONG|^RESULT" "$W/out-plain.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, copies between buffers as before (control):/; s/^WRONG/as before: WRONG/' | cut -c1-300
now14=$(grep -cE "^WRONG 14" "$W/out.txt"); old14=$(grep -cE "^WRONG 14" "$W/out-plain.txt"); oldother=$(grep -E "^WRONG" "$W/out-plain.txt" | grep -cvE "^WRONG 14")
echo "RESULT vkr copy control: check 14 wrong now $now14 times, as before $old14 times, other checks wrong as before $oldother (status $rc5); $([ "$now14" = 0 ] && [ "$old14" -gt 0 ] && echo 'the check tells the two apart' || echo 'the check does NOT tell the two apart')"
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
  # the same layer with its synchronization checks (RECOMP_VKR_VALIDATE=2): is what one command writes made visible, by a barrier,
  # to the next command that reads it? A software device runs the commands one after the other and never minds; a graphics
  # processor that works on several things at once does. Then the control: copies between buffers as before, without barriers.
  for way in now before; do
    if [ $way = now ]; then RECOMP_VKR_VALIDATE=2 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-sync-$way.txt" 2>&1; rcs=$?
    else RECOMP_VKR_VALIDATE=2 RECOMP_VKR_COPY_PLAIN=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-sync-$way.txt" 2>&1; rcs=$?; fi
    if grep -q "synchronization checks are on" "$W/out-sync-$way.txt"; then
      echo "--- synchronization checks, copies between buffers as $way: kinds of messages $(grep -cE '^\[vkr\] VALIDATION (error|warning)' "$W/out-sync-$way.txt"), of them about synchronization $(grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/out-sync-$way.txt" | grep -cE 'SYNC-HAZARD|Hazard')"
      grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/out-sync-$way.txt" | head -24 | cut -c1-760
      grep -E "^RESULT" "$W/out-sync-$way.txt" | sed "s/^RESULT vkr test:/RESULT vkr test, synchronization checks, copies as $way:/" | cut -c1-300
      echo "RESULT vkr synchronization, copies as $way: $(grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/out-sync-$way.txt" | grep -cE 'SYNC-HAZARD|Hazard') kinds of synchronization messages, $(grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/out-sync-$way.txt" | grep -E 'SYNC-HAZARD|Hazard' | grep -ciE 'CopyBuffer\b|TRANSFER_WRITE.*(VERTEX|INDEX)|(VERTEX|INDEX).*TRANSFER_WRITE') about a copy between buffers and a draw (status $rcs)"
    else echo "RESULT vkr synchronization, copies as $way: NOT RUN"; grep -E 'RECOMP_VKR_VALIDATE|validation layer' "$W/out-sync-$way.txt" | head -3 | cut -c1-300; fi
  done
fi
[ $rc != 0 ] && exit $rc
[ $rc2 != 0 ] && exit $rc2
exit $rc4
