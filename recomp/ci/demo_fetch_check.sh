#!/usr/bin/env bash
# The app's own download of the game data, on Android (ARM64, redroid) with NO game data on the device:
# the offer screen, a touch, the first minute of the download from the publisher's server, a forced stop,
# and the app going on by itself when opened again. Writes fetch.txt and three screenshots to <out dir>.
#   demo_fetch_check.sh <apk> <out dir>
set -uo pipefail
APK="$1"; OUT="$2"; PKG=dev.recomp.ets2; mkdir -p "$OUT"; R="$OUT/fetch.txt"; : > "$R"
say() { echo "$*" | tee -a "$R"; }
booted=0
for IMAGE in redroid/redroid:14.0.0_64only-latest redroid/redroid:13.0.0_64only-latest; do
  docker rm -f redroid > /dev/null 2>&1
  docker run -d --name redroid --privileged -p 5555:5555 "$IMAGE" \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_width=1280 androidboot.redroid_height=720 androidboot.redroid_dpi=160 > /dev/null 2>&1 || continue
  for i in $(seq 1 90); do
    sleep 2
    adb connect localhost:5555 > /dev/null 2>&1
    [ "$(adb -s localhost:5555 shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && { booted=1; break; }
    [ -z "$(docker ps -q -f name=redroid)" ] && break
  done
  [ "$booted" = 1 ] && break
done
if [ "$booted" != 1 ]; then say "RESULT: Android did not boot, NOT TESTED"; exit 0; fi
export ANDROID_SERIAL=localhost:5555
A() { adb shell "$@" 2>/dev/null < /dev/null | tr -d '\r'; }
shot() { adb exec-out screencap -p > "$OUT/$1.png" 2>/dev/null < /dev/null; python3 -c "
from PIL import Image; import sys
im = Image.open(sys.argv[1]).convert('RGB'); im.save(sys.argv[2], quality=85)" "$OUT/$1.png" "$OUT/$1.jpg" 2>/dev/null && rm -f "$OUT/$1.png"; }
files() { A ls -la "/sdcard/Android/data/$PKG/files/game" | awk 'NF >= 8 && $NF !~ /^\.+$/ {print "    " $NF ": " $5 " bytes"}'; }
flog() { adb logcat -d 2>/dev/null < /dev/null | grep -o 'RECOMP_FETCH.*\|RECOMP_NODATA.*' | tr -d '\r'; }
say "android $(A getprop ro.build.version.release), $(A getprop ro.product.cpu.abilist); no game data on the device"
say "free space for the app: $(A df -h /sdcard | tail -1 | awk '{print $4}')"
A settings put global hide_error_dialogs 1; A settings put secure immersive_mode_confirmations confirmed
adb logcat -c < /dev/null
say "install: $(adb install -r "$APK" 2>&1 < /dev/null | tail -1)"
A am start -n "$PKG/android.app.NativeActivity" > /dev/null
sleep 15
shot fetch-1-offer
say "1. opened: $(flog | tail -1)"
A input tap 640 360
sleep 60
shot fetch-2-downloading
say "2. one minute after the touch:"
flog | tail -4 | sed 's/^/    /' | tee -a "$R"
files | tee -a "$R"
A am force-stop "$PKG"
sleep 3
adb logcat -c < /dev/null
say "3. app stopped by force; files left:"
files | tee -a "$R"
A am start -n "$PKG/android.app.NativeActivity" > /dev/null
sleep 45
shot fetch-3-resumed
say "4. opened again, 45 s later, without any touch:"
flog | tail -4 | sed 's/^/    /' | tee -a "$R"
files | tee -a "$R"
n=$(flog | grep -c 'RECOMP_FETCH start')
[ "$n" -ge 1 ] && say "RESULT: the download went on by itself after the app was reopened" || say "RESULT: the download did NOT go on by itself"
A am force-stop "$PKG"
docker rm -f redroid > /dev/null 2>&1
exit 0
