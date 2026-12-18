#!/usr/bin/env bash
# Restores the official demo installer from this repository's Actions cache and extracts
# game data on the runner. It never sends game data to the phone or stores it in Git.
# The Windows cache key is read through GitHub's runtime cache API, the same route used by
# the existing Android workflow (which cannot restore this cross-OS cache by key alone).
#
#   demo_fulldata.sh <destination> [base|full]
#     base: extract base.scs only; missing cache is a non-fatal condition for older callers.
#     full: extract all six SCS archives and fail if the cached installer is unavailable.
#
# Runtime: ACTIONS_RUNTIME_TOKEN, ACTIONS_RESULTS_URL, RUNNER_TEMP, curl, zstd, tar,
#          7z, innoextract. The signed cache download URL is deliberately never logged.
set -uo pipefail
DEST="$1"
MODE="${2:-base}"
case "$MODE" in
  base) REQUIRED=0; NAMES=(base.scs) ;;
  full) REQUIRED=1; NAMES=(base.scs base_cfg.scs core.scs def.scs effect.scs locale.scs) ;;
  *) echo "usage: demo_fulldata.sh <destination> [base|full]" >&2; exit 2 ;;
esac
mkdir -p "$DEST"
T="${RUNNER_TEMP:?RUNNER_TEMP is required}/installer"
rm -rf "$T"; mkdir -p "$T"
log() { echo "[data $(date +%H:%M:%S)] $*"; }
fail_or_skip() {
  log "$*"
  if [ "$REQUIRED" = 1 ]; then exit 1; fi
  exit 0
}
if [ -z "${ACTIONS_RUNTIME_TOKEN:-}" ] || [ -z "${ACTIONS_RESULTS_URL:-}" ]; then
  fail_or_skip "cache service is not available to this step"
fi

VER="$(printf '%s' 'C:\demo-setup.exe|zstd-without-long|windows-only|1.0' | sha256sum | cut -d' ' -f1)"
URL="$(curl -sS --fail -X POST "${ACTIONS_RESULTS_URL}twirp/github.actions.results.api.v1.CacheService/GetCacheEntryDownloadURL" \
  -H "Authorization: Bearer ${ACTIONS_RUNTIME_TOKEN}" -H 'Content-Type: application/json' \
  -d "{\"key\":\"ets2demo-installer-v1\",\"restore_keys\":[],\"version\":\"${VER}\"}" \
  | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d.get("signed_download_url", "") if d.get("ok") else "")')" || URL=""
if [ -z "$URL" ]; then fail_or_skip "official installer cache entry is not available to this run"; fi
log "official installer found in the existing Actions cache; restoring it on the build runner"
df -BM --output=avail "$RUNNER_TEMP" | tail -1 | sed 's/^/[data] free space before restore: /'
if ! curl -sS --fail -L "$URL" | zstd -d -q | tar -x -P --transform 's|^.*demo-setup\.exe$|'"$T"'/demo-setup.exe|' -f - 2> "$T/tar.err"; then
  unset URL
  head -n 5 "$T/tar.err" 2>/dev/null | cut -c1-200
  fail_or_skip "cached installer restore/decompression failed"
fi
unset URL
if [ ! -s "$T/demo-setup.exe" ]; then fail_or_skip "cached installer archive did not contain demo-setup.exe"; fi
log "cached installer restored: $(stat -c %s "$T/demo-setup.exe") bytes"

# Facts used by data_proof.sh; names, sizes and checksums only.
FACTS="${INSTALLER_FACTS:-$RUNNER_TEMP/installer-facts}"
rm -rf "$FACTS"; mkdir -p "$FACTS"
echo "$(stat -c %s "$T/demo-setup.exe") $(sha256sum "$T/demo-setup.exe" | cut -d' ' -f1)" > "$FACTS/installer.txt"
if ! (cd "$T" && 7z x -y -bd demo-setup.exe > 7z.log 2>&1); then
  tail -n 8 "$T/7z.log" 2>/dev/null | cut -c1-200
  fail_or_skip "could not unpack the cached installer container"
fi
rm -f "$T/demo-setup.exe"
INNER="$(ls -S "$T"/*.exe 2>/dev/null | head -1)"
if [ -z "$INNER" ]; then fail_or_skip "no Inno Setup installer found in the cached archive"; fi
innoextract --version 2>/dev/null | head -n 1 > "$FACTS/innoextract-version.txt"
# This optional listing is useful evidence, but extraction does not depend on it.
innoextract --list-checksums --list-sizes --color=0 --progress=0 "$INNER" > "$FACTS/installer-list.txt" 2> "$FACTS/installer-list.err" \
  || log "innoextract could not list the installer checksums (the manifest verification still runs)"
ARGS=(-e -s -d "$T/out")
for name in "${NAMES[@]}"; do ARGS+=(-I "$name"); done
if ! timeout 2400 innoextract "${ARGS[@]}" "$INNER" > "$T/inno.log" 2>&1; then
  tail -n 12 "$T/inno.log" 2>/dev/null | cut -c1-240
  fail_or_skip "innoextract failed while reading the cached installer"
fi
messages="$(grep -ciE 'checksum|warning|error' "$T/inno.log" || true)"
echo "exit 0; selected ${#NAMES[@]} SCS archives; lines mentioning checksum, warning or error: $messages" > "$FACTS/extract-base.txt"
for name in "${NAMES[@]}"; do
  mapfile -t matches < <(find "$T/out" -type f -iname "$name" -print)
  if [ "${#matches[@]}" -ne 1 ]; then
    tail -n 12 "$T/inno.log" 2>/dev/null | cut -c1-240
    fail_or_skip "expected one $name from the installer, found ${#matches[@]}"
  fi
  mv -f "${matches[0]}" "$DEST/$name"
  log "$name: $(stat -c %s "$DEST/$name") bytes, sha256 $(sha256sum "$DEST/$name" | cut -d' ' -f1)"
done
rm -rf "$T"
df -BM --output=avail "$RUNNER_TEMP" | tail -1 | sed 's/^/[data] free space after restore/extraction: /'
log "RESULT extracted ${#NAMES[@]} official data archives from the existing Actions cache"
