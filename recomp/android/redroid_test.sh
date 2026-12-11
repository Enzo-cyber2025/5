#!/usr/bin/env bash
# Real ARM64 Android without an emulator: on an ARM64 Linux machine, the Android system
# (redroid, Android in a container) runs directly on the ARM64 CPU. The APK's arm64-v8a
# library is what executes. Then the same checks as on the emulator (emu_test.sh).
#   redroid_test.sh <apk> <outdir> <dir-with-original-output>
set -uo pipefail
APK="$1"; OUT="$2"; ORIG="$3"
HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT"
LOG="$OUT/redroid.log"
{
  echo "host: $(uname -m) kernel $(uname -r)"
  lscpu | grep -E "Architecture|Model name|Vendor ID|^CPU\(s\)" | sed 's/  */ /g'
  getconf PAGESIZE | sed 's/^/page size: /'
} > "$LOG" 2>&1
sudo apt-get update -qq >/dev/null 2>&1
# the binder driver is usually built into the runner's kernel package; the extra-modules package is optional
sudo apt-get install -y -qq "linux-modules-extra-$(uname -r)" >/dev/null 2>&1 || echo "linux-modules-extra for this kernel: not available (not needed if the binder module loads)" >> "$LOG"
sudo apt-get install -y -qq adb >/dev/null 2>&1 || sudo apt-get install -y -qq android-tools-adb >/dev/null 2>&1
command -v adb >/dev/null || echo "adb could not be installed" >> "$LOG"
sudo modprobe binder_linux devices="binder,hwbinder,vndbinder" >> "$LOG" 2>&1 || sudo modprobe binder_linux >> "$LOG" 2>&1
{
  echo "binder module: $(lsmod | grep -c '^binder_linux')"
  echo "binderfs: $(grep -c binder /proc/filesystems)"
  ls -l /dev/binder* /dev/binderfs 2>&1 | head -6
} >> "$LOG" 2>&1

booted=0
for IMAGE in redroid/redroid:14.0.0_64only-latest redroid/redroid:13.0.0_64only-latest redroid/redroid:12.0.0_64only-latest; do
  echo "--- image $IMAGE" >> "$LOG"
  docker rm -f redroid >/dev/null 2>&1
  run_out="$(docker run -d --name redroid --privileged -p 5555:5555 "$IMAGE" \
      androidboot.redroid_gpu_mode=guest androidboot.redroid_width=1280 androidboot.redroid_height=720 androidboot.redroid_dpi=160 2>&1)"; rc=$?
  echo "$run_out" | grep -E "Digest|Status|rror" >> "$LOG"
  if [ "$rc" != 0 ]; then echo "docker run failed" >> "$LOG"; continue; fi
  for i in $(seq 1 90); do
    sleep 2
    adb connect localhost:5555 >/dev/null 2>&1
    if [ "$(adb -s localhost:5555 shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ]; then booted=1; break; fi
    if [ -z "$(docker ps -q -f name=redroid)" ]; then echo "container exited" >> "$LOG"; break; fi
  done
  if [ "$booted" = 1 ]; then echo "booted after $((i * 2)) s" >> "$LOG"; echo "$IMAGE" > "$OUT/android-image.txt"; break; fi
  docker logs redroid 2>&1 | tail -25 >> "$LOG"
done
if [ "$booted" != 1 ]; then
  echo "RESULT: Android did not boot on this ARM64 machine" | tee -a "$LOG"
  echo '{"ok": false, "error": "ARM64 Android (redroid) did not boot, see redroid.log"}' > "$OUT/android-report.json"
  exit 1
fi
export ANDROID_SERIAL=localhost:5555
{
  echo "device kernel arch: $(adb shell uname -m | tr -d '\r')"
  echo "abilist: $(adb shell getprop ro.product.cpu.abilist | tr -d '\r')"
  echo "android: $(adb shell getprop ro.build.version.release | tr -d '\r')"
  echo "ro.hardware.vulkan: $(adb shell getprop ro.hardware.vulkan | tr -d '\r')"
  echo "ro.hardware.egl: $(adb shell getprop ro.hardware.egl | tr -d '\r')"
  echo "display: $(adb shell wm size | tr -d '\r')"
  adb shell ls /vendor/lib64/hw 2>/dev/null | grep -i vulkan | tr -d '\r' | sed 's/^/vulkan hal: /'
} >> "$LOG" 2>&1
sleep 8   # launcher settles
bash "$HERE/emu_test.sh" "$APK" "$OUT" "$ORIG"
docker rm -f redroid >/dev/null 2>&1
python3 -c "import json,sys; sys.exit(0 if json.load(open(sys.argv[1])).get('ok') else 1)" "$OUT/android-report.json"
