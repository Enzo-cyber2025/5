#!/usr/bin/env bash
# Recompiles the whole demo executable to C, compiles that C for this machine (ARM64 on the
# CI runner), links it with the runtime and starts it to see how far it gets. Only text
# reports leave the runner; the generated C and the binary are derived from the game and
# are never uploaded. The compiled objects are kept in the Actions cache (directory
# $RUNNER_TEMP/lift), so a change to the runtime alone only relinks.
set -uo pipefail
OUT="$RUNNER_TEMP/demo-build-report"; mkdir -p "$OUT"
EXE="$PWD/demo-exe/eurotrucks2_x64.exe"; L="$RUNNER_TEMP/lift"; RT="$PWD/recomp/runtime"; HERE="$PWD"
J="$(nproc)"; OPT="${OPT:-O0}"
echo "machine: $(uname -m), $J cores, $(cc --version | head -1)" | tee -a "$OUT/build.log"
if [ -f "$L/objects.ok" ]; then
  echo "translated C already compiled (cache): $(ls "$L"/*.o | wc -l) objects" | tee -a "$OUT/build.log"
else
  rm -rf "$L"
  {
    t0=$(date +%s)
    ${PY:-python3} recomp/lifter/lift.py "$EXE" --out "$L" --chunk 300 --quiet
    echo "lift exit: $? in $(( $(date +%s) - t0 )) s"
    echo "generated C files: $(ls "$L"/lift_*.c | wc -l)"
    echo "generated C bytes: $(cat "$L"/lift_*.c "$L"/table.c "$L"/funcs.h | wc -c)"
  } 2>&1 | tee -a "$OUT/build.log"
  cd "$L"
  t0=$(date +%s)
  ls lift_*.c | xargs -P "$J" -I{} sh -c \
    "timeout ${OPT_TIMEOUT:-1500} cc -$OPT -g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -foptimize-sibling-calls -w -I '$RT' -I . -c {} -o {}.o 2> {}.err || { echo {} >> slow.txt; timeout 2400 cc -O0 -g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -w -I '$RT' -I . -c {} -o {}.o 2> {}.err || echo {} >> fails.txt; }"
  {
    echo "compile time: $(( $(date +%s) - t0 )) s at -$OPT; files that fell back to -O0: $( [ -f slow.txt ] && wc -l < slow.txt || echo 0 )"
    echo "objects: $(ls *.o 2>/dev/null | wc -l)"
    echo "files that failed to compile: $( [ -f fails.txt ] && wc -l < fails.txt || echo 0 )"
    if [ -f fails.txt ]; then
      for f in $(head -5 fails.txt); do echo "--- $f"; grep -m 6 "error" "$f.err" | cut -c1-300; done
      grep -h "error:" *.err | sed 's/^[^:]*:[0-9]*:[0-9]*: //' | cut -c1-120 | sort | uniq -c | sort -rn | head -15
    fi
  } 2>&1 | tee -a "$OUT/build.log"
  if [ ! -f fails.txt ]; then
    grep -o '^{"[^}]*' table.c | grep -v '^{0x' > imports.lst || true     # {"dll","name",address,symbol
    rm -f lift_*.c *.err slow.txt table.c.o meta.json report.json                   # keep objects, table.c and funcs.h only
    touch objects.ok
    [ -n "${GITHUB_OUTPUT:-}" ] && echo "objects_new=true" >> "$GITHUB_OUTPUT"
  fi
  cd "$HERE"
fi
[ -f "$L/objects.ok" ] || exit 0
# the game's own libraries (sound engine), recompiled the same way
DLLDIR="$(dirname "$EXE")"; LIFTER="$HERE/recomp/lifter"; CCMD="cc"; LCF="-g0 -fno-strict-aliasing -fwrapv -ffp-contract=off -w"; LOGF="$OUT/build.log"; LIBS_NEW=0
. "$HERE/recomp/ci/demo_libs.sh"
libs_compile
[ "$LIBS_NEW" = 1 ] && [ -n "${GITHUB_OUTPUT:-}" ] && echo "objects_new=true" >> "$GITHUB_OUTPUT"
[ "${ONLY_COMPILE:-0}" = 1 ] && exit 0                                   # the workflow stores the objects in the cache before the game starts
W="$RUNNER_TEMP/demo-run"; rm -rf "$W"; mkdir -p "$W"; cd "$W"

t0=$(date +%s)
BLOB="$EXE"                                                              # KEEP_CODE=1: embed the executable as it is; else without its instruction bytes
if [ "${KEEP_CODE:-0}" != 1 ] && [ -f "$L/code_ranges.txt" ]; then
  python3 "$HERE/recomp/lifter/pe_tool.py" strip "$EXE" "$L/code_ranges.txt" "$W/exe.nocode" 2>&1 | sed 's/^/eurotrucks2.exe: /' | tee -a "$OUT/build.log" && BLOB="$W/exe.nocode"
fi
LIBOBJS="$(libs_link_objects "$W" "-w")"
echo "recompiled libraries linked in: $(echo "$LIBOBJS" | grep -c 'table_')" | tee -a "$OUT/build.log"
cc -O1 -w -I "$RT" -I "$L" -DPE_PATH="\"$BLOB\"" -o demo.bin $LIBOBJS "$L"/*.o "$L"/table.c "$RT"/rt.c "$RT"/rt_diag.c "$RT"/win32.c "$RT"/win32_ext*.c "$RT"/gl_host.c "$RT"/gl_thunks.c "$RT"/vk_bridge.c \
  "$RT"/win32_recomp.c "$RT"/main_cli.c "$RT"/blob.S -lpthread -lm -ldl > link.err 2>&1
{
  echo "link exit: $? in $(( $(date +%s) - t0 )) s"
  head -c 3000 link.err
  [ -f demo.bin ] && echo "recompiled binary: $(stat -c %s demo.bin) bytes, $(readelf -h demo.bin | grep Machine | sed 's/ *Machine: *//')"
} 2>&1 | tee -a "$OUT/build.log"
[ -f demo.bin ] || exit 0

# Which of the Windows functions the game imports does the runtime provide?
nm demo.bin | awk '$2 ~ /^[TtW]$/ && $3 ~ /^imp_/ {print $3}' | sort -u > have.lst
sed 's/^{"\([^"]*\)","\([^"]*\)",[^,]*,\(.*\)$/\3 \1 \2/' "$L/imports.lst" | sort -u > want.lst
awk 'NR==FNR {h[$1]=1; next} {print (h[$1] ? "yes" : "NO ") " " $2 "!" $3}' have.lst want.lst > "$OUT/imports.txt"
{
  echo "Windows functions imported by the game: $(wc -l < want.lst); provided by the runtime: $(grep -c '^yes' "$OUT/imports.txt"); missing: $(grep -c '^NO' "$OUT/imports.txt")"
} | tee -a "$OUT/build.log"
# The same for each recompiled library: the Windows functions it imports, and whether the runtime has them.
for m in fmod fmodstudio; do
  [ -f "$L/mods/$m/imports.txt" ] || continue
  python3 - "$L/mods/$m/imports.txt" have.lst > "$OUT/imports-$m.txt" <<'PYEOF'
import sys
have = set(open(sys.argv[2]).read().split())
for line in open(sys.argv[1]):
    dll, name = line.strip().split("!", 1)
    d = dll.upper()
    d = d[:-4] if d.endswith(".DLL") else d
    sym = "imp_%s_%s" % ("".join(c if c.isalnum() else "_" for c in d), "".join(c if c.isalnum() else "_" for c in name))
    mine = d.lower() in ("fmod", "fmodstudio")
    print("%s %s!%s" % ("lib" if mine else "yes" if sym in have else "NO ", dll, name))
PYEOF
  echo "library $m.dll imports $(wc -l < "$OUT/imports-$m.txt") functions: $(grep -c '^lib' "$OUT/imports-$m.txt") from a recompiled library, $(grep -c '^yes' "$OUT/imports-$m.txt") provided by the runtime, $(grep -c '^NO' "$OUT/imports-$m.txt") missing" | tee -a "$OUT/build.log"
done

# A Windows-like directory tree for the game: drive C: lives in $ROOT/c.
ROOT="$RUNNER_TEMP/root"; rm -rf "$ROOT"; mkdir -p "$ROOT/c/game/bin/win_x64" "$ROOT/c/Users/player/Documents"
cp "$EXE" "$ROOT/c/game/bin/win_x64/eurotrucks2.exe"
if [ -d "$HERE/demo-data" ]; then                                        # game archives, when the cache has them
  cp -al "$HERE"/demo-data/* "$ROOT/c/game/" 2>/dev/null || cp -a "$HERE"/demo-data/* "$ROOT/c/game/"
fi
echo "game directory: $(find "$ROOT/c/game" -type f | wc -l) files, $(du -sm "$ROOT/c/game" | cut -f1) MiB" | tee -a "$OUT/build.log"

# Graphics settings for a machine without a graphics processor (software OpenGL): the game reads this
# settings file at start. Without it the game picks its usual defaults (shadows, reflections, ambient occlusion...).
if [ "${LOW_GFX:-1}" != 0 ]; then
  CFGDIR="$ROOT/c/Users/player/Documents/Euro Truck Simulator 2"; mkdir -p "$CFGDIR"
  {
    echo '# prism3d variable config data'; echo
    for kv in 'r_setup_done 1' 'r_device gl' 'r_fullscreen 1' 'r_mode_width 1280' 'r_mode_height 720' 'r_vsync 0' \
              "r_scale_x ${GFX_SCALE:-0.5}" "r_scale_y ${GFX_SCALE:-0.5}" 'r_mirror_scale_x 0.25' 'r_mirror_scale_y 0.25' \
              'r_ssao 0' 'r_dof 0' 'r_smaa 0' 'r_sunshafts 0' 'r_cloud_shadows 0' 'r_light_flares 0' 'r_color_correction 0' 'r_normal_maps 0' \
              'r_fake_shadows 0' 'r_sun_shadow_quality 0' 'r_sun_shadow_texture_size 512' 'r_mirror_group 0' 'r_mirror_view_distance 20' 'r_deferred_mirrors 0' \
              'r_anisotropy_factor 0' 'r_texture_detail 3' 'g_reflection 0' 'g_reflection_scale 0' 'g_rain_reflection 0' 'g_grass_density 0' 'g_veg_detail 0' \
              'g_traffic 0.0' 'g_pedestrian 0' 'g_lod_factor_traffic 0.5' 'g_lod_factor_parked 0.5' 'g_lod_factor_pedestrian 0.5' 'g_light_distance_factor 0' 'g_light_span_factor 0' \
              'g_vehicle_flare_lights 0' 'g_truck_light_specular 0' 'g_bloom 0.0' 'g_hq_3d_scale 0.0' 'g_trailer_cables_mode 0' 'g_fps 1' 'g_online_loading_screens 0' 'g_news 0'; do
      printf 'uset %s "%s"\n' "${kv%% *}" "${kv#* }"
    done
  } | sed 's/$/\r/' > "$CFGDIR/config.cfg"
  echo "graphics settings file written: $(wc -l < "$CFGDIR/config.cfg") lines, 3D scale ${GFX_SCALE:-0.5}" | tee -a "$OUT/build.log"
fi

# The game draws with OpenGL 3.3. On this machine the OpenGL library is Mesa; GL_DRIVER picks what is underneath it.
if [ "${GL_DRIVER:-llvmpipe}" = zink ]; then
  export MESA_LOADER_DRIVER_OVERRIDE=zink LIBGL_ALWAYS_SOFTWARE=1      # OpenGL on Vulkan; the software switch lets it accept lavapipe
  { echo "OpenGL driver: zink (OpenGL on Vulkan)"; vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|deviceType|apiVersion|driverName|driverInfo' | sed 's/^ */  Vulkan /'; } | tee -a "$OUT/build.log"
elif [ "${GL_DRIVER:-llvmpipe}" = osmesa ]; then
  # the same route as the Android package: Mesa 23.0 built as libOSMesa with only the zink driver (OpenGL on Vulkan)
  export RECOMP_OSMESA="${MESA_OSMESA_LIB:?}" LIBGL_ALWAYS_SOFTWARE=1
  cc -O1 -w -shared -fPIC -o "$W/libvkpass.so" "$RT/vk_pass.c" -ldl && export RECOMP_VKPASS="$W/libvkpass.so" RECOMP_VK_LOG="${RECOMP_VK_LOG:-6}"
  [ -n "${MESA_GL_OVERRIDE:-}" ] && export MESA_GL_VERSION_OVERRIDE="$MESA_GL_OVERRIDE" MESA_GLSL_VERSION_OVERRIDE="${MESA_GL_OVERRIDE/./}0"
  [ -n "${MESA_EXT_OVERRIDE:-}" ] && { export MESA_EXTENSION_OVERRIDE="$MESA_EXT_OVERRIDE"; echo "OpenGL extensions switched: $MESA_EXT_OVERRIDE" | tee -a "$OUT/build.log"; }
  { echo "OpenGL driver: OSMesa + zink from $RECOMP_OSMESA (version override: ${MESA_GL_OVERRIDE:-none})"; vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|driverInfo' | sed 's/^ */  Vulkan /'; } | tee -a "$OUT/build.log"
else
  echo "OpenGL driver: llvmpipe (software OpenGL)" | tee -a "$OUT/build.log"
fi

FRAMES="$W/frames"; mkdir -p "$FRAMES"
ARGS="${GAME_ARGS:--rdevice gl -nointro -unlimitedlog}"
echo "game arguments: $ARGS" | tee -a "$OUT/build.log"
INPUT="${GAME_INPUT:-wait 75;click 787 533}"                             # unattended: "Run in Demo mode" on the activation screen
export RECOMP_ROOT="$ROOT" RECOMP_ARGS="$ARGS" RECOMP_TOLERANT=1 RECOMP_LOG=2 RECOMP_TAIL_ON_MESSAGE=1 RECOMP_TRACE_IMPORTS=${TRACE:-300}
if [ "${LIVE_MINUTES:-0}" -gt 0 ]; then
  # Live session: the game runs in the background and takes input commands published on the branch.
  echo "live session: $LIVE_MINUTES minutes" | tee -a "$OUT/build.log"
  : > "$W/input.txt"
  RECOMP_INPUT_FILE="$W/input.txt" RECOMP_FRAME_LATEST="$W/latest.ppm" RECOMP_FRAME_PERIOD=1 ./demo.bin > run.out 2> run.err &
  GAME=$!
  ( cd "$HERE" && bash recomp/ci/demo_live.sh "$GAME" "$W" "$ROOT" "$LIVE_MINUTES" ) 2>&1 | tail -40 | tee -a "$OUT/build.log"
  if kill -0 "$GAME" 2>/dev/null; then kill -9 "$GAME"; wait "$GAME" 2>/dev/null; rc=137; else wait "$GAME"; rc=$?; fi
  [ -f "$W/latest.ppm" ] && cp "$W/latest.ppm" "$FRAMES/frame_99999.ppm"
elif [ "${STRESS_RUNS:-0}" -gt 0 ]; then
  # Repeat runs: the same unattended opening (new profile, new game, first view of the map) again and again, each time
  # from an empty profile folder, to catch a stop that only happens now and then. The first run that stops ends the loop.
  INPUT="$(grep -v '^#' "$HERE/recomp/ci/demo_stress_input.txt" | tr '\n' ';')"
  n="$(sed -n 's/^stress_runs=//p' "$HERE/recomp/ci/demo_live.conf" | tail -n 1)"; STRESS_RUNS="${n:-$STRESS_RUNS}"
  echo "repeat runs: $STRESS_RUNS, ${RUN_SECONDS:-345} s each, large heap blocks unmapped when freed: ${STRESS_MMAP:-0}" | tee -a "$OUT/build.log"
  nm -n --defined-only demo.bin | grep -E ' [TtWw] ' > syms.txt
  DOCS="$ROOT/c/Users/player/Documents/Euro Truck Simulator 2"
  [ -f "$DOCS/config.cfg" ] && cp "$DOCS/config.cfg" "$W/config.first"
  : > "$OUT/stress.txt"
  for i in $(seq 1 "$STRESS_RUNS"); do
    rm -rf "$DOCS"; mkdir -p "$DOCS"; [ -f "$W/config.first" ] && cp "$W/config.first" "$DOCS/config.cfg"
    rm -f "$FRAMES"/*
    if [ "${STRESS_MMAP:-0}" = 1 ]; then export GLIBC_TUNABLES=glibc.malloc.mmap_threshold=65536; fi
    RECOMP_INPUT="$INPUT" RECOMP_FRAME_DIR="$FRAMES" timeout -s KILL ${RUN_SECONDS:-345} ./demo.bin > run.out 2> run.err
    rc=$?
    unset GLIBC_TUNABLES
    GLOG="$(find "$ROOT/c" -iname 'game.log.txt' | head -1)"
    stopped=no; grep -qE '^\[recomp\] (crash|fatal)' run.err && stopped=yes
    echo "run $i: exit $rc, stopped by itself: $stopped, map sectors loaded: $(grep -c 'Sector force finished' "${GLOG:-/dev/null}"), frames: $(grep -E '^\[gl\] frames presented' run.err | tail -1 | sed 's/^.*presented: //; s/ (.*//'), last line of the game log: $(tail -n 1 "${GLOG:-/dev/null}" | tr -d '\r' | cut -c1-90)" | tee -a "$OUT/stress.txt"
    if [ "$stopped" = yes ] || { [ "$rc" != 137 ] && [ "$rc" != 0 ]; }; then
      {
        echo "=== run $i stopped (exit $rc)"
        sed -n '/^\[recomp\] \(crash\|fatal\)/,$p' run.err | grep -vE '^\[api\]|^\[tail\]' | head -n 120 | cut -c1-400 | python3 "$HERE/recomp/ci/demo_symbolize.py" syms.txt
        echo "--- crash site in the original program"
        ${PY:-python3} "$HERE/recomp/ci/demo_crashsite.py" "$EXE" run.err 140 2>&1 | head -420 | cut -c1-200
        echo "--- last Windows calls before it (newest last)"; grep -E '^\[tail\]' run.err | tail -n 80 | cut -c1-300
        echo "--- runtime log right before it"; grep -vE '^\[api\]|^\[tail\]|^\[audio\]|^\[gl\] frame' run.err | sed '/^\[recomp\] \(crash\|fatal\)/,$d' | tail -n 15 | cut -c1-240
        echo "--- the game's log, last lines"; tail -n 14 "${GLOG:-/dev/null}" | tr -d '\r' | cut -c1-200
      } > "$OUT/stop-run$i.txt" 2>&1
    fi
  done
else
  echo "scripted input: $INPUT" | tee -a "$OUT/build.log"
  RECOMP_INPUT="$INPUT" RECOMP_FRAME_DIR="$FRAMES" timeout -s KILL ${RUN_SECONDS:-210} ./demo.bin > run.out 2> run.err
  rc=$?
fi
{
  echo "run exit: $rc$( [ $rc = 137 ] && echo ' (still running when the time limit was reached)')"
  echo "Windows API calls traced: $(grep -c '^\[api\]' run.err); distinct missing functions called: $(grep -c '^\[missing\]' run.err)"
  echo "--- missing Windows functions the game called (it got 0 back)"
  grep '^\[missing\]' run.err | head -80
  echo "--- crash / fatal"
  grep -E '^\[recomp\]|^\[stack\]|^\[message-box\]' run.err | head -120
  grep -E '^\[reg\]' run.err | head -8
  if grep -qE '^\[recomp\] (crash|fatal)' run.err; then
    echo "--- crash site in the original program"
    ${PY:-python3} "$HERE/recomp/ci/demo_crashsite.py" "$EXE" run.err 60 2>&1 | head -260
  fi
  echo "--- Windows API calls right before the last message or stop"
  awk '/^\[recomp\] Windows API calls so far/ {buf = ""} {buf = buf $0 "\n"} END {printf "%s", buf}' run.err | grep -E '^\[tail\]|^\[recomp\]' | uniq -c | tail -150
  echo "--- program output (stdout), last part"
  tail -c 1500 run.out; echo
  echo "--- OpenGL"
  grep -E '^\[gl\]' run.err | grep -v '^\[gl\] frames presented' | head -70 | cut -c1-1000
  grep -E '^\[gl\] frames presented' run.err | tail -3
  grep -E '^(WARNING|MESA|Mesa|ZINK|zink)' run.err | sort | uniq -c | sort -rn | head -12
  echo "--- runtime log, first part"
  grep -E '^\[w32\]' run.err | grep -vE 'GetProcAddress: .* is not provided|GetQueuedCompletionStatus|ReadFile |module not provided: api-ms' | head -150
  echo "--- DirectInput"
  grep -E '^\[w32\] DirectInput' run.err | head -150
  echo "--- file reads (count per file)"
  grep -E '^\[w32\] ReadFile ' run.err | sed 's/^\[w32\] ReadFile //; s/:.*//' | sort | uniq -c | head -30
  echo "--- functions asked for by name that the runtime does not provide"
  grep -E 'GetProcAddress: .* is not provided' run.err | sed 's/.*GetProcAddress: //; s/ is not provided//' | sort -u | tr '\n' ' ' | fold -w 300; echo
  echo "--- runtime log, last part"
  grep -vE '^\[api\]|^\[tail\]|^\[stack\]|^\[reg\]|^\[gstack\]|GetProcAddress: .* is not provided|GetQueuedCompletionStatus|ReadFile |module not provided: api-ms' run.err | tail -120
  echo "--- first API calls"
  grep '^\[api\]' run.err | head -${TRACE:-300} | uniq -c | head -120
} 2>&1 | cut -c1-1000 > "$OUT/run.log"
head -c 400000 "$OUT/run.log" > "$OUT/run.log.t" && mv "$OUT/run.log.t" "$OUT/run.log"

# Files the game wrote (its own log first of all).
{
  echo "files written by the game:"
  find "$ROOT/c" -type f -newer have.lst ! -name eurotrucks2.exe -printf '%s bytes  %P\n' | head -60
} > "$OUT/files.txt" 2>&1
GL="$(find "$ROOT/c" -iname 'game.log.txt' | head -1)"
if [ -n "$GL" ]; then head -c 200000 "$GL" > "$OUT/game.log.txt"; fi
CF="$(find "$ROOT/c/Users" -iname 'config.cfg' 2>/dev/null | head -1)"      # the settings file the game wrote for this machine
if [ -n "$CF" ]; then head -c 60000 "$CF" > "$OUT/config.cfg.txt"; fi
CR="$(find "$ROOT/c" -iname 'game.crash.txt' | head -1)"
if [ -n "$CR" ]; then head -c 100000 "$CR" > "$OUT/game.crash.txt"; fi
# Frames the game presented, as PNG (screenshots are the only game output that is published).
python3 - "$FRAMES" "$OUT" <<'PY'
import os, struct, sys, zlib
src, out = sys.argv[1], sys.argv[2]
names = sorted(n for n in os.listdir(src) if n.endswith(".ppm"))
print("frames saved by the run:", len(names))
pick = [names[round(i * (len(names) - 1) / 13)] for i in range(14)] if len(names) > 14 else names
for n in dict.fromkeys(pick):
    with open(os.path.join(src, n), "rb") as f:
        assert f.readline().strip() == b"P6"
        w, h = map(int, f.readline().split()); f.readline()
        px = f.read()
    colours = len(set(px[i:i + 3] for i in range(0, len(px), 3 * 97)))
    raw = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    if len(png) < 2000000:
        open(os.path.join(out, n[:-4] + ".png"), "wb").write(png)
    print(f"  {n}: {w}x{h}, about {colours} distinct colours sampled, png {len(png)} bytes")
PY
tail -30 "$OUT/run.log"
exit 0
