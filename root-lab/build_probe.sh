#!/usr/bin/env bash
# Build the root-lab probes for Android ABIs using the pinned NDK.
set -euo pipefail
NDK="${ANDROID_NDK_HOME:?}"
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
mkdir -p dist/root-lab
for spec in "x86_64:x86_64-linux-android24" "aarch64:aarch64-linux-android24"; do
  abi="${spec%%:*}"; triple="${spec##*:}"
  "$CC/${triple}-clang" -O2 -static -o "dist/root-lab/dcow_probe_${abi}" root-lab/native/dcow_probe.c
  file "dist/root-lab/dcow_probe_${abi}"
done
"$CC/x86_64-linux-android24-clang" -O2 -static -o dist/root-lab/kcore_scan_x86_64 root-lab/native/kcore_scan.c
file dist/root-lab/kcore_scan_x86_64
