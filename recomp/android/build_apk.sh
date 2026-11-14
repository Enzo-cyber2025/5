#!/usr/bin/env bash
# Builds the APK without Gradle: NDK clang -> aapt2 -> zipalign -> apksigner.
#   build_apk.sh <guest.exe> <lift-dir> <expected-stdout.txt> <out.apk>
set -euo pipefail
EXE="$(realpath "$1")"; LIFT="$(realpath "$2")"; EXPECTED="$(realpath "$3")"; APK="$4"
HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$HERE/../runtime"
NDK="${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}"
[ -d "$NDK" ] || { echo "no NDK"; exit 1; }
BT="$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -1)"
PLATFORM="$(ls -d "$ANDROID_HOME"/platforms/android-* | sort -V | tail -1)"
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang"
W="$(mktemp -d)"
for abi in arm64-v8a x86_64; do
  case "$abi" in arm64-v8a) T=aarch64-linux-android29;; x86_64) T=x86_64-linux-android29;; esac
  mkdir -p "$W/lib/$abi"
  "$CC" --target="$T" -shared -fPIC -O1 -ffp-contract=off -fno-strict-aliasing -fwrapv -w \
    -I"$RT" -I"$LIFT" -DPE_PATH="\"$EXE\"" -DEXPECTED_PATH="\"$EXPECTED\"" \
    "$LIFT"/*.c "$RT/rt.c" "$RT/win32.c" "$RT/vk_bridge.c" "$RT/win32_recomp.c" "$RT/blob.S" "$HERE/blob_expected.S" "$HERE/main.c" \
    -Wl,-u,ANativeActivity_onCreate -Wl,-z,max-page-size=16384 -landroid -llog -lm -ldl \
    -o "$W/lib/$abi/librecompscene.so"
  ls -l "$W/lib/$abi/librecompscene.so"
done
"$BT/aapt2" link -o "$W/base.apk" --manifest "$HERE/AndroidManifest.xml" -I "$PLATFORM/android.jar"
(cd "$W" && zip -q -r base.apk lib)
"$BT/zipalign" -f -p 4 "$W/base.apk" "$W/aligned.apk"
KS="$W/debug.keystore"
keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias recomp -keyalg RSA -keysize 2048 -validity 10000 \
  -dname "CN=recomp test" >/dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --out "$APK" "$W/aligned.apk"
"$BT/apksigner" verify "$APK"
ls -l "$APK"; sha256sum "$APK"
