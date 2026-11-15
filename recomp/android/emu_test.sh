#!/usr/bin/env bash
# Runs inside the booted emulator step: installs the APK, lets the recompiled program run,
# takes screenshots and pulls the program's output and saved frames for comparison.
#   emu_test.sh <apk> <outdir> <dir-with-original-output>
set -uo pipefail
APK="$1"; OUT="$2"; ORIG="$3"; PKG=dev.recomp.scene
mkdir -p "$OUT"
adb shell getprop ro.product.cpu.abi | tr -d '\r' > "$OUT/abi.txt"
adb shell getprop ro.build.version.release | tr -d '\r' > "$OUT/android-version.txt"
adb shell cmd gpu vkjson 2>/dev/null | head -c 3000 > "$OUT/vkjson-head.txt" || true
# "app isn't responding" dialogs of the freshly booted system would cover the screen
adb shell settings put global hide_error_dialogs 1 >/dev/null 2>&1
# the first-time "Viewing full screen" hint would also cover it
adb shell settings put secure immersive_mode_confirmations confirmed >/dev/null 2>&1
adb logcat -c
adb install -r "$APK" | tail -1
adb shell am start -n "$PKG/android.app.NativeActivity" | tail -1
ok=0
for i in $(seq 1 60); do
  sleep 2
  if adb logcat -d -s RECOMP:I | grep -q "RECOMP_RESULT run=1 "; then ok=1; break; fi
done
adb shell am broadcast -a android.intent.action.CLOSE_SYSTEM_DIALOGS >/dev/null 2>&1
# the program keeps one known frame on the screen for a few seconds in every run; a burst
# longer than one run is certain to contain it. screens.py picks and checks the shots.
for n in 01 02 03 04 05 06 07 08 09 10 11 12 13 14; do adb exec-out screencap -p > "$OUT/android-shot-$n.png"; sleep 0.3; done
adb logcat -d -s RECOMP:I | sed 's/^.*RECOMP *: //' | head -40 > "$OUT/logcat-recomp.txt"
grep -o "RECOMP_WINDOW [0-9]*x[0-9]*" "$OUT/logcat-recomp.txt" | tail -1 | cut -d' ' -f2 > "$OUT/android-window.txt"
adb shell uname -m | tr -d '\r' > "$OUT/kernel-arch.txt"
adb shell getprop ro.product.cpu.abilist | tr -d '\r' > "$OUT/abilist.txt"
adb logcat -d | grep -iE "vulkan|RECOMP|FATAL|dev.recomp|DEBUG   :" | tail -60 > "$OUT/logcat-context.txt"
adb exec-out run-as "$PKG" cat files/result.json > "$OUT/result.json" 2>/dev/null
adb exec-out run-as "$PKG" cat files/output.txt > "$OUT/android-output.txt" 2>/dev/null
same_frames=0
for f in frame_000 frame_045 frame_089; do
  adb exec-out run-as "$PKG" cat "files/$f.bmp" > "$OUT/$f.bmp" 2>/dev/null
  if cmp -s "$OUT/$f.bmp" "$ORIG/$f.bmp"; then same_frames=$((same_frames + 1)); fi
done
out_same=false; cmp -s "$OUT/android-output.txt" "$ORIG/stdout.txt" && out_same=true
python3 - "$OUT" "$same_frames" "$out_same" "$ok" <<'PY'
import hashlib, json, os, sys
out, frames, same, ok = sys.argv[1], int(sys.argv[2]), sys.argv[3] == "true", sys.argv[4] == "1"
res = {"second_run_seen": ok, "stdout_identical_to_original": same, "saved_frames_identical_to_original": frames, "saved_frames": 3}
try:
    res["app"] = json.load(open(os.path.join(out, "result.json")))
except Exception as e:
    res["app"] = "no result: %s" % e
for f in ("android-output.txt", "frame_000.bmp", "frame_045.bmp", "frame_089.bmp"):
    p = os.path.join(out, f)
    if os.path.exists(p):
        b = open(p, "rb").read()
        res[f] = {"bytes": len(b), "sha256": hashlib.sha256(b).hexdigest()}
res["abi"] = open(os.path.join(out, "abi.txt")).read().strip()
res["device_kernel_arch"] = open(os.path.join(out, "kernel-arch.txt")).read().strip()
res["device_abilist"] = open(os.path.join(out, "abilist.txt")).read().strip()
res["window"] = open(os.path.join(out, "android-window.txt")).read().strip()
res["ok"] = bool(ok and same and frames == 3 and isinstance(res["app"], dict) and res["app"].get("identical_runs") == res["app"].get("runs"))
json.dump(res, open(os.path.join(out, "android-report.json"), "w"), indent=1)
print(json.dumps(res, indent=1))
PY
rm -f "$OUT"/frame_*.bmp "$OUT/kernel-arch.txt" "$OUT/abilist.txt"
cat "$OUT/logcat-recomp.txt" | head -8
exit 0
