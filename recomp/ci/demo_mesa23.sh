#!/usr/bin/env bash
# Builds, for this Linux machine, the same Mesa that the Android package carries: Mesa 23.0.4 as libOSMesa with the
# zink driver (OpenGL on Vulkan), from the very source of the Android library (PojavLauncherTeam/qc-mesa-2304, commit
# b6b4c99). With it the game's OpenGL-on-Vulkan route can be checked on a machine whose Vulkan driver is complete.
#   demo_mesa23.sh <prefix> <log file>     -> <prefix>/lib/libOSMesa.so ; the path goes to $GITHUB_ENV as MESA_OSMESA_LIB
set -uo pipefail
PREFIX="$1"; LOGF="${2:-/dev/null}"
COMMIT=b6b4c996055c1e6b729b52208137516044e548c2
found() { find "$PREFIX" -name 'libOSMesa.so*' -type f 2>/dev/null | head -1; }
finish() {
  local lib; lib=$(found)
  echo "Mesa OSMesa library: ${lib:-none} $( [ -n "$lib" ] && stat -c '%s bytes' "$lib")" | tee -a "$LOGF"
  [ -n "$lib" ] && [ -n "${GITHUB_ENV:-}" ] && echo "MESA_OSMESA_LIB=$lib" >> "$GITHUB_ENV"
  [ -n "$lib" ]
}
if [ -n "$(found)" ]; then echo "Mesa 23.0.4 OSMesa: already built (cache)" | tee -a "$LOGF"; finish; exit 0; fi
sudo apt-get install -y -qq meson ninja-build python3-mako python3-setuptools bison flex pkg-config zlib1g-dev libzstd-dev libexpat1-dev glslang-tools > /dev/null 2>&1
T="${RUNNER_TEMP:-/tmp}/mesa23"; rm -rf "$T"; mkdir -p "$T"; cd "$T" || exit 1
curl -sSL --fail --retry 3 "https://codeload.github.com/PojavLauncherTeam/qc-mesa-2304/tar.gz/$COMMIT" | tar xz || { echo "Mesa source not downloaded" | tee -a "$LOGF"; exit 0; }
cd "qc-mesa-2304-$COMMIT" || exit 1
# The version check of the template library uses a Python module that Python 3.12 no longer has.
python3 - <<'PY'
import re
s = open("meson.build").read()
s = s.replace("from distutils.version import StrictVersion", "").replace('assert StrictVersion(mako.__version__) >= StrictVersion("0.8.0")', "")
open("meson.build", "w").write(s)
PY
t0=$(date +%s)
meson setup b --prefix="$PREFIX" --libdir=lib -Dbuildtype=release -Dosmesa=true -Dgallium-drivers=swrast,zink -Dvulkan-drivers= \
  -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dplatforms= -Dllvm=disabled -Dshared-glapi=false -Dopengl=true \
  -Dgles1=disabled -Dgles2=disabled -Ddri3=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dxlib-lease=disabled > "$T/setup.log" 2>&1
rc=$?
{ echo "Mesa configure exit: $rc"; grep -E "ERROR|error:" "$T/setup.log" | head -10 | cut -c1-300; tail -4 "$T/setup.log" | cut -c1-300; } | tee -a "$LOGF"
[ $rc = 0 ] || exit 0
ninja -C b install > "$T/build.log" 2>&1
rc=$?
{ echo "Mesa build exit: $rc in $(( $(date +%s) - t0 )) s"; grep -B2 -A10 -m4 -E "error:|FAILED" "$T/build.log" | cut -c1-300 | head -60; tail -3 "$T/build.log" | cut -c1-300; } | tee -a "$LOGF"
finish
exit 0
