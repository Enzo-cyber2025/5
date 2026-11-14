#!/usr/bin/env bash
# Fetch the OFFICIAL free Euro Truck Simulator 2 demo (SCS Software, Steam AppID 231120)
# and keep only the game executables for the recompiler. Nothing from the game is
# committed: binaries stay on the runner (and in the private Actions cache).
set -uo pipefail
WORK=${WORK:-/mnt/ets2demo}
KEEP=${KEEP:-$WORK/keep}
OUT=${OUT:-$WORK/out}
mkdir -p "$WORK/dl" "$KEEP" "$OUT"
LOG="$OUT/fetch.log"
UA="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
log(){ echo "[$(date -u +%H:%M:%S)] $*" | tee -a "$LOG"; }
find_exe(){ find "$1" -type f -ipath '*win_x64/eurotrucks2.exe' 2>/dev/null | head -1; }
keep_from(){
  local root="$1" route="$2" exe
  exe=$(find_exe "$root")
  [ -n "$exe" ] || return 1
  cp -f "$exe" "$KEEP/eurotrucks2_x64.exe"
  local x86; x86=$(find "$root" -type f -ipath '*win_x86/eurotrucks2.exe' 2>/dev/null | head -1)
  [ -n "$x86" ] && cp -f "$x86" "$KEEP/eurotrucks2_x86.exe"
  echo "$route" > "$KEEP/route.txt"
  log "ROUTE OK: $route -> $(stat -c%s "$KEEP/eurotrucks2_x64.exe") bytes"
  return 0
}

route_steamcmd(){
  log "route 1: steamcmd anonymous, platform windows"
  mkdir -p "$WORK/steamcmd" && cd "$WORK/steamcmd" || return 1
  curl -sSL --max-time 120 https://steamcdn-a.akamaihd.net/client/installer/steamcmd_linux.tar.gz | tar xz || return 1
  timeout 300 ./steamcmd.sh +@sSteamCmdForcePlatformType windows +login anonymous +app_license_request 231120 +quit > "$OUT/steamcmd1.log" 2>&1
  timeout 1500 ./steamcmd.sh +@sSteamCmdForcePlatformType windows +force_install_dir "$WORK/steam" +login anonymous +app_update 231120 validate +quit > "$OUT/steamcmd2.log" 2>&1
  tail -5 "$OUT/steamcmd2.log" | sed 's/^/  steamcmd: /' | tee -a "$LOG"
  keep_from "$WORK/steam" steamcmd
}

route_depotdownloader(){
  log "route 2: DepotDownloader anonymous, only the executables"
  mkdir -p "$WORK/dd" && cd "$WORK/dd" || return 1
  local url
  url=$(curl -sSL --max-time 60 https://api.github.com/repos/SteamRE/DepotDownloader/releases/latest \
        | python3 -c 'import json,sys; r=json.load(sys.stdin); print(next(a["browser_download_url"] for a in r["assets"] if "linux-x64" in a["name"]))' 2>/dev/null)
  [ -n "$url" ] || { log "  no linux-x64 asset"; return 1; }
  curl -sSL --max-time 300 -o dd.zip "$url" && unzip -oq dd.zip && chmod +x DepotDownloader || return 1
  printf 'regex:(^|/)bin/win_x(64|86)/eurotrucks2\\.exe$\n' > files.txt
  timeout 900 ./DepotDownloader -app 231120 -os windows -osarch 64 -filelist files.txt -dir "$WORK/depot" > "$OUT/depotdownloader.log" 2>&1
  tail -6 "$OUT/depotdownloader.log" | sed 's/^/  depotdl: /' | tee -a "$LOG"
  keep_from "$WORK/depot" depotdownloader
}

magic(){ head -c 2 "$1" 2>/dev/null; }

route_offline(){
  log "route 3: offline demo installer (freeware mirror)"
  cd "$WORK/dl" || return 1
  local ref="https://www.techspot.com/downloads/5653-euro-truck-simulator-2-demo.html"
  curl -sL --compressed -A "$UA" --max-time 90 -H "Referer: https://www.techspot.com/" "$ref" -o page1.html
  log "  page1: $(stat -c%s page1.html 2>/dev/null || echo 0) bytes"
  local url
  url=$(grep -oE "https?://[^\"'<> ]*downloadnow/5653/[^\"'<> ]*" page1.html | head -1)
  [ -n "$url" ] || url=$(grep -oE "/downloads/downloadnow/5653/[^\"'<> ]*" page1.html | head -1 | sed 's#^#https://www.techspot.com#')
  url=${url//&amp;/&}
  [ -n "$url" ] || { log "  no downloadnow link"; return 1; }
  log "  stage 2 url found"
  local hop
  for hop in 1 2 3; do
    rm -f stage.bin stage.bin.aria2
    aria2c -q -x 12 -s 12 -k 16M --max-tries=4 --retry-wait=5 --timeout=60 --file-allocation=none \
           -U "$UA" --referer="$ref" -o stage.bin "$url" > "$OUT/aria2-$hop.log" 2>&1
    local rc=$? sz; sz=$(stat -c%s stage.bin 2>/dev/null || echo 0)
    log "  hop $hop: aria2 rc=$rc size=$sz magic=$(magic stage.bin | xxd -p)"
    case "$(magic stage.bin)" in
      PK|MZ) break ;;
    esac
    # HTML with the next link
    local nxt
    nxt=$(grep -oE "https?://[^\"'<> ]*downloadnowfile[^\"'<> ]*" stage.bin | head -1)
    [ -n "$nxt" ] || nxt=$(grep -oE "/downloads/downloadnowfile[^\"'<> ]*" stage.bin | head -1 | sed 's#^#https://www.techspot.com#')
    [ -n "$nxt" ] || nxt=$(grep -oE "https?://[^\"'<> ]+\.(exe|zip)" stage.bin | head -1)
    nxt=${nxt//&amp;/&}
    [ -n "$nxt" ] || { log "  no further link in HTML"; return 1; }
    url="$nxt"
  done
  local setup=""
  case "$(magic stage.bin)" in
    PK)
      log "  zip listing:"; 7z l stage.bin | tail -25 | sed 's/^/    /' | tee -a "$LOG"
      mkdir -p "$WORK/unz" && 7z x -y -o"$WORK/unz" stage.bin > "$OUT/unzip.log" 2>&1
      rm -f stage.bin
      keep_from "$WORK/unz" offline-zip && return 0
      setup=$(find "$WORK/unz" -type f -iname '*.exe' -printf '%s %p\n' | sort -n | tail -1 | cut -d' ' -f2-)
      ;;
    MZ) setup="$WORK/dl/stage.bin" ;;
    *) return 1 ;;
  esac
  [ -n "$setup" ] || { log "  no installer"; return 1; }
  log "  installer: $(basename "$setup") $(stat -c%s "$setup") bytes"
  ls -la "$(dirname "$setup")" | sed 's/^/    /' | tee -a "$LOG"
  mkdir -p "$WORK/inno" && cd "$WORK/inno" || return 1
  log "  innoextract (executables only)"
  innoextract -s -I eurotrucks2.exe -d "$WORK/inno" "$setup" > "$OUT/innoextract.log" 2>&1
  log "  innoextract rc=$? : $(tail -2 "$OUT/innoextract.log" | tr '\n' ' ')"
  keep_from "$WORK/inno" offline-innoextract && return 0
  log "  7z on the installer"
  7z x -y -o"$WORK/sevenz" "$setup" > "$OUT/7z-installer.log" 2>&1
  keep_from "$WORK/sevenz" offline-7z && return 0
  log "  silent install under Wine"
  export WINEPREFIX="$WORK/wineprefix" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
  mkdir -p "$WORK/wininst"
  ( cd "$(dirname "$setup")" && timeout 2400 xvfb-run -a wine "$(basename "$setup")" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- "/DIR=$(winepath -w "$WORK/wininst" 2>/dev/null)" ) > "$OUT/wine-install.log" 2>&1
  log "  wine installer rc=$?"
  keep_from "$WORK/wininst" offline-wine && return 0
  keep_from "$WINEPREFIX/drive_c" offline-wine && return 0
  return 1
}

if [ -s "$KEEP/eurotrucks2_x64.exe" ]; then
  log "executable restored from the Actions cache (route: $(cat "$KEEP/route.txt" 2>/dev/null))"
else
  route_steamcmd || route_depotdownloader || route_offline || log "ALL ROUTES FAILED"
fi

python3 - "$KEEP" "$OUT" <<'PY'
import hashlib, json, os, struct, sys
keep, out = sys.argv[1], sys.argv[2]
res = {"found": False, "files": {}}
def version(data):
    # VS_VERSION_INFO strings are UTF-16LE; pull the common ones without a PE parser
    info = {}
    for key in ("ProductVersion", "FileDescription", "CompanyName", "ProductName"):
        k = key.encode("utf-16le")
        i = data.find(k)
        if i < 0: continue
        j = i + len(k)
        while data[j:j+2] == b"\0\0": j += 2
        e = data.find(b"\0\0\0", j)
        info[key] = data[j:e+1].decode("utf-16le", "replace")[:80]
    return info
for name in ("eurotrucks2_x64.exe", "eurotrucks2_x86.exe"):
    p = os.path.join(keep, name)
    if not os.path.isfile(p): continue
    data = open(p, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    res["files"][name] = {
        "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
        "machine": hex(struct.unpack_from("<H", data, pe + 4)[0]),
        "link_time": struct.unpack_from("<I", data, pe + 8)[0],
        "version_info": version(data),
    }
res["found"] = "eurotrucks2_x64.exe" in res["files"]
rt = os.path.join(keep, "route.txt")
res["route"] = open(rt).read().strip() if os.path.isfile(rt) else None
json.dump(res, open(os.path.join(out, "demo.json"), "w"), indent=1)
print(json.dumps(res, indent=1))
PY
[ -s "$KEEP/eurotrucks2_x64.exe" ]
