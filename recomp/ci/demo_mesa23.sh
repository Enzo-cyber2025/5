#!/usr/bin/env bash
# Builds Mesa 23.0.4 as libOSMesa with only the zink driver (OpenGL on Vulkan) for this Linux machine.
# The Android package uses the same Mesa version in the same form; this build lets the game's
# OpenGL-on-Vulkan route be checked on a machine whose Vulkan driver has every feature (lavapipe).
#   demo_mesa23.sh <prefix>      -> <prefix>/lib/libOSMesa.so.8
set -uo pipefail
PREFIX="$1"
if ls "$PREFIX"/lib/*/libOSMesa.so.8 "$PREFIX"/lib/libOSMesa.so.8 > /dev/null 2>&1; then echo "Mesa 23.0.4 OSMesa: already built (cache)"; exit 0; fi
sudo apt-get install -y -qq meson ninja-build python3-mako python3-setuptools bison flex pkg-config libdrm-dev zlib1g-dev libzstd-dev libexpat1-dev libvulkan-dev glslang-tools > /dev/null
T="$RUNNER_TEMP/mesa23"; rm -rf "$T"; mkdir -p "$T"; cd "$T"
curl -sSL --fail --retry 3 https://archive.mesa3d.org/mesa-23.0.4.tar.xz | tar xJ || { echo "Mesa source not downloaded"; exit 1; }
cd mesa-23.0.4
meson setup b --prefix="$PREFIX" --libdir=lib -Dbuildtype=release -Dosmesa=true -Dgallium-drivers=zink -Dvulkan-drivers= \
  -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dplatforms= -Dllvm=disabled -Dshared-glapi=enabled -Dgles1=disabled -Dgles2=disabled \
  -Dopengl=true -Ddri3=disabled -Dvalgrind=disabled -Dlibunwind=disabled > "$T/setup.log" 2>&1 || { tail -30 "$T/setup.log"; exit 1; }
ninja -C b install > "$T/build.log" 2>&1 || { grep -B2 -A12 -m3 "error" "$T/build.log" | cut -c1-300; tail -5 "$T/build.log" | cut -c1-300; exit 1; }
ls -l "$PREFIX"/lib/libOSMesa.so* | cut -c1-200
