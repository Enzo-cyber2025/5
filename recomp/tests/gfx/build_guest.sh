#!/usr/bin/env bash
# Builds the graphics test program as a Windows x86-64 executable (PE32+).
# Needs: glslangValidator, git, python3 with the ziglang package.
set -euo pipefail
OUT="$1"; HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT"
[ -d "$OUT/Vulkan-Headers" ] || git clone -q --depth 1 -b v1.3.290 https://github.com/KhronosGroup/Vulkan-Headers "$OUT/Vulkan-Headers"
glslangValidator -V --vn scene_vert -o "$OUT/scene_vert.h" "$HERE/scene.vert" >/dev/null
glslangValidator -V --vn scene_frag -o "$OUT/scene_frag.h" "$HERE/scene.frag" >/dev/null
printf '#include "scene_vert.h"\n#include "scene_frag.h"\n' > "$OUT/shaders.h"
python3 -m ziglang dlltool -m i386:x86-64 -d "$HERE/vulkan-1.def" -l "$OUT/libvulkan-1.a"
python3 -m ziglang cc -target x86_64-windows-gnu -O2 -funwind-tables -nostdlib -ffreestanding -fno-stack-protector \
  -fno-sanitize=undefined -fno-math-errno -Wl,-e,entry -Wl,--subsystem,console -Wl,--image-base=0x140000000 \
  -I"$OUT" -I"$OUT/Vulkan-Headers/include" -o "$OUT/g01_scene.exe" \
  "$HERE/g01_scene.c" "$HERE/../src/mini.c" -L"$OUT" -lvulkan-1 -luser32 -lkernel32
ls -l "$OUT/g01_scene.exe"
sha256sum "$OUT/g01_scene.exe"
