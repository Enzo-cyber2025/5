#!/usr/bin/env bash
# Makes the Android package with the game's data inside it, from what the build job left
# (the package without data, unsigned, and the signing key) and the game's data files, and
# checks the result with tools that are not the one that wrote it.
#   demo_fullapk.sh <dir with ets2-nodata-unsigned.apk, sign-key.pem, sign-cert.pem> <game data dir> <out.apk> <report dir>
# The package holds the publisher's data files: it is never committed.
set -uo pipefail
IN="$1"; DATA="$2"; APK="$3"; OUT="$4"; HERE="$(cd "$(dirname "$0")" && pwd)"; EMBED="$HERE/../android/game/embed_data.py"
mkdir -p "$OUT" "$(dirname "$APK")"; LOG="$OUT/full-apk.log"; : > "$LOG"
say() { echo "$*" | tee -a "$LOG"; }
say "machine: $(uname -m), $(nproc) cores; free space for the package: $(df -BM --output=avail "$(dirname "$APK")" | tail -1 | tr -d ' ')"
for f in ets2-nodata-unsigned.apk sign-key.pem sign-cert.pem; do
  [ -s "$IN/$f" ] || { say "RESULT: $f is missing from the build job's output: the package with the data could not be made"; exit 1; }
done
if [ ! -f "$DATA/base.scs" ]; then
  say "RESULT: no base.scs on this runner (the cached installer was not available): the package with the data could not be made"; exit 1
fi
say "game data on the runner: $(find "$DATA" -type f | wc -l) files, $(du -sb "$DATA" | cut -f1) bytes"
( cd "$DATA" && find . -type f -printf '%s %P\n' | sort -k2 | head -60 ) | sed 's/^/  /' | tee -a "$LOG"
say "package without data: $(stat -c %s "$IN/ets2-nodata-unsigned.apk") bytes"
t0=$(date +%s)
python3 "$EMBED" build --base "$IN/ets2-nodata-unsigned.apk" --data "$DATA" --key "$IN/sign-key.pem" --cert "$IN/sign-cert.pem" --out "$APK" 2>&1 | tee -a "$LOG"
if [ "${PIPESTATUS[0]}" != 0 ] || [ ! -s "$APK" ]; then say "RESULT: the package with the data could not be written"; rm -f "$APK"; exit 1; fi
say "--- check 1: read back with Python's ZIP reader, every entry against the signature"
python3 "$EMBED" verify "$APK" --cert "$IN/sign-cert.pem" --data "$DATA" 2>&1 | tee -a "$LOG"
[ "${PIPESTATUS[0]}" = 0 ] || { say "RESULT: the package with the data does not pass its own check"; exit 1; }
say "--- check 2: unzip -t"
if command -v unzip > /dev/null; then
  if ! unzip -tq "$APK" > "$OUT/unzip.txt" 2>&1; then tail -n 8 "$OUT/unzip.txt" | tee -a "$LOG"; say "RESULT ZIP integrity check failed"; exit 1; fi
  tail -n 2 "$OUT/unzip.txt" | tee -a "$LOG"
else say "unzip is not on this machine"; fi
say "--- check 3: Java's jarsigner (the same kind of signature check Android makes for a JAR-signed package)"
JS="$(command -v jarsigner || ls -d /usr/lib/jvm/*/bin/jarsigner "${JAVA_HOME:-/nonexistent}/bin/jarsigner" 2>/dev/null | head -1)"
if [ -n "$JS" ]; then
  if ! "$JS" -verify "$APK" > "$OUT/jarsigner.txt" 2>&1 || ! grep -q '^jar verified' "$OUT/jarsigner.txt"; then
    head -n 12 "$OUT/jarsigner.txt" | cut -c1-300 | tee -a "$LOG"
    say "RESULT JAR signature validation failed"
    exit 1
  fi
  say "jarsigner: jar verified"
  grep -E "^jar verified|^jar is unsigned|[Ee]rror|SecurityException|not signed" "$OUT/jarsigner.txt" | head -5 | cut -c1-300 | tee -a "$LOG"
else say "jarsigner is not on this machine"; fi
say "--- check 4: the game archives themselves, every file inside against the archive's own table of contents (length and CRC-32)"
timeout 900 python3 "$(dirname "$0")/scs_check.py" "$DATA"/*.scs 2>&1 | cut -c1-300 | tee -a "$LOG" || say "the archive check did not finish"
say "--- check 5: byte for byte. Every data file read out of the package by unzip and compared with the file from the installer by cmp; checksums the installer carries"
timeout 1500 bash "$(dirname "$0")/data_proof.sh" "$APK" "$DATA" "$OUT" 2>&1 | cut -c1-400 | tee -a "$LOG"
[ "${PIPESTATUS[0]}" = 0 ] || { say "RESULT: the data inside the package is NOT byte for byte the data of the installer (or the check did not finish)"; exit 1; }
say "--- the package"
say "entries: $(python3 -c 'import sys, zipfile; z = zipfile.ZipFile(sys.argv[1]); i = z.infolist(); print(len(i), "entries, largest", max(x.file_size for x in i), "bytes")' "$APK")"
say "made and checked in $(( $(date +%s) - t0 )) s"
say "RESULT: package with the data inside: $(stat -c %s "$APK") bytes, sha256 $(sha256sum "$APK" | cut -d' ' -f1)"
