#!/usr/bin/env bash
# Vulkan 1.3 or newer: the version check and the pass-through, against a stand-in Vulkan library (no graphics
# processor needed). A test program; it says nothing about a real driver.   run.sh <work dir>
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../../runtime"; W="${1:?work dir}"; CC="${CC:-cc}"
mkdir -p "$W"
$CC -O1 -Wall -Wextra -Wno-unused-parameter -shared -fPIC -o "$W/libfakevulkan.so" "$HERE/fake_vulkan.c" || exit 1
$CC -O1 -w -shared -fPIC -o "$W/libvkpass.so" "$RT/vk_pass.c" -ldl || exit 1
$CC -O1 -Wall -Wextra -Wno-unused-parameter -I "$RT" -o "$W/test_vk13" "$HERE/test_vk13.c" -ldl || exit 1
RECOMP_VK_LOG=2 "$W/test_vk13" "$W/libfakevulkan.so" "$W/libvkpass.so" > "$W/out.txt" 2> "$W/log.txt"; rc=$?
cat "$W/out.txt"
bad=0
need() { if grep -qE "$1" "$W/log.txt"; then echo "ok: the log says: $(grep -m1 -E "$1" "$W/log.txt" | cut -c1-230)"; else echo "WRONG: no line in the log matches: $1"; bad=1; fi; }
need '^\[vk\] vkCreateInstance: Mesa asks for Vulkan 1\.3\.0 -> 0'
need '^\[vk\] Vulkan versions: the system.s loader offers 1\.3\.0; Mesa created its instance for 1\.3\.0; the device offers 1\.3\.250'
need '^\[vk\] vkCreateDevice -> 0, 2 device extensions asked for; Vulkan 1\.3 features Mesa switched on: synchronization2 dynamicRendering maintenance4 $'
need '^\[vk\] test: calls of commands that exist only from Vulkan 1\.3 on: 9 \(vkCmdBeginRendering 3, vkCmdEndRendering 3, vkCmdPipelineBarrier2 2, vkQueueSubmit2 1, \)'
need '^\[gl\] Vulkan: this is lower than 1\.3: Mesa \(OpenGL on Vulkan\) is not used'
[ $rc = 0 ] && [ $bad = 0 ] && echo "RESULT vk13 test: passed" || { echo "RESULT vk13 test: FAILED"; exit 1; }
