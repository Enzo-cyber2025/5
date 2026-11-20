#!/usr/bin/env bash
# Puts the big game archive (base.scs, 6.1 GB) of the official ETS2 demo on this runner.
# It is too large to keep a second copy in the repository's Actions cache next to the
# installer, so it is taken from the cached installer on every run. That cache entry was
# saved by a Windows runner; the cache action on Linux cannot name it, so the cache service
# is asked directly for the entry with the same key and version. Nothing here is uploaded
# and the download link is never printed.
set -uo pipefail
DEST="$1"; mkdir -p "$DEST"
T="$RUNNER_TEMP/installer"; rm -rf "$T"; mkdir -p "$T"
log() { echo "[data $(date +%H:%M:%S)] $*"; }
if [ -z "${ACTIONS_RUNTIME_TOKEN:-}" ] || [ -z "${ACTIONS_RESULTS_URL:-}" ]; then log "cache service not reachable from this step"; exit 0; fi
VER=$(printf '%s' 'C:\demo-setup.exe|zstd-without-long|windows-only|1.0' | sha256sum | cut -d' ' -f1)
URL=$(curl -sS --fail -X POST "${ACTIONS_RESULTS_URL}twirp/github.actions.results.api.v1.CacheService/GetCacheEntryDownloadURL" \
  -H "Authorization: Bearer ${ACTIONS_RUNTIME_TOKEN}" -H 'Content-Type: application/json' \
  -d "{\"key\":\"ets2demo-installer-v1\",\"restore_keys\":[],\"version\":\"${VER}\"}" \
  | python3 -c 'import json,sys
d = json.load(sys.stdin)
print(d.get("signed_download_url", "") if d.get("ok") else "")') || URL=""
if [ -z "$URL" ]; then log "the installer is not in the cache (or not readable from this run)"; exit 0; fi
log "installer found in the cache, downloading and unpacking"
df -BM --output=avail "$RUNNER_TEMP" | tail -1 | sed 's/^/[data] free space: /'
curl -sS --fail -L "$URL" | zstd -d -q | tar -x -P --transform 's|^.*demo-setup\.exe$|'"$T"'/demo-setup.exe|' -f - 2> "$T/tar.err"
log "unpack exit ${PIPESTATUS[*]}"
unset URL
if [ ! -f "$T/demo-setup.exe" ]; then log "installer not unpacked"; head -3 "$T/tar.err" | cut -c1-200; find "$T" -maxdepth 3 | head -5; exit 0; fi
log "installer: $(stat -c %s "$T/demo-setup.exe") bytes"
# Facts about the installer for the byte-for-byte report (ci/data_proof.sh): numbers and checksums only.
FACTS="${INSTALLER_FACTS:-$RUNNER_TEMP/installer-facts}"; rm -rf "$FACTS"; mkdir -p "$FACTS"
echo "$(stat -c %s "$T/demo-setup.exe") $(sha256sum "$T/demo-setup.exe" | cut -d' ' -f1)" > "$FACTS/installer.txt"
( cd "$T" && 7z x -y -bd demo-setup.exe > 7z.log 2>&1 ); log "7z exit $?"
rm -f "$T/demo-setup.exe"
INNER=$(ls -S "$T"/*.exe 2>/dev/null | head -1)
if [ -z "$INNER" ]; then log "no inner installer"; ls -la "$T" | head; exit 0; fi
innoextract --version 2>/dev/null | head -1 > "$FACTS/innoextract-version.txt"
# the checksum the publisher's installer itself carries for every file it holds
innoextract --list-checksums --list-sizes --color=0 --progress=0 "$INNER" > "$FACTS/installer-list.txt" 2> "$FACTS/installer-list.err" || log "innoextract could not list the checksums: $(head -1 "$FACTS/installer-list.err" | cut -c1-160)"
innoextract -e -s -d "$T/out" -I base.scs "$INNER" > "$T/inno.log" 2>&1; rc=$?; log "innoextract exit $rc"
echo "exit $rc; lines of output that speak of a checksum, a warning or an error: $(grep -ciE 'checksum|warning|error' "$T/inno.log")" > "$FACTS/extract-base.txt"
F=$(find "$T/out" -iname base.scs | head -1)
if [ -z "$F" ]; then log "base.scs not extracted"; tail -3 "$T/inno.log" | cut -c1-200; exit 0; fi
mv "$F" "$DEST/base.scs"
rm -rf "$T"
log "base.scs: $(stat -c %s "$DEST/base.scs") bytes"
