#!/usr/bin/env bash
# Live session with the running game on the CI runner. The game keeps running; this loop
#   - reads new input commands from ci-results/recomp/demo-live/input.txt on the branch
#     (lines after the last "# session" line) and hands them to the game,
#   - publishes the current screen (one JPEG, replaced each time) and a short status text.
# Only a screenshot and text leave the runner.
# usage: demo_live.sh <game pid> <work dir> <guest root> <minutes>
set -uo pipefail
GAME="$1"; W="$2"; ROOT="$3"; MINUTES="$4"
HERE="$PWD"; R="ci-results/recomp/demo-live"; BRANCH="${BRANCH:?}"
mkdir -p "$R"
git config user.name 'recomp CI'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
python3 -c 'import PIL' 2>/dev/null || pip install --quiet --break-system-packages pillow 2>/dev/null || pip install --quiet pillow 2>/dev/null || true
pending=0; pending_since=0; done_seen=0
start=$(date +%s); consumed=-1; last_pub=0; due=$((start + 20)); due2=0; shots=0; last_sum=""
alive() { kill -0 "$GAME" 2>/dev/null; }

publish() {
  local now; now=$(date +%s)
  python3 - "$W/latest.ppm" "$R/frame.jpg" <<'PY' 2>/dev/null || true
import sys, os
src, dst = sys.argv[1], sys.argv[2]
if os.path.exists(src):
    from PIL import Image
    Image.open(src).convert("RGB").save(dst, "JPEG", quality=70)
PY
  {
    echo "session second: $((now - start)) of $((MINUTES * 60)); game running: $(alive && echo yes || echo no); screenshots published: $shots"
    echo "screen file age: $( [ -f "$W/latest.ppm" ] && echo "$((now - $(stat -c %Y "$W/latest.ppm"))) s" || echo 'no frame yet' )"
    echo "commands taken so far: $([ "$consumed" -lt 0 ] && echo 0 || echo "$consumed")"
    echo "--- last input commands, as the runtime took them"
    grep -E '^\[w32\] (input|SetCursorPos)' "$W/run.err" | tail -n 14 | cut -c1-330
    echo "--- processor use per thread (percent of one core since the thread started)"
    ps -L -o pcpu=,comm= -p "$GAME" 2>/dev/null | sort -rn | head -6
    echo "--- OpenGL"
    grep -E '^\[gl\] (OpenGL on the host|EGL|context|wgl.*failed)' "$W/run.err" | sort -u | head -4 | cut -c1-200
    grep -E '^\[gl\] frames' "$W/run.err" | tail -2
    echo "--- the game's log, last lines"
    GL="$(find "$ROOT/c" -iname 'game.log.txt' | head -1)"
    [ -n "$GL" ] && tail -n 14 "$GL" | tr -d '\r' | cut -c1-220
    echo "--- runtime, last lines"
    grep -vE '^\[api\]|^\[tail\]|^\[w32\] (input|SetCursorPos)|GetProcAddress: .* is not provided|GetQueuedCompletionStatus|ReadFile |module not provided: api-ms' "$W/run.err" | tail -n 10 | cut -c1-220
    echo "--- DirectInput"
    grep '^\[w32\] DirectInput' "$W/run.err" | tail -n 30 | cut -c1-160
    echo "--- missing Windows functions called so far"
    grep '^\[missing\]' "$W/run.err" | tail -n 12 | cut -c1-160
  } > "$R/status.txt" 2>&1
  CF="$(find "$ROOT/c/Users" -iname 'config.cfg' 2>/dev/null | head -1)"
  [ -n "$CF" ] && [ ! -f "$R/config.cfg.txt" ] && head -c 60000 "$CF" > "$R/config.cfg.txt"
  git add -f "$R/frame.jpg" "$R/status.txt" "$R/config.cfg.txt" 2>/dev/null
  if ! git diff --cached --quiet; then
    git commit -q -m "ci(recomp): live session screen at second $((now - start)) [skip ci]"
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
  if [ $((now - start)) -ge $((MINUTES * 60)) ]; then echo "live session: time is up"; break; fi
  if ! alive; then echo "live session: the game stopped"; break; fi
  # new commands from the branch
  if git fetch -q origin "$BRANCH" 2>/dev/null; then
    git show "FETCH_HEAD:$R/input.txt" > "$W/remote-input.txt" 2>/dev/null || : > "$W/remote-input.txt"
    mark=$(grep -n '^# session' "$W/remote-input.txt" | tail -1 | cut -d: -f1); mark=${mark:-0}
    total=$(wc -l < "$W/remote-input.txt")
    [ "$consumed" -lt 0 ] && consumed=0
    avail=$((total - mark))
    if [ "$avail" -gt "$consumed" ]; then
      tail -n +"$((mark + consumed + 1))" "$W/remote-input.txt" > "$W/new-input.txt"
      if grep -qx 'quit' "$W/new-input.txt"; then echo "live session: quit requested"; break; fi
      grep -vx 'shot' "$W/new-input.txt" >> "$W/input.txt"
      consumed=$avail
      pending=1; pending_since=$now; due=0; due2=0
    fi
  fi
  now=$(date +%s)
  if [ "$pending" = 1 ]; then                 # publish once the game has taken everything, plus a few frames
    done_now=$(grep -c '^\[w32\] input: all ' "$W/run.err")
    if [ "$done_now" -gt "$done_seen" ] || [ $((now - pending_since)) -ge 240 ]; then
      done_seen=$done_now; pending=0; due=$((now + 4)); due2=$((now + 24))
    fi
  fi
  if [ "$due" -gt 0 ] && [ "$now" -ge "$due" ]; then due=0; publish
  elif [ "$due2" -gt 0 ] && [ "$now" -ge "$due2" ]; then due2=0; publish
  elif [ $((now - last_pub)) -ge 120 ]; then
    sum=$(md5sum "$W/latest.ppm" 2>/dev/null | cut -c1-32)
    if [ "$sum" != "$last_sum" ]; then last_sum=$sum; publish; else last_pub=$now; fi
  fi
  sleep 3
done
publish
exit 0
