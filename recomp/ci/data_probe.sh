#!/usr/bin/env bash
# What does the official demo installer look like inside? Prints only layout facts (container
# type, entry offsets, compression methods, chunk positions, checksums), never file content.
# The result decides how the Android app can take the game data straight from the installer.
set -uo pipefail
OUT="$1"; mkdir -p "$OUT"
T="${RUNNER_TEMP:-/tmp}/installer"; rm -rf "$T"; mkdir -p "$T"
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
R="$OUT/probe.txt"; : > "$R"
say() { echo "$*" | tee -a "$R"; }

# ---- 1. the mirror the CI itself used: does it serve byte ranges? (no link is printed)
UA="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
ref="https://www.techspot.com/downloads/5653-euro-truck-simulator-2-demo.html"
say "== mirror"
curl -sL --compressed -A "$UA" --max-time 90 -H "Referer: https://www.techspot.com/" "$ref" -o "$T/page1.html"; say "page 1: curl exit $?, $(stat -c %s "$T/page1.html" 2>/dev/null || echo 0) bytes"
url=$(grep -oE "https?://[^\"'<> ]*downloadnow/5653/[^\"'<> ]*" "$T/page1.html" | head -1)
[ -n "$url" ] || url=$(grep -oE "/downloads/downloadnow/5653/[^\"'<> ]*" "$T/page1.html" | head -1 | sed 's#^#https://www.techspot.com#')
url=${url//&amp;/&}
say "link on page 1: $([ -n "$url" ] && echo "found, path shape: $(echo "$url" | sed -E 's#https?://([^/]+)(/[^?]*).*#\1\2#; s#[0-9a-f]{16,}#<token>#g')" || echo none)"
for hop in 1 2 3 4; do
  [ -n "$url" ] || break
  curl -s -A "$UA" -e "$ref" --max-time 60 -r 0-1023 -D "$T/h$hop.txt" -o "$T/b$hop.bin" -L "$url"; rc=$?
  say "hop $hop: curl exit $rc; host $(echo "$url" | sed -E 's#https?://([^/]+).*#\1#'); status lines: $(grep -i '^HTTP/' "$T/h$hop.txt" | tr -d '\r' | tr '\n' ';'); body $(stat -c %s "$T/b$hop.bin" 2>/dev/null || echo 0) bytes, starts with $(head -c 2 "$T/b$hop.bin" | xxd -p)"
  say "  headers: $(grep -iE '^(content-type|content-length|content-range|accept-ranges|location|content-disposition|server|etag|last-modified):' "$T/h$hop.txt" | tr -d '\r' | sed -E 's#(https?://[^/]+)[^ ]*#\1/...#; s#[0-9a-f]{24,}#<token>#g' | tr '\n' ';' | cut -c1-900)"
  case "$(head -c 2 "$T/b$hop.bin")" in PK|MZ) say "  this hop is the file itself"; break ;; esac
  nxt=$(grep -aoE "https?://[^\"'<> ]*downloadnowfile[^\"'<> ]*" "$T/b$hop.bin" | head -1)
  [ -n "$nxt" ] || nxt=$(grep -aoE "/downloads/downloadnowfile[^\"'<> ]*" "$T/b$hop.bin" | head -1 | sed 's#^#https://www.techspot.com#')
  if [ -z "$nxt" ]; then
    # the page may be larger than the 1024 bytes asked for: take it whole
    curl -sL --compressed -A "$UA" -e "$ref" --max-time 60 "$url" -o "$T/p$hop.html"
    say "  whole page: $(stat -c %s "$T/p$hop.html" 2>/dev/null || echo 0) bytes"
    nxt=$(grep -aoE "https?://[^\"'<> ]*downloadnowfile[^\"'<> ]*" "$T/p$hop.html" | head -1)
    [ -n "$nxt" ] || nxt=$(grep -aoE "/downloads/downloadnowfile[^\"'<> ]*" "$T/p$hop.html" | head -1 | sed 's#^#https://www.techspot.com#')
    [ -n "$nxt" ] || nxt=$(grep -aoE "https?://[^\"'<> ]+\.(exe|zip)" "$T/p$hop.html" | head -1)
  fi
  nxt=${nxt//&amp;/&}
  say "  next link: $([ -n "$nxt" ] && echo "found, shape: $(echo "$nxt" | sed -E 's#https?://([^/]+)(/[^?]*).*#\1\2#; s#[0-9a-f]{16,}#<token>#g')" || echo none)"
  url="$nxt"
done
if [ -n "${url:-}" ]; then
  curl -s -A "$UA" -e "$ref" --max-time 60 -r 3000000000-3000000063 -D "$T/hr.txt" -o "$T/br.bin" -L "$url"
  say "range 3000000000-3000000063 of the last link: status $(grep -i '^HTTP/' "$T/hr.txt" | tail -1 | tr -d '\r'), $(stat -c %s "$T/br.bin" 2>/dev/null || echo 0) bytes, $(grep -i '^content-range' "$T/hr.txt" | tr -d '\r')"
  sha256sum "$T/br.bin" 2>/dev/null | cut -c1-16 > "$T/br.sum"
fi
unset url nxt

# ---- 2. the installer kept in the Actions cache
say "== installer"
if [ -z "${ACTIONS_RUNTIME_TOKEN:-}" ] || [ -z "${ACTIONS_RESULTS_URL:-}" ]; then say "cache service not reachable from this step"; exit 0; fi
VER=$(printf '%s' 'C:\demo-setup.exe|zstd-without-long|windows-only|1.0' | sha256sum | cut -d' ' -f1)
URL=$(curl -sS --fail -X POST "${ACTIONS_RESULTS_URL}twirp/github.actions.results.api.v1.CacheService/GetCacheEntryDownloadURL" \
  -H "Authorization: Bearer ${ACTIONS_RUNTIME_TOKEN}" -H 'Content-Type: application/json' \
  -d "{\"key\":\"ets2demo-installer-v1\",\"restore_keys\":[],\"version\":\"${VER}\"}" \
  | python3 -c 'import json,sys
d = json.load(sys.stdin)
print(d.get("signed_download_url", "") if d.get("ok") else "")') || URL=""
if [ -z "$URL" ]; then say "the installer is not in the cache"; exit 0; fi
curl -sS --fail -L "$URL" | zstd -d -q | tar -x -P --transform 's|^.*demo-setup\.exe$|'"$T"'/demo-setup.exe|' -f - 2> "$T/tar.err"
unset URL
S="$T/demo-setup.exe"
[ -f "$S" ] || { say "installer not unpacked"; exit 0; }
say "size $(stat -c %s "$S"), first bytes $(head -c 8 "$S" | xxd -p), sha256 $(sha256sum "$S" | cut -d' ' -f1)"
[ -f "$T/br.sum" ] && say "bytes 3000000000-3000000063: mirror $(cat "$T/br.sum"), cached file $(dd if="$S" bs=1 skip=3000000000 count=64 status=none | sha256sum | cut -c1-16)"
say "-- 7z listing (technical)"
7z l -slt "$S" 2>&1 | grep -E '^(Type|Physical Size|Method|Path|Size|Packed Size|Offset|CRC|Characteristics|Comment|Headers Size|Embedded Stub Size|Solid|Blocks) ' | head -80 | tee -a "$R"
say "-- as a zip"
python3 - "$S" <<'PY' 2>&1 | tee -a "$R"
import struct, sys, zipfile
p = sys.argv[1]
try:
    z = zipfile.ZipFile(p)
except Exception as e:
    print("not readable as a zip:", e); sys.exit(0)
f = open(p, "rb")
for i in z.infolist():
    f.seek(i.header_offset)
    h = f.read(30)
    n, m = struct.unpack("<HH", h[26:30])
    print("entry %s: method %d, compressed %d, size %d, crc %08x, local header at %d, data at %d, flags %#x" % (i.filename, i.compress_type, i.compress_size, i.file_size, i.CRC, i.header_offset, i.header_offset + 30 + n + m, i.flag_bits))
PY
( cd "$T" && 7z x -y -bd demo-setup.exe > 7z.log 2>&1 ); say "7z extract exit $?"
rm -f "$S"
for b in "$T"/*.bin; do say "slice $(basename "$b"): $(stat -c %s "$b") bytes, first 32 bytes $(head -c 32 "$b" | xxd -p -c 64)"; done
INNER=$(ls -S "$T"/*.exe 2>/dev/null | head -1)
[ -n "$INNER" ] || { say "no inner installer"; exit 0; }
say "inner installer $(basename "$INNER"): $(stat -c %s "$INNER") bytes, sha256 $(sha256sum "$INNER" | cut -d' ' -f1)"

# ---- 3. where each file sits (innoextract 1.9 with a listing patch)
say "== layout"
sudo apt-get install -y -qq cmake libboost-iostreams-dev libboost-filesystem-dev libboost-program-options-dev libboost-system-dev libboost-date-time-dev liblzma-dev > /dev/null 2>&1; say "apt exit $?"
git clone -q --depth 1 --branch 1.9 https://github.com/dscharrer/innoextract.git "$T/ie" && python3 "$HERE/recomp/ci/data_inno_patch.py" "$T/ie" | tee -a "$R"
( cd "$T/ie" && mkdir -p build && cd build && cmake -DCMAKE_BUILD_TYPE=Release .. > cmake.log 2>&1 && make -j4 > make.log 2>&1 ); say "build exit $?"
IE="$T/ie/build/innoextract"
[ -x "$IE" ] || { tail -5 "$T/ie/build/cmake.log" "$T/ie/build/make.log" 2>/dev/null | cut -c1-200 | tee -a "$R"; exit 0; }
"$IE" -i "$INNER" 2>&1 | head -12 | cut -c1-200 | tee -a "$R"
"$IE" -l -s "$INNER" > "$T/list.txt" 2>&1; say "listing exit $?"
grep '^@@' "$T/list.txt" | cut -c1-400 | tee "$OUT/layout.txt" | head -80 | tee -a "$R"
say "layout lines: $(grep -c '^@@' "$T/list.txt")"
# the truth to compare a new extractor with: checksums of the big files as innoextract unpacks them
"$IE" -e -s -d "$T/out" -I base.scs -I def.scs -I core.scs "$INNER" > "$T/inno.log" 2>&1; say "extract exit $?"
find "$T/out" -type f | sort | while read -r f; do say "extracted ${f#"$T/out/"}: $(stat -c %s "$f") bytes, sha256 $(sha256sum "$f" | cut -d' ' -f1)"; done
