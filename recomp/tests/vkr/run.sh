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
grep -E "^\[vkr\] (renderer|REPORT|NOT DONE|SHADER|Vulkan)|^WRONG|^RESULT|^no function" "$W/out.txt" | cut -c1-600
[ $rc = 0 ] || [ $rc = 1 ] || [ $rc = 3 ] || echo "RESULT vkr test: the test program stopped with status $rc"
# once more as on a device whose Vulkan cannot sample BC (S3TC) textures: the renderer unpacks them itself
RECOMP_VKR_NO_BC=1 "$W/test_vkr" "$LIB" "$W/t.vkpack" "$HERE/t.vert" "$HERE/t.frag" > "$W/out-nobc.txt" 2>&1; rc2=$?
grep -E "^WRONG|^RESULT" "$W/out-nobc.txt" | sed 's/^RESULT vkr test:/RESULT vkr test, without BC textures:/' | cut -c1-300
[ $rc != 0 ] && exit $rc
exit $rc2
