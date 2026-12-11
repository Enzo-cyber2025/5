#!/usr/bin/env bash
# The recompiled game as an Android app, on real ARM64 Android running in a container
# (redroid) on the ARM64 CI runner. Live session, as demo_live.sh:
#   - new input lines from ci-results/recomp/demo-live/input.txt on the branch (after the last
#     "# session" line) are carried out with Android's own input tool, as a finger would:
#       tap X Y | hold X Y MS (in the background, so holds can overlap) | swipe X1 Y1 X2 Y2 MS |
#       text words | key ANDROID_KEY | pad ANDROID_KEY | padstate B LX LY RX RY LT RT | wait SECONDS | shot | restart | wipe | quit
#       waitlog SECONDS WORDS: waits until the app's Android log has a line with WORDS, SECONDS at most
#   - the device's screen (one JPEG) and a status text are published.
# Only screenshots and text leave the runner.
# usage: demo_android.sh <apk> <game data dir, or - > <minutes> <report dir>
#   "-": the device gets no game data folder at all; the data must be inside the package, or the package fetches it
#        by itself (the small package; then FETCH_LIST names the list of pieces and the report gets fetch-proof.txt).
set -uo pipefail
APK="$(realpath "$1")"; DATA="$2"; MINUTES="$3"; OUT="$4"; PKG=dev.recomp.ets2
[ "$DATA" = "-" ] || DATA="$(realpath "$DATA")"
R="ci-results/recomp/demo-live"; BRANCH="${BRANCH:?}"; W="$RUNNER_TEMP/android-run"
RIN="$R"
# LEAN=1 (the one short run of recomp-lean.yml): nothing is committed while the device runs and the branch is not
# read again; the input is the block after the last "# session" line as it is in this checkout, and a screenshot
# is kept in the report about once a minute.
[ "${LEAN:-0}" = 1 ] && R="$OUT"
mkdir -p "$OUT" "$R" "$W"; LOG="$OUT/android.log"
git config user.name 'recomp CI'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
python3 -c 'import PIL' 2>/dev/null || pip install --quiet --break-system-packages pillow 2>/dev/null || true
{
  echo "host: $(uname -m), $(nproc) cores, $(free -g | awk 'NR==2 {print $2}') GiB"
  echo "package: $(stat -c %s "$APK") bytes"
  if [ "$DATA" = "-" ]; then echo "game data: no folder is given to the device; only the package is installed"
  else echo "game data: $(find "$DATA" -maxdepth 1 -type f | wc -l) files, $(du -sm "$DATA" | cut -f1) MiB"; ls "$DATA" | head -30 | tr '\n' ' '; echo; fi
  echo "free space on the runner: $(df -BM --output=avail / | tail -1 | tr -d ' ')"
} > "$LOG" 2>&1
# What the container gets from the runner: the game data folder (older way), or nothing but the folder that holds
# the package file, read-only, used only if `adb install` itself cannot carry a file this large.
MOUNT=()
if [ "$DATA" = "-" ]; then chmod a+rx "$(dirname "$APK")"; chmod a+r "$APK"; MOUNT=(-v "$(dirname "$APK"):/data/local/tmp/pkg:ro")
else chmod -R a+rX "$DATA"; MOUNT=(-v "$DATA:/data/local/tmp/ets2demo:ro"); fi
sudo apt-get install -y -qq "linux-modules-extra-$(uname -r)" > /dev/null 2>&1 || true
sudo apt-get install -y -qq adb > /dev/null 2>&1 || sudo apt-get install -y -qq android-tools-adb > /dev/null 2>&1
sudo modprobe binder_linux devices="binder,hwbinder,vndbinder" >> "$LOG" 2>&1 || sudo modprobe binder_linux >> "$LOG" 2>&1
booted=0
for IMAGE in redroid/redroid:14.0.0_64only-latest redroid/redroid:13.0.0_64only-latest; do
  docker rm -f redroid > /dev/null 2>&1
  docker run -d --name redroid --privileged -p 5555:5555 "${MOUNT[@]}" "$IMAGE" \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_width=1280 androidboot.redroid_height=720 androidboot.redroid_dpi=160 > "$W/docker.out" 2>&1 || { tail -2 "$W/docker.out" >> "$LOG"; continue; }
  for i in $(seq 1 90); do
    sleep 2
    adb connect localhost:5555 > /dev/null 2>&1
    [ "$(adb -s localhost:5555 shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && { booted=1; break; }
    [ -z "$(docker ps -q -f name=redroid)" ] && break
  done
  [ "$booted" = 1 ] && { echo "Android image $IMAGE booted after $((i * 2)) s" >> "$LOG"; break; }
  docker logs redroid 2>&1 | tail -15 >> "$LOG"
done
if [ "$booted" != 1 ]; then
  echo "RESULT: Android did not boot" | tee -a "$LOG"
  [ "${REQUIRE_MEDIA_LOG:-0}" != 1 ] || exit 1
  exit 0
fi
export ANDROID_SERIAL=localhost:5555
A() { adb shell "$@" 2>/dev/null | tr -d '\r'; }
{
  echo "android $(A getprop ro.build.version.release), abi $(A getprop ro.product.cpu.abilist), display $(A wm size)"
  echo "vulkan driver on this Android: $(A cmd gpu vkjson | grep -m1 -o '"driverName" : "[^"]*"') $(A cmd gpu vkjson | grep -m1 -o '"deviceName" : "[^"]*"')"
  echo "game data folders on the device before the install: /data/local/tmp/ets2demo: $(A ls /data/local/tmp/ets2demo 2>&1 | head -20 | tr '\n' ' '); /sdcard/ETS2Demo: $(A ls /sdcard/ETS2Demo 2>&1 | head -3 | tr '\n' ' ')"
  echo "free space on the device: $(A df -h /data | tail -1)"
} >> "$LOG" 2>&1
A cmd gpu vkjson | head -c 400000 > "$OUT/vulkan-device.json.txt" 2>/dev/null   # the device's Vulkan features, limits and extensions
A settings put global hide_error_dialogs 1; A settings put secure immersive_mode_confirmations confirmed
sleep 6
CONF_ENV="$(sed -n 's/^android_env=//p' "$(dirname "$0")/demo_live.conf" 2>/dev/null | tail -n 1 | tr -d '"')"   # extra NAME=VALUE settings for this session, space separated
ANDROID_ENV="${ANDROID_ENV:-} $CONF_ENV"
printf '%s\n' "LIBGL_ALWAYS_SOFTWARE=1" "MESA_DEBUG=1" "RECOMP_VK_LOG=${RECOMP_VK_LOG:-8}" "RECOMP_MIN_FPS=${RECOMP_MIN_FPS:-12}" ${ANDROID_ENV:-} > "$W/ets2-env.txt"   # the Vulkan driver of this test device is a software one
adb push "$W/ets2-env.txt" /data/local/tmp/ets2-env.txt > /dev/null 2>&1; A chmod 644 /data/local/tmp/ets2-env.txt
adb shell "echo '0 0 0 0 0 0 0' > /data/local/tmp/ets2-pad.txt; chmod 644 /data/local/tmp/ets2-pad.txt" < /dev/null > /dev/null 2>&1
adb logcat -c
( adb logcat -v time -s RECOMP:I 2> /dev/null < /dev/null | sed -u 's/^\([0-9-]* [0-9:.]*\).*RECOMP *: /\1 /' > "$W/app-logcat.txt" ) &      # everything the app itself says, kept from the start
# The install, as a person does it with a computer: adb install. Everything it and Android's package manager say is kept.
t0=$(date +%s)
timeout 3000 adb install -r "$APK" > "$OUT/install.txt" 2>&1; rc=$?
{
  echo "install: adb install -r of $(stat -c %s "$APK") bytes, exit $rc after $(( $(date +%s) - t0 )) s"
  tail -n 6 "$OUT/install.txt" | cut -c1-600 | sed 's/^/install: /'
} >> "$LOG"
if ! grep -q '^Success' "$OUT/install.txt" && [ "$DATA" = "-" ] && ! grep -q 'Failure \[' "$OUT/install.txt"; then
  # adb itself gave up (not Android's package manager): let the package manager read the file directly
  t0=$(date +%s)
  adb shell "pm install -r /data/local/tmp/pkg/$(basename "$APK")" < /dev/null > "$OUT/install.txt" 2>&1; rc=$?
  { echo "install: second way, pm install -r of the same file from a read-only folder, exit $rc after $(( $(date +%s) - t0 )) s"; tail -n 6 "$OUT/install.txt" | cut -c1-600 | sed 's/^/install: /'; } >> "$LOG"
fi
adb logcat -d 2>/dev/null | grep -iE "PackageManager|PackageInstaller|installd|ziparchive|StrictJar|ApkSignature|INSTALL_|SignatureScheme|$PKG" | grep -v "RECOMP *:" | tail -n 80 | cut -c1-400 > "$OUT/install-logcat.txt"
if grep -q '^Success' "$OUT/install.txt"; then
  {
    echo "RESULT install: Android accepted the package"
    [ -n "${GITHUB_OUTPUT:-}" ] && echo "installed=1" >> "$GITHUB_OUTPUT"
    echo "installed package file: $(A pm path "$PKG" | head -1), $(A stat -c %s "$(A pm path "$PKG" | head -1 | sed 's/^package://')") bytes"
    A dumpsys package "$PKG" | grep -E "apkSigningVersion|targetSdk|versionName|primaryCpuAbi|requested permissions|install permissions" | sed 's/^ */  /' | head -8
    echo "free space on the device after the install: $(A df -h /data | tail -1)"
    # byte for byte, on the device: the file Android keeps after the install against the file that was built
    inst="$(A pm path "$PKG" | head -1 | sed 's/^package://')"; t1=$(date +%s)
    h_dev="$(adb shell "sha256sum '$inst'" < /dev/null 2>/dev/null | tr -d '\r' | cut -d' ' -f1)"; h_built="$(sha256sum "$APK" | cut -d' ' -f1)"
    echo "sha256 of the package as built:              $h_built"
    echo "sha256 of the file Android keeps installed:  $h_dev (computed on the device in $(( $(date +%s) - t1 )) s)"
    if [ -n "$h_dev" ] && [ "$h_dev" = "$h_built" ]; then echo "RESULT installed file: byte for byte the package that was built ($(stat -c %s "$APK") bytes)"; else echo "RESULT installed file: NOT the same as the package that was built"; fi
  } >> "$LOG" 2>&1
else
  {
    echo "RESULT install: Android did NOT accept the package; its words are above, the package manager's log lines follow"
    tail -n 40 "$OUT/install-logcat.txt"
  } >> "$LOG" 2>&1
  docker rm -f redroid > /dev/null 2>&1
  [ "${REQUIRE_MEDIA_LOG:-0}" != 1 ] || exit 1
  exit 0
fi
A am start -n "$PKG/android.app.NativeActivity" | tail -1 >> "$LOG"

start=$(date +%s); consumed=0; shots=0; last_pub=0; last_sum=""; due=$((start + 25)); : > "$W/input.txt"; : > "$W/input.log"
alive() { [ -n "$(A pidof "$PKG")" ]; }
gamefile() { adb exec-out run-as "$PKG" cat "files/root/c/Users/player/Documents/Euro Truck Simulator 2/$1" 2>/dev/null < /dev/null; }
applog() {
  adb exec-out sh -c 'f=$(ls -1t /sdcard/Documents/ETS2/logs/recomp-*.log 2>/dev/null | head -n 1); [ -n "$f" ] && cat "$f"' 2>/dev/null < /dev/null \
    || adb exec-out cat "/sdcard/Android/data/$PKG/files/recomp.log" 2>/dev/null < /dev/null \
    || adb exec-out run-as "$PKG" cat files/recomp.log 2>/dev/null < /dev/null
}
# Names for host addresses in a stop report: the symbol table of the library inside the package (it stays on the runner).
( cd "$W" && unzip -o -q "$APK" 'lib/arm64-v8a/libets2.so' -d apk 2>/dev/null && nm -n --defined-only apk/lib/arm64-v8a/libets2.so 2>/dev/null | grep -E ' [TtWw] ' > syms.txt; rm -rf apk )
echo "symbols for stop reports: $(wc -l < "$W/syms.txt" 2>/dev/null || echo 0)" >> "$LOG"
( sleep 45; { echo "--- where the app found the game's data (45 s after the start)"; adb logcat -d -s RECOMP:I 2>/dev/null | sed 's/^.*RECOMP *: //' | grep -E "^RECOMP_(PACKAGE|EMBED|ROOT|NODATA)" | head -6 | cut -c1-300
    echo "the app's files on the device (KiB really used): $(adb shell run-as "$PKG" du -sk files 2>/dev/null < /dev/null | tr -d '\r' | tr '\n' ' ')"
    echo "C:\\game as the game sees it: $(adb shell run-as "$PKG" ls -l files/root/c/game 2>/dev/null < /dev/null | tr -d '\r' | awk 'NR>1 {printf "%s=%s ", $NF, $5}')"; } >> "$LOG" 2>&1 ) &
LOOP="$(sed -n 's/^android_loop=//p' "$(dirname "$0")/demo_live.conf" 2>/dev/null | tail -n 1)"   # 1: a stop of the game does not end the session (the input goes on with "wipe")
: > "$W/crashes.txt"; : > "$W/crash-sums.txt"
# The game stopped by itself: keep its report (the app starts a new log the next time it runs).
save_crash() {
  applog > "$W/dead.log" 2>/dev/null
  grep -qE '^\[recomp\] (crash|fatal)' "$W/dead.log" || return 0
  local sum; sum="$(md5sum < "$W/dead.log" | cut -c1-32)"
  grep -qx "$sum" "$W/crash-sums.txt" 2>/dev/null && return 0
  echo "$sum" >> "$W/crash-sums.txt"
  {
    echo "=== stop $(wc -l < "$W/crash-sums.txt"), session second $(( $(date +%s) - start ))"
    echo "--- last input commands"; tail -n 6 "$W/input.log"
    echo "--- the report"
    sed -n '/^\[recomp\] \(crash\|fatal\)/,$p' "$W/dead.log" | grep -vE '^\[api\]|^\[tail\]' | head -n 120 | cut -c1-400 | python3 "$(dirname "$0")/demo_symbolize.py" "$W/syms.txt"
    echo "--- last Windows calls before it (newest last)"; grep -E '^\[tail\]' "$W/dead.log" | tail -n 60 | cut -c1-300
    echo "--- runtime log right before it"; grep -vE '^\[api\]|^\[tail\]|^\[audio\]|^\[gl\] frame|^\[vk\] so far' "$W/dead.log" | sed '/^\[recomp\] \(crash\|fatal\)/,$d' | tail -n 12 | cut -c1-240
    echo "--- the game's log, last lines"; gamefile game.log.txt | tail -n 14 | tr -d '\r' | cut -c1-200
    echo
  } >> "$W/crashes.txt" 2>&1
}
# input executor: one command after the other, in the background
( tail -n +1 -f "$W/input.txt" 2>/dev/null | while IFS= read -r line; do
    set -- $line
    case "${1:-}" in
      tap) adb shell input tap "$2" "$3" < /dev/null ;;
      hold) adb shell input swipe "$2" "$3" "$2" "$3" "$4" < /dev/null & ;;
      swipe) adb shell input swipe "$2" "$3" "$4" "$5" "${6:-300}" < /dev/null ;;
      text) shift; adb shell input text "$(printf '%s' "$*" | sed 's/ /%s/g')" < /dev/null ;;
      key) adb shell input keyevent "$2" < /dev/null ;;
      pad) adb shell input gamepad keyevent "$2" < /dev/null ;;
      padstate) shift; adb shell "echo '$*' > /data/local/tmp/ets2-pad.txt; chmod 644 /data/local/tmp/ets2-pad.txt" < /dev/null ;;   # with env RECOMP_PAD_FILE=/data/local/tmp/ets2-pad.txt: BUTTONS(hex) LX LY RX RY LT RT      # a controller button (Android key code: 96 A, 97 B, 99 X, 100 Y, 108 Start)
      wait) sleep "$2" ;;
      keep) adb exec-out screencap -p > "$W/keep.png" 2>/dev/null < /dev/null     # LEAN: this very screen goes into the report as keep-NAME.jpg
           python3 -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGB").save(sys.argv[2], "JPEG", quality=72)' "$W/keep.png" "$OUT/keep-${2:-x}.jpg" 2>/dev/null < /dev/null || true ;;
      waitlog) lim="$2"; shift 2; t_w=$(date +%s)
           while ! grep -qF -- "$*" "$W/app-logcat.txt" 2> /dev/null && [ $(( $(date +%s) - t_w )) -lt "$lim" ]; do sleep 2; done
           echo "second $(( $(date +%s) - start )): waited $(( $(date +%s) - t_w )) s for '$*': $(grep -qF -- "$*" "$W/app-logcat.txt" 2> /dev/null && echo seen || echo 'NOT seen')" >> "$W/input.log" ;;
      env) shift; n="${1%%=*}"; grep -v "^$n=" "$W/ets2-env.txt" > "$W/ets2-env.new"; echo "$*" >> "$W/ets2-env.new"; mv "$W/ets2-env.new" "$W/ets2-env.txt"
           adb push "$W/ets2-env.txt" /data/local/tmp/ets2-env.txt > /dev/null 2>&1 < /dev/null ;;
      unenv) grep -v "^$2=" "$W/ets2-env.txt" > "$W/ets2-env.new"; mv "$W/ets2-env.new" "$W/ets2-env.txt"
           adb push "$W/ets2-env.txt" /data/local/tmp/ets2-env.txt > /dev/null 2>&1 < /dev/null ;;
      restart) save_crash; : > "$W/restarting"; applog > "$W/phase-$(( $(ls "$W"/phase-*.log 2> /dev/null | wc -l) + 1 )).log" 2> /dev/null   # the app starts its log anew: what it said so far is kept
           adb shell am force-stop "$PKG" < /dev/null; sleep 1
           adb shell am start -n "$PKG/android.app.NativeActivity" < /dev/null > /dev/null 2>&1; sleep 4; rm -f "$W/restarting" ;;
      wipe) save_crash; : > "$W/restarting"; adb shell am force-stop "$PKG" < /dev/null; sleep 1      # forget the profile and settings, start again
           adb shell "run-as $PKG rm -rf 'files/root/c/Users/player/Documents/Euro Truck Simulator 2'" < /dev/null > /dev/null 2>&1
           adb shell "rm -rf '/data/data/$PKG/files/root/c/Users/player/Documents/Euro Truck Simulator 2'" < /dev/null > /dev/null 2>&1
           adb shell am start -n "$PKG/android.app.NativeActivity" < /dev/null > /dev/null 2>&1; sleep 4; rm -f "$W/restarting" ;;
      ''|'#'*) continue ;;
      *) echo "not understood: $line" >> "$W/input.log"; continue ;;
    esac
    echo "second $(( $(date +%s) - start )): done: $line" >> "$W/input.log"
  done ) &
EXEC=$!
publish() {
  local now; now=$(date +%s)
  adb exec-out screencap -p > "$W/screen.png" 2>/dev/null
  python3 - "$W/screen.png" "$R/frame.jpg" <<'PY' 2>/dev/null || true
import sys
from PIL import Image
Image.open(sys.argv[1]).convert("RGB").save(sys.argv[2], "JPEG", quality=72)
PY
  applog > "$W/recomp.log" 2>/dev/null
  {
    echo "ANDROID session second: $((now - start)) of $((MINUTES * 60)); app running: $(alive && echo yes || echo no); screenshots published: $shots"
    echo "commands taken so far: $consumed"
    echo "stops of the game kept so far: $(wc -l < "$W/crash-sums.txt")"
    echo "install: $(grep -m1 '^RESULT install' "$LOG" | cut -c1-200)"
    echo "game data: $(grep -m1 -E '^\[app\] game data' "$W/recomp.log" 2>/dev/null || echo 'no line about data inside the package in the log yet')"
    echo "--- last input commands"
    tail -n 8 "$W/input.log"
    if grep -q "RECOMP_FETCH" "$W/app-logcat.txt" 2> /dev/null; then echo "--- the app fetching its data (last lines)"; grep "RECOMP_FETCH" "$W/app-logcat.txt" | tail -n 5 | cut -c1-260; fi
    echo "--- app (logcat)"
    adb logcat -d -s RECOMP:I 2>/dev/null | sed 's/^.*RECOMP *: //' | tail -n 8 | cut -c1-200
    echo "--- OpenGL"
    grep -E '^\[gl\] (OpenGL on the host|OSMesa|EGL|context|no |cannot|wgl)' "$W/recomp.log" | sort -u | head -6 | cut -c1-220
    echo "--- OpenGL ES of the device (when the app draws that way): $(grep -cE '^\[gl\] OpenGL ES' "$W/recomp.log") lines; the first ones"
    grep -E '^\[gl\] OpenGL ES' "$W/recomp.log" | head -40 | cut -c1-700
    grep -E '^\[gl\] (self-test|extensions)' "$W/recomp.log" | tail -3 | cut -c1-900
    echo "--- Vulkan, as Mesa uses it"
    grep -E '^\[vk\]' "$W/recomp.log" | grep -v '^\[vk\] vkext' | head -60 | cut -c1-700
    grep -E '^\[vk\] so far' "$W/recomp.log" | tail -1
    echo "--- OpenGL frames"
    grep -E '^\[gl\] frame [0-9]' "$W/recomp.log" | tail -2
    grep -E '^\[gl\] frames' "$W/recomp.log" | tail -2
    echo "--- settings given to the app"; tr '\n' ' ' < "$W/ets2-env.txt"; echo
    echo "--- processor use per thread"
    A top -H -b -n 1 -p "$(A pidof "$PKG")" -o %CPU,CMD 2>/dev/null | sed -n '6,16p'
    echo "--- where the time goes (the app's own measurements, last lines)"
    grep -E '^\[gl\] (time of the presenting thread|processor time over the same|inside the call that presents)' "$W/recomp.log" | tail -n 3 | cut -c1-400
    echo "--- the whole machine: processors $(nproc), load $(cut -d' ' -f1-3 /proc/loadavg); memory in MB: $(free -m | awk '/^Mem/{print "total " $2 ", used " $3 ", free " $4 ", file cache " $6 ", available " $7}')"
    echo "--- busiest processes of the Android system (processor use, name)"
    A top -b -n 1 -o %CPU,CMDLINE 2>/dev/null | sed -n '6,12p' | cut -c1-120
    echo "--- the game's log, last lines"
    gamefile game.log.txt | tail -n 12 | tr -d '\r' | cut -c1-200
    echo "--- runtime, last lines"
    grep -vE '^\[api\]|^\[tail\]|GetProcAddress: .* is not provided|module not provided: api-ms' "$W/recomp.log" | tail -n 14 | cut -c1-220
    echo "--- Mesa, zink and Vulkan driver messages in Android's log (count, message)"
    adb logcat -d 2>/dev/null | grep -iE "mesa|zink|swiftshader|vulkan|SPIR" | grep -vE "RECOMP *:" | sed -E 's/^[0-9-]+ +[0-9:.]+ +[0-9]+ +[0-9]+ //' | sort | uniq -c | sort -rn | head -25 | cut -c1-330
    echo "--- crashes reported by Android"
    adb logcat -d 2>/dev/null | grep -E "FATAL|DEBUG   :|Fatal signal|$PKG.*(died|crash)|dlopen failed|linker" | tail -n 12 | cut -c1-220
  } > "$R/status.txt" 2>&1
  head -c 300000 "$W/crashes.txt" > "$R/stops.txt"
  if [ "${LEAN:-0}" = 1 ]; then
    if [ $((now - ${last_keep:-0})) -ge 50 ] && [ "$shots" -lt 14 ] && [ -s "$R/frame.jpg" ]; then
      cp "$R/frame.jpg" "$OUT/shot-$(printf %02d "$shots")-second-$((now - start)).jpg" 2>/dev/null && shots=$((shots + 1)); last_keep=$now
    fi
    last_pub=$now; return 0
  fi
  git add -f "$R/frame.jpg" "$R/status.txt" "$R/stops.txt" 2>/dev/null
  if ! git diff --cached --quiet; then
    git commit -q -m "ci(recomp): Android live session screen at second $((now - start)) [skip ci]"
    for attempt in 1 2 3; do
      if git pull -q --rebase origin "$BRANCH" && git push -q origin "HEAD:$BRANCH"; then break; fi
      sleep 3
    done
    shots=$((shots + 1))
  fi
  last_pub=$now
}
while :; do
  now=$(date +%s)
  [ $((now - start)) -ge $((MINUTES * 60)) ] && { echo "live session: time is up" >> "$LOG"; break; }
  if [ -e "$W/restarting" ]; then dead=0
  elif ! alive; then
    dead=$((${dead:-0} + 1))
    if [ "$dead" -eq 4 ]; then
      save_crash
      if [ "$LOOP" = 1 ]; then echo "second $((now - start)): the app stopped; the session goes on" >> "$LOG"; due=$now
      else echo "live session: the app is not running any more" >> "$LOG"; break; fi
    fi
  else dead=0; fi
  if [ "${LEAN:-0}" = 1 ] || git fetch -q origin "$BRANCH" 2>/dev/null; then
    if [ "${LEAN:-0}" = 1 ]; then cp "$RIN/input.txt" "$W/remote-input.txt" 2>/dev/null || : > "$W/remote-input.txt"
    else git show "FETCH_HEAD:$R/input.txt" > "$W/remote-input.txt" 2>/dev/null || : > "$W/remote-input.txt"; fi
    mark=$(grep -n '^# session' "$W/remote-input.txt" | tail -1 | cut -d: -f1); mark=${mark:-0}
    total=$(wc -l < "$W/remote-input.txt"); avail=$((total - mark))
    if [ "$avail" -gt "$consumed" ]; then
      tail -n +"$((mark + consumed + 1))" "$W/remote-input.txt" > "$W/new-input.txt"
      if grep -qx 'quit' "$W/new-input.txt"; then echo "live session: quit requested" >> "$LOG"; break; fi
      grep -vx 'shot' "$W/new-input.txt" >> "$W/input.txt"
      consumed=$avail; due=$((now + 6))
    fi
  fi
  # every minute: the memory map of the game's process, for the report on executable memory (nojit_maps.py)
  if [ $((now - ${last_maps:-0})) -ge 60 ] && alive; then
    last_maps=$now
    mp=$(A pidof "$PKG" < /dev/null | awk '{print $1}')
    adb shell "cat /proc/$mp/maps" 2>/dev/null < /dev/null | tr -d '\r' > "$W/maps.one"
    [ -s "$W/maps.one" ] || adb shell "run-as $PKG cat /proc/$mp/maps" 2>/dev/null < /dev/null | tr -d '\r' > "$W/maps.one"
    { echo "@sample $((now - start))"; cat "$W/maps.one"; } >> "$W/maps.txt"
  fi
  now=$(date +%s)
  if [ "$due" -gt 0 ] && [ "$now" -ge "$due" ]; then due=0; publish
  elif [ $((now - last_pub)) -ge 20 ]; then
    sum=$(adb exec-out screencap -p 2>/dev/null | md5sum | cut -c1-32)
    if [ "$sum" != "$last_sum" ] || [ $((now - last_pub)) -ge 120 ]; then last_sum=$sum; publish; fi
  fi
  sleep 3
done
publish
kill "$EXEC" 2>/dev/null
{
  echo "--- end of the session: second $(( $(date +%s) - start )), app running: $(alive && echo yes || echo no)"
  echo "--- game data: $(grep -m1 -E '^\[app\] game data' "$W/recomp.log" 2>/dev/null || echo 'no line about data inside the package in the log')"
  echo "--- files of the game opened inside the package: $(grep -c 'inside the package' "$W/recomp.log" 2>/dev/null)"; grep -m4 'CreateFile.*inside the package' "$W/recomp.log" 2>/dev/null | cut -c1-260
  echo "--- app (logcat)"; adb logcat -d -s RECOMP:I 2>/dev/null | sed 's/^.*RECOMP *: //' | tail -n 40 | cut -c1-220
  echo "--- Mesa, zink and Vulkan driver messages in Android's log (count, message)"
  adb logcat -d 2>/dev/null | grep -iE "mesa|zink|swiftshader|vulkan|SPIR" | grep -vE "RECOMP *:" | sed -E 's/^[0-9-]+ +[0-9:.]+ +[0-9]+ +[0-9]+ //' | sort | uniq -c | sort -rn | head -80 | cut -c1-400
  echo "--- crashes reported by Android"; adb logcat -d 2>/dev/null | grep -E "FATAL|DEBUG   :|Fatal signal|dlopen failed" | tail -n 60 | cut -c1-240
} >> "$LOG" 2>&1
{ cat "$W"/phase-*.log 2> /dev/null; applog; } > "$W/recomp.full.log" 2>/dev/null     # every start of the app in this session (the command "restart" keeps the log so far)
LOG_DESTINATION_OK=0
MEDIA_LOG_INFO="$(adb exec-out sh -c 'f=$(ls -1t /sdcard/Documents/ETS2/logs/recomp-*.log 2>/dev/null | head -n 1); [ -n "$f" ] && [ -s "$f" ] && printf "%s|%s\n" "$f" "$(wc -c < "$f")"' 2>/dev/null | tr -d '\r' | head -n 1)"
MEDIA_LOG_PATH=${MEDIA_LOG_INFO%%|*}; MEDIA_LOG_BYTES=${MEDIA_LOG_INFO#*|}; MEDIA_LOG_BYTES=${MEDIA_LOG_BYTES//[^0-9]/}
if [[ "$MEDIA_LOG_PATH" == /sdcard/Documents/ETS2/logs/recomp-*.log && "$MEDIA_LOG_BYTES" =~ ^[1-9][0-9]*$ ]]; then
  LOG_DESTINATION_OK=1
  echo "RESULT log destination: $MEDIA_LOG_PATH, $MEDIA_LOG_BYTES bytes" >> "$LOG"
else
  echo "RESULT log destination: NOT VERIFIED; no nonempty log under /sdcard/Documents/ETS2/logs" >> "$LOG"
fi
# The small package: the data files the app fetched by itself, as they are on the device, against the list of pieces
# (SHA-256 of each piece, computed on the device) and against the SHA-256 of the whole files of the installer.
if [ -n "${FETCH_LIST:-}" ] && [ -s "${FETCH_LIST:-}" ]; then
  {
    echo "the small package on Android: the game's data, fetched by the app itself (android/game/fetch_files.c, java.net through JNI)"
    echo "what the device had before: no game data folder; the package holds none ($(unzip -Z1 "$APK" 2> /dev/null | grep -c '^assets/game/') entries under assets/game)"
    echo "--- the app's own lines"
    grep -E "RECOMP_(NODATA|FETCH (start|result|no room|piece)|ROOT)" "$W/app-logcat.txt" | head -60 | cut -c1-330
    echo "--- progress lines: $(grep -c 'RECOMP_FETCH .* MB' "$W/app-logcat.txt"); first, some, last"
    grep -E "RECOMP_FETCH .* of [0-9]* MB" "$W/app-logcat.txt" | awk '{l[NR] = $0} END {s = int(NR / 8) + 1; for (i = 1; i <= NR; i += s) print l[i]; if ((NR - 1) % s) print l[NR]}' | cut -c1-260
    echo "--- times the app was started in this session: $(grep -c 'RECOMP_HOST' "$W/app-logcat.txt"); times a fetch was started: $(grep -c 'RECOMP_FETCH start' "$W/app-logcat.txt")"
    DD="files/data"; AS="run-as $PKG"      # the app's own folder: only the app's user can read it
    echo "--- the folder on the device (<the app's internal files>/data, read as the app's user)"
    adb shell "$AS ls -l $DD" < /dev/null 2>&1 | tr -d '\r' | awk 'NR > 1 {print "  " $NF ": " $5 " bytes"}'
    echo "--- every piece, read on the device from the finished files (dd | sha256sum there), against the list"
    np=0; okp=0; prev=""; off=0
    while read -r sha size asset file; do
      [ "$file" = "$prev" ] || off=0
      prev="$file"; np=$((np + 1))
      # pieces start at whole MiB (they are 1 GiB each); only the last piece of a file is not a whole number of MiB long, and it ends where the file ends
      got="$(adb shell "$AS dd if=$DD/$file bs=1048576 skip=$((off / 1048576)) count=$(( (size + 1048575) / 1048576 )) 2> /dev/null | sha256sum" < /dev/null 2> /dev/null | tr -d '\r' | cut -d' ' -f1)"
      [ $((off % 1048576)) = 0 ] || got="piece does not start at a whole MiB"
      [ "$got" = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 ] && got="nothing could be read"
      if [ "$got" = "$sha" ]; then okp=$((okp + 1)); echo "  $asset | $size bytes at byte $off of $file | identical | $got"; else echo "  $asset | $size bytes at byte $off of $file | DIFFERENT: ${got:-not readable}"; fi
      off=$((off + size))
    done < "$FETCH_LIST"
    echo "--- whole files on the device against the SHA-256 measured from the publisher's installer (data-sha256.txt)"
    nf=0; okf=0
    for file in $(awk '{print $4}' "$FETCH_LIST" | sort -u); do
      nf=$((nf + 1)); want="$(awk -v f="$file" '$3 == f {print $1}' "$OUT/data-sha256.txt" 2> /dev/null)"
      got="$(adb shell "$AS sha256sum $DD/$file" < /dev/null 2> /dev/null | tr -d '\r' | cut -d' ' -f1)"
      if [ -n "$want" ] && [ "$got" = "$want" ]; then okf=$((okf + 1)); echo "  $file | identical | $got"; else echo "  $file | DIFFERENT: on the device ${got:-not readable}, the installer's ${want:-not known}"; fi
    done
    echo "left in the folder that is not a finished file: $(adb shell "$AS ls $DD" < /dev/null 2> /dev/null | tr -d '\r' | grep -E '\.(part|state)$' | tr '\n' ' ')"
    echo "space the app's files take on the device: $(adb shell "$AS du -sm files" < /dev/null 2> /dev/null | tr -d '\r' | cut -f1) MiB"
    echo "RESULT fetch on Android: $okp of $np pieces and $okf of $nf files byte for byte the installer's"
  } > "$OUT/fetch-proof.txt" 2>&1
  tail -n 1 "$OUT/fetch-proof.txt" >> "$LOG"
fi
python3 "$(dirname "$0")/nojit_maps.py" "$W/maps.txt" > "$OUT/nojit-runtime.txt" 2>&1 || true
# Byte for byte, as the game reads: with RECOMP_HASH_DATA=1 the app reads every data file through the function the
# game's reads go through and logs its SHA-256 (runtime/win32_ext8.c). Compared here with the files of the installer.
{
  echo "what the app read on Android through the game's file layer, against the files of the installer (data-sha256.txt)"
  n=0; ok=0
  if [ -s "$OUT/data-sha256.txt" ]; then
    while read -r want size rel; do
      n=$((n + 1))
      line="$(grep -E "^\[w32\] proof: .*/$(printf '%s' "$rel" | sed 's/[.[\*^$]/\\&/g'): " "$W/recomp.full.log" 2>/dev/null | tail -1)"
      got="$(printf '%s' "$line" | sed -n 's/.* sha256 \([0-9a-f]*\).*/\1/p')"; read_b="$(printf '%s' "$line" | sed -n 's/.*: \([0-9]*\) of [0-9]* bytes.*/\1/p')"
      if [ -n "$got" ] && [ "$got" = "$want" ] && [ "$read_b" = "$size" ]; then ok=$((ok + 1)); echo "$rel | $size bytes | identical | $got"
      else echo "$rel | $size bytes | ${got:+DIFFERENT: the app read $read_b bytes, sha256 }${got:-not read by the app (no line in its log)}"; fi
    done < "$OUT/data-sha256.txt"
  fi
  grep -E '^\[w32\] proof: done' "$W/recomp.full.log" 2>/dev/null | tail -1
  echo "RESULT read on Android: $ok of $n files byte for byte the files of the installer"
} > "$OUT/data-proof-android.txt" 2>&1
cat "$OUT/data-proof-android.txt" | tail -3 >> "$LOG"
{ echo; echo "--- what the game's library wrote about executable memory and about where the time goes (first and last lines)"
  grep -E "executable memory asked for" "$W/recomp.full.log" | sed -n '1p;$p' | cut -c1-300
  grep -E "time of the presenting thread|processor time over the same|inside the call that presents" "$W/recomp.full.log" | tail -n 36 | cut -c1-400; } >> "$OUT/nojit-runtime.txt" 2>&1
grep -vE '^\[api\]|^\[tail\]|^\[glmap\] ' "$W/recomp.full.log" | cut -c1-1000 > "$W/recomp.short.log"
if [ "$(wc -c < "$W/recomp.short.log")" -gt 160000 ]; then      # long session: the start and the end
  { head -c 90000 "$W/recomp.short.log"; printf '\n--- (middle left out) ---\n'; tail -c 70000 "$W/recomp.short.log"; } > "$OUT/recomp.log.txt"
else cp "$W/recomp.short.log" "$OUT/recomp.log.txt"; fi
{ echo "--- last Windows calls recorded at a stop (newest last)"; grep -E '^\[tail\]' "$W/recomp.full.log" | tail -n 40; } >> "$OUT/recomp.log.txt"
# the renderer written on Vulkan (RECOMP_GFX=vulkan, runtime/vkr.c): what it said about itself, from the whole log
if grep -q '^\[vkr\] ' "$W/recomp.full.log" 2>/dev/null; then
  { echo "what the renderer written on Vulkan (runtime/vkr.c) logged in this session"
    grep -E '^\[vkr\] (renderer written|shader pack)' "$W/recomp.full.log" | head -4 | cut -c1-400
    grep -E '^\[gl\] (drawing with|the renderer written|OpenGL on the host)' "$W/recomp.full.log" | head -5 | cut -c1-400
    echo "--- asked for and not done (each kind is logged once)"; grep -E '^\[vkr\] NOT DONE' "$W/recomp.full.log" | sort | uniq -c | sort -rn | head -80 | cut -c1-300
    echo "--- shaders the game sent that are not among those made ahead of time: $(grep -c '^\[vkr\] SHADER MISSING' "$W/recomp.full.log")"
    grep -E '^\[vkr\] SHADER MISSING' "$W/recomp.full.log" | head -12 | cut -c1-200
    echo "--- other messages (how often)"; grep -E '^\[vkr\] ' "$W/recomp.full.log" | grep -vE 'NOT DONE|SHADER MISSING|REPORT|renderer written|shader pack|^\[vkr\] (BUFFERS|LATE|COPIES|BUFUSE|COPYLATE|DIRTY)' | sort | uniq -c | sort -rn | head -40 | cut -c1-300
    echo "--- counters (first three, last)"; grep -E '^\[vkr\] REPORT' "$W/recomp.full.log" | sed -n '1,3p;$p' | cut -c1-1300
    echo "--- how the game writes its buffers (first three, last)"; grep -E '^\[vkr\] BUFFERS' "$W/recomp.full.log" | sed -n '1,3p;$p' | cut -c1-1500
    echo "--- copies between buffers and texture uploads out of a buffer (first two, last)"; grep -E '^\[vkr\] COPIES' "$W/recomp.full.log" | sed -n '1,2p;$p' | cut -c1-900
    echo "--- what each of the most used buffers is used for (last report)"; grep -E '^\[vkr\] BUFUSE' "$W/recomp.full.log" | tail -1 | cut -c1-2400
    echo "--- sources of a copy the game changed before the device had copied: $(grep -cE '^\[vkr\] COPYLATE' "$W/recomp.full.log") lines"; grep -E '^\[vkr\] COPYLATE' "$W/recomp.full.log" | head -12 | cut -c1-500
    echo "--- starts of the app in this session: $(( $(ls "$W"/phase-*.log 2> /dev/null | wc -l) + 1 )); switches each start had:"; grep -E '^\[vkr\] (RECOMP_VKR_[A-Z_]*|validation layer)' "$W/recomp.full.log" | cut -c1-200 | head -12
    grep -E '^\[gl\] the finished picture is read back' "$W/recomp.full.log" | sort | uniq -c | cut -c1-240
    echo "--- new memory made loud (RECOMP_VKR_DIRTY)"; grep -E '^\[vkr\] DIRTY' "$W/recomp.full.log" | tail -1 | cut -c1-300
    echo "--- the app's settings, mouse and pictures per second (the app's own lines)"; grep -E 'RECOMP_(SETTINGS|MOUSE|FPS|QUIT)' "$W/app-logcat.txt" 2> /dev/null | sed 's/.*RECOMP_/RECOMP_/' | head -40 | cut -c1-260
    echo "--- the app's keyboard (the app's own lines): $(grep -c 'RECOMP_KEYB' "$W/app-logcat.txt" 2> /dev/null)"; grep 'RECOMP_KEYB' "$W/app-logcat.txt" 2> /dev/null | sed 's/.*RECOMP_KEYB/RECOMP_KEYB/' | head -60 | tr '\n' ';' | cut -c1-3000; echo
    echo "--- the device taken as behind (RECOMP_VKR_LATE): $(grep -cE '^\[vkr\] LATE' "$W/recomp.full.log") lines about memory the game changed while draws still had to read it"
    grep -E '^\[vkr\] (RECOMP_VKR_LATE|LATE)' "$W/recomp.full.log" | head -44 | cut -c1-500
    echo "--- the view while driving (the app's own lines): $(grep -c 'RECOMP_CAM' "$W/app-logcat.txt" 2> /dev/null)"
    grep 'RECOMP_CAM' "$W/app-logcat.txt" 2> /dev/null | head -30 | cut -c1-260
    echo "--- Khronos' validation layer (RECOMP_VKR_VALIDATE=1): kinds of messages $(grep -cE '^\[vkr\] VALIDATION (error|warning)' "$W/recomp.full.log")"
    grep -E '^\[vkr\] (validation layer|RECOMP_VKR_VALIDATE)' "$W/recomp.full.log" | head -3 | cut -c1-300
    grep -E '^\[vkr\] VALIDATION (error|warning)' "$W/recomp.full.log" | head -60 | cut -c1-760
    grep -E '^\[vkr\] VALIDATION REPORT' "$W/recomp.full.log" | tail -1 | cut -c1-300
    grep -E 'drawn by the Vulkan renderer' "$W/recomp.full.log" | sed -n '1,3p;$p' | cut -c1-200
    echo "--- the screen: do the finished pictures go to the window straight from the graphics processor, or does the main processor copy them?"
    grep -E '^\[vkr\] the screen' "$W/recomp.full.log" | head -12 | cut -c1-400
    grep -E 'pictures read back to the main processor' "$W/recomp.full.log" | sed -n '1,2p;$p' | cut -c1-300
    adb logcat -d -s RECOMP:I 2>/dev/null | sed 's/^.*RECOMP *: //' | grep -E '^RECOMP_(SCREEN|GFX|VULKAN_DEVICE|VULKAN_VERSION|VKR_GAVE_UP)' | sed -n '1,8p;$p' | cut -c1-300
    echo "RESULT vulkan renderer: frames $(grep -E '^\[vkr\] REPORT' "$W/recomp.full.log" | tail -1 | sed -n 's/.*: frames \([0-9]*\),.*/\1/p'), kinds of things asked for and not done $(grep -E '^\[vkr\] NOT DONE' "$W/recomp.full.log" | sort -u | wc -l), shaders missing $(grep -c '^\[vkr\] SHADER MISSING' "$W/recomp.full.log")"
  } > "$OUT/render-vulkan.txt" 2>&1
fi
save_crash
head -c 600000 "$W/crashes.txt" > "$OUT/stops.txt"
python3 "$(dirname "$0")/demo_symbolize.py" "$W/syms.txt" < "$OUT/recomp.log.txt" > "$W/named.txt" 2>/dev/null && [ -s "$W/named.txt" ] && cp "$W/named.txt" "$OUT/recomp.log.txt"
# Which functions of the game call OpenGL (RECOMP_GL_MAP=1): from the whole log, not the shortened one.
if grep -q '^\[glmap\] ' "$W/recomp.full.log" 2>/dev/null; then
  python3 "$(dirname "$0")/render_map.py" sites "$W/recomp.full.log" "$W/syms.txt" "$OUT" 2>&1 | tail -n 5 >> "$LOG"
  VT="$W/render-vtables.txt"
  ( cd "$(dirname "$0")" && git fetch -q origin "${BRANCH:-${GITHUB_HEAD_REF:-${GITHUB_REF_NAME:-HEAD}}}" 2>/dev/null && git show FETCH_HEAD:ci-results/recomp/demo/render-vtables.txt ) > "$VT" 2>/dev/null
  [ -s "$VT" ] && python3 "$(dirname "$0")/render_map.py" join "$VT" "$OUT/render-sites.txt" "$OUT/render-classes-used.txt" 2>&1 | tail -n 5 >> "$LOG"
  grep -vE '^\[glmap\] ' "$OUT/recomp.log.txt" > "$W/noglmap.txt" && cp "$W/noglmap.txt" "$OUT/recomp.log.txt"
  head -n 4 "$OUT/render-sites.txt" >> "$LOG" 2>/dev/null
  python3 "$(dirname "$0")/render_map.py" args "$W/recomp.full.log" "$OUT/render-args.txt" 2>&1 | tail -n 5 >> "$LOG"
  # The shader texts the game sent (RECOMP_SHADER_DUMP), against the texts in its archive. Only counts are published.
  SD="/sdcard/Android/data/$PKG/files/shaders-seen"
  mkdir -p "$W/seen" && adb exec-out tar -cf - -C "$SD" . 2>/dev/null < /dev/null | tar -xf - -C "$W/seen" 2>/dev/null
  if [ -n "$(ls "$W/seen" 2>/dev/null | head -1)" ]; then
    unzip -p "$APK" assets/game/effect.scs > "$W/effect.scs" 2>/dev/null
    python3 "$(dirname "$0")/render_map.py" shaders "$W/seen" "$W/effect.scs" "$OUT/render-shaders.txt" 2>&1 | tail -n 5 >> "$LOG"
    cat "$OUT/render-shaders.txt" >> "$LOG" 2>/dev/null
  else echo "shader texts: none came back from $SD" >> "$LOG"; fi
  rm -rf "$W/seen" "$W/effect.scs"
fi
gamefile game.log.txt | head -c 150000 > "$OUT/game.log.txt"
gamefile config.cfg | head -c 60000 > "$OUT/config.cfg.txt"
adb exec-out screencap -p > "$W/last.png" 2>/dev/null
python3 -c "
import sys
from PIL import Image
Image.open(sys.argv[1]).convert('RGB').save(sys.argv[2], 'JPEG', quality=80)" "$W/last.png" "$OUT/last-screen.jpg" 2>/dev/null || true
docker rm -f redroid > /dev/null 2>&1
if [ "${REQUIRE_MEDIA_LOG:-0}" = 1 ] && [ "$LOG_DESTINATION_OK" != 1 ]; then exit 1; fi
exit 0
