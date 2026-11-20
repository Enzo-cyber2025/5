#!/usr/bin/env bash
# Builds the Android package of the recompiled game (ARM64 only), without Gradle:
# recompiler -> C -> NDK clang -> one shared library -> aapt2 -> zipalign -> apksigner.
#   build.sh <eurotrucks2.exe> <lift dir> <out.apk>
# The lift dir is kept between runs (compiled objects). The package holds code derived from
# the game: it is never committed and never published openly.
set -uo pipefail
EXE="$(realpath "$1")"; L="$2"; APK="$3"
HERE="$(cd "$(dirname "$0")" && pwd)"; RT="$(realpath "$HERE/../../runtime")"; TOP="$(realpath "$HERE/../../..")"
OUT="${REPORT:-$PWD/apk-report}"; mkdir -p "$OUT"; LOG="$OUT/apk-build.log"
NDK="${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}"
[ -d "$NDK" ] || { echo "no NDK" | tee -a "$LOG"; exit 1; }
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang --target=aarch64-linux-android29"
J="$(nproc)"; OPT="${OPT:-O1}"
CF="-g0 -fPIC -fvisibility=hidden -fno-strict-aliasing -fwrapv -ffp-contract=off -w"
echo "machine: $(uname -m), $J cores, NDK $(basename "$NDK"), $($CC --version | head -1)" | tee -a "$LOG"
if [ -f "$L/objects.ok" ]; then
  echo "translated C already compiled for Android (cache): $(ls "$L"/*.o | wc -l) objects" | tee -a "$LOG"
else
  rm -rf "$L"
  {
    t0=$(date +%s)
    python3 "$TOP/recomp/lifter/lift.py" "$EXE" --out "$L" --chunk 300 --quiet
    echo "lift exit: $? in $(( $(date +%s) - t0 )) s; generated C files: $(ls "$L"/lift_*.c | wc -l)"
  } 2>&1 | tee -a "$LOG"
  cd "$L"
  t0=$(date +%s)
  ls lift_*.c | xargs -P "$J" -I{} sh -c \
    "timeout 1500 $CC -$OPT $CF -I '$RT' -I . -c {} -o {}.o 2> {}.err || { echo {} >> slow.txt; timeout 2400 $CC -O0 $CF -I '$RT' -I . -c {} -o {}.o 2> {}.err || echo {} >> fails.txt; }"
  {
    echo "compile time: $(( $(date +%s) - t0 )) s at -$OPT; files that fell back to -O0: $( [ -f slow.txt ] && wc -l < slow.txt || echo 0 )"
    echo "objects: $(ls *.o 2>/dev/null | wc -l); files that failed to compile: $( [ -f fails.txt ] && wc -l < fails.txt || echo 0 )"
    if [ -f fails.txt ]; then
      for f in $(head -3 fails.txt); do echo "--- $f"; grep -m 6 "error" "$f.err" | cut -c1-300; done
    fi
  } 2>&1 | tee -a "$LOG"
  if [ ! -f fails.txt ]; then
    rm -f lift_*.c *.err slow.txt meta.json report.json
    touch objects.ok
    [ -n "${GITHUB_OUTPUT:-}" ] && echo "objects_new=true" >> "$GITHUB_OUTPUT"
  fi
  cd - > /dev/null
fi
[ -f "$L/objects.ok" ] || exit 1
# the game's own libraries (sound engine), recompiled the same way
DLLDIR="$(dirname "$EXE")"; LIFTER="$TOP/recomp/lifter"; CCMD="$CC"; LCF="$CF"; LOGF="$LOG"; LIBS_NEW=0
. "$TOP/recomp/ci/demo_libs.sh"
libs_compile
[ "$LIBS_NEW" = 1 ] && [ -n "${GITHUB_OUTPUT:-}" ] && echo "objects_new=true" >> "$GITHUB_OUTPUT"
[ "${ONLY_COMPILE:-0}" = 1 ] && exit 0

W="$(mktemp -d)"; mkdir -p "$W/lib/arm64-v8a"
t0=$(date +%s)
# What the package embeds of the original executable is data only: the bytes of every instruction that was
# translated are blanked first. KEEP_CODE=1 embeds the file as it is.
BLOB="$EXE"
if [ "${KEEP_CODE:-0}" != 1 ] && [ -f "$L/code_ranges.txt" ]; then
  python3 "$TOP/recomp/lifter/pe_tool.py" strip "$EXE" "$L/code_ranges.txt" "$W/exe.nocode" 2>&1 | sed 's/^/eurotrucks2.exe: /' | tee -a "$LOG" && BLOB="$W/exe.nocode"
fi
LIBOBJS="$(libs_link_objects "$W" "$CF")"
echo "recompiled libraries linked in: $(echo "$LIBOBJS" | grep -c 'table_')" | tee -a "$LOG"
# -DRT_WRAP_EXEC with --wrap: every mmap, mmap64 and mprotect call of this library goes through the check in
# rt.c that refuses and counts requests for executable memory.
python3 "$HERE/data_list.py" "$HERE/data_list.txt" "$W/data_list.h" 2>&1 | tee -a "$LOG"      # the pieces the app fetches when the package has no data inside
$CC -shared -O1 $CF -I "$RT" -I "$L" -I "$HERE" -I "$W" -I "$TOP/recomp/data" -DPE_PATH="\"$BLOB\"" -DRT_WRAP_EXEC -Wl,--wrap=mmap -Wl,--wrap=mmap64 -Wl,--wrap=mprotect $LIBOBJS \
  "$L"/*.o "$L"/table.c "$RT"/rt.c "$RT"/rt_diag.c "$RT"/win32.c "$RT"/win32_ext*.c "$RT"/gl_host.c "$RT"/gl_thunks.c "$RT"/vk_bridge.c \
  "$RT"/win32_recomp.c "$RT"/blob.S "$HERE"/main.c "$HERE"/fetch_files.c "$TOP"/recomp/data/http_jni.c \
  -Wl,-u,ANativeActivity_onCreate -Wl,-z,max-page-size=16384 -landroid -llog -lm -ldl \
  -o "$W/lib/arm64-v8a/libets2.so" > "$W/link.err" 2>&1
rc=$?
$CC -shared -O1 $CF "$RT"/vk_pass.c -Wl,-z,max-page-size=16384 -ldl -o "$W/lib/arm64-v8a/libvkpass.so" >> "$W/link.err" 2>&1 || echo "the Vulkan pass-through library did not build"
{
  echo "link exit: $rc in $(( $(date +%s) - t0 )) s"
  head -c 4000 "$W/link.err"
  [ -f "$W/lib/arm64-v8a/libets2.so" ] && echo "libets2.so: $(stat -c %s "$W/lib/arm64-v8a/libets2.so") bytes"
  if [ -f "$W/lib/arm64-v8a/libets2.so" ]; then
    if grep -qa "this build has no Vulkan renderer" "$W/lib/arm64-v8a/libets2.so"; then echo "renderer written on Vulkan (runtime/vkr.c): NOT in this build (no Vulkan 1.3 headers in the NDK)"
    else echo "renderer written on Vulkan (runtime/vkr.c): in this build"; fi
  fi
} 2>&1 | tee -a "$LOG"
[ -f "$W/lib/arm64-v8a/libets2.so" ] || exit 1

# OpenGL on Vulkan: Mesa (zink) built for Android as libOSMesa.so, taken from the PojavLauncher project
# (Mesa 23.0.4, MIT licence) at a fixed commit and checked against a known checksum.
MESA_URL="https://raw.githubusercontent.com/PojavLauncherTeam/PojavLauncher/b12ad048157b3aa255d078c235dd4571e1900309/app_pojavlauncher/src/main/jniLibs/arm64-v8a/libOSMesa.so"
MESA_SHA=d6e96eb4bbbfbdcdf79a77ba72e018d8a93ccf4643d5c1591265f2b162ad3160
curl -sSL --fail --retry 3 -o "$W/lib/arm64-v8a/libOSMesa.so" "$MESA_URL"
got="$(sha256sum "$W/lib/arm64-v8a/libOSMesa.so" | cut -d' ' -f1)"
if [ "$got" != "$MESA_SHA" ]; then echo "libOSMesa.so: unexpected checksum $got" | tee -a "$LOG"; exit 1; fi
echo "libOSMesa.so: $(stat -c %s "$W/lib/arm64-v8a/libOSMesa.so") bytes, checksum as expected" | tee -a "$LOG"

# Khronos' Vulkan checking layer for Android (Apache 2.0 licence, from the project's own release page, a fixed version). The app
# uses it only when started with RECOMP_VKR_VALIDATE=1: then every Vulkan call of the renderer written on Vulkan is checked against
# the rules and what breaks them is logged ("[vkr] VALIDATION"). Without it the package still builds.
VVL_VER=1.4.363.1
VVL_URL="https://github.com/KhronosGroup/Vulkan-ValidationLayers/releases/download/vulkan-sdk-$VVL_VER/android-binaries-$VVL_VER.zip"
mkdir -p "$W/vvl"
if curl -sSL --fail --retry 3 -o "$W/vvl.zip" "$VVL_URL" && unzip -q -o "$W/vvl.zip" -d "$W/vvl" 2>/dev/null \
   && VVL_SO="$(find "$W/vvl" -path '*arm64-v8a*' -name 'libVkLayer_khronos_validation.so' | head -1)" && [ -n "$VVL_SO" ] && cp "$VVL_SO" "$W/lib/arm64-v8a/" \
   && [ -s "$W/lib/arm64-v8a/libVkLayer_khronos_validation.so" ]; then
  echo "Vulkan validation layer $VVL_VER: $(stat -c %s "$W/lib/arm64-v8a/libVkLayer_khronos_validation.so") bytes, sha256 $(sha256sum "$W/lib/arm64-v8a/libVkLayer_khronos_validation.so" | cut -c1-64) (used only with RECOMP_VKR_VALIDATE=1)" | tee -a "$LOG"
else echo "Vulkan validation layer: not in this package (download or unpacking failed)" | tee -a "$LOG"; rm -f "$W/lib/arm64-v8a/libVkLayer_khronos_validation.so"; fi
rm -rf "$W/vvl.zip" "$W/vvl"

BT="$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -1)"
PLATFORM="$(ls -d "$ANDROID_HOME"/platforms/android-* | sort -V | tail -1)"
"$BT/aapt2" compile --dir "$HERE/res" -o "$W/res.zip" 2>&1 | tee -a "$LOG"       # the launcher icon (an original drawing, not the game's)
"$BT/aapt2" link -o "$W/base.apk" --manifest "$HERE/AndroidManifest.xml" -I "$PLATFORM/android.jar" "$W/res.zip" 2>&1 | tee -a "$LOG"
echo "name and icon: $("$BT/aapt2" dump badging "$W/base.apk" 2>/dev/null | grep -E "^application-label:|^application-icon-640" | tr '\n' ' ')" | tee -a "$LOG"
(cd "$W" && zip -q -r -1 base.apk lib)
"$BT/zipalign" -f -p 4 "$W/base.apk" "$W/aligned.apk"
KS="${KEYSTORE:-$W/debug.keystore}"
if [ ! -f "$KS" ]; then
  mkdir -p "$(dirname "$KS")"
  keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias recomp -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=recomp" > /dev/null 2>&1
  echo "signing key: new" | tee -a "$LOG"
else
  echo "signing key: the one kept from earlier builds" | tee -a "$LOG"
fi
# Two results:
#  - <out>.apk: the package WITHOUT the game data, signed the usual way (66 MB). Started on a phone it offers to fetch
#    the data by itself (fetch_files.c, data_list.txt) and then plays: this is the small package that is published.
#  - next to it, what recomp/android/game/embed_data.py needs to make the package WITH the data inside
#    (ets2-nodata-unsigned.apk and the signing key and certificate as PEM files). That package is larger than
#    4 GiB, which zipalign and apksigner refuse, so embed_data.py writes and signs it (JAR signature) itself.
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --out "$APK" "$W/aligned.apk" 2>&1 | tee -a "$LOG"
"$BT/apksigner" verify "$APK" 2>&1 | head -3 | tee -a "$LOG"
echo "package without the game data: $(stat -c %s "$APK") bytes" | tee -a "$LOG"
# The finished package must hold no x86 machine code and nothing that can make code while running
# (recomp/ci/nojit_static.py explains each check). A package that fails is not handed on.
if [ "${KEEP_CODE:-0}" != 1 ]; then
  ORIG="--orig $EXE:$L/code_ranges.txt"
  for ent in $LIBS_LIST; do
    d="$L/mods/${ent%%:*}"
    [ -f "$d/moved.dll" ] && [ -f "$d/code_ranges.txt" ] && ORIG="$ORIG --orig $d/moved.dll:$d/code_ranges.txt"
  done
  t0=$(date +%s)
  python3 "$TOP/recomp/ci/nojit_static.py" --pkg "$APK" $ORIG --out "$OUT/nojit-static.txt" > /dev/null; nj=$?
  echo "check for x86 code and executable memory in the package: exit $nj in $(( $(date +%s) - t0 )) s; $(tail -n 1 "$OUT/nojit-static.txt" 2>/dev/null | cut -c1-200)" | tee -a "$LOG"
  if [ "$nj" != 0 ]; then grep -A 12 '^RESULT' "$OUT/nojit-static.txt" | tee -a "$LOG"; rm -f "$APK"; exit 1; fi
fi
OUTD="$(dirname "$APK")"
cp "$W/aligned.apk" "$OUTD/ets2-nodata-unsigned.apk"
keytool -importkeystore -noprompt -srckeystore "$KS" -srcstorepass android -srckeypass android -srcalias recomp \
  -destkeystore "$W/key.p12" -deststoretype PKCS12 -deststorepass android -destkeypass android > "$W/p12.log" 2>&1 || head -3 "$W/p12.log" | tee -a "$LOG"
for legacy in "" "-legacy"; do
  openssl pkcs12 $legacy -in "$W/key.p12" -passin pass:android -nodes -nocerts 2> /dev/null | openssl pkey -out "$OUTD/sign-key.pem" 2> /dev/null
  openssl pkcs12 $legacy -in "$W/key.p12" -passin pass:android -nokeys -clcerts 2> /dev/null | openssl x509 -out "$OUTD/sign-cert.pem" 2> /dev/null
  [ -s "$OUTD/sign-key.pem" ] && [ -s "$OUTD/sign-cert.pem" ] && break
done
if [ -s "$OUTD/sign-key.pem" ] && [ -s "$OUTD/sign-cert.pem" ]; then
  chmod 600 "$OUTD/sign-key.pem"
  echo "signing certificate: $(openssl x509 -in "$OUTD/sign-cert.pem" -noout -fingerprint -sha256 | cut -d= -f2), $(openssl x509 -in "$OUTD/sign-cert.pem" -noout -text | grep -m1 'Signature Algorithm' | sed 's/^ *//')" | tee -a "$LOG"
else   # the kept key could not be read by openssl: the package with the data gets a key of its own (kept with the other one)
  head -3 "$W/p12.log" 2> /dev/null | tee -a "$LOG"
  if [ ! -s "$(dirname "$KS")/full-key.pem" ]; then
    openssl req -x509 -newkey rsa:2048 -nodes -keyout "$(dirname "$KS")/full-key.pem" -out "$(dirname "$KS")/full-cert.pem" -days 10000 -subj "/CN=recomp" > /dev/null 2>&1
  fi
  cp "$(dirname "$KS")/full-key.pem" "$OUTD/sign-key.pem"; cp "$(dirname "$KS")/full-cert.pem" "$OUTD/sign-cert.pem"; chmod 600 "$OUTD/sign-key.pem"
  echo "signing certificate of the package with the data (its own key): $(openssl x509 -in "$OUTD/sign-cert.pem" -noout -fingerprint -sha256 | cut -d= -f2)" | tee -a "$LOG"
fi
rm -rf "$W"
