#!/usr/bin/env bash
# The game's data files as files of a release, for the Android package that fetches its data by itself
# (android/game/fetch_files.c). Settings: ci/release.conf (kind=data).
#   release_data.sh <work folder> <report folder>
# 1. the app's fetch code on made-up files (tests/fetch/run.sh);
# 2. the data files are taken out of the package with the data inside that is already in the release `tag`
#    (its parts are downloaded from the public links and joined; SHA-256 as in release.conf), with unzip: the small
#    files whole, base.scs as the six pieces of 1 GiB it is stored in there (a file of a release must be under 2 GiB);
# 3. whole files against the SHA-256 measured from the publisher's installer (demo-android/data-proof.txt);
# 4. the pieces go into the release `data_tag`;
# 5. the app's own fetch and network code (fetch_files.c + data/http_jni.c, java.net through JNI) on this machine's
#    Java fetches everything back from the public links, stopped twice on the way, and the result is compared byte
#    for byte with the files of step 2.
# Only names, lengths and checksums are written to the report.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; TOP="$(cd "$HERE/../.." && pwd)"
. "$HERE/release.conf"
W="$1"; OUT="$2"; REPO="${GITHUB_REPOSITORY:?}"
mkdir -p "$W" "$OUT"; LOG="$OUT/data-release.txt"; : > "$LOG"
say() { echo "$*" | tee -a "$LOG"; }
SRC="https://github.com/$REPO/releases/download/$tag"
URL="https://github.com/$REPO/releases/download/$data_tag"
SMALL="base_cfg.scs core.scs def.scs effect.scs locale.scs"
want_sha() {
  case "$1" in
    base.scs) echo f0e0f89490acc6699500755875b38062c2d1da6c24faf600485142470810f774 ;;
    base_cfg.scs) echo ff025df14bf7c911742591023230ce4f548439c1b58cbdeffe8961f463ff0a23 ;;
    core.scs) echo a24b7a1048364535992e1a6687379caeed976a0afc43f5ebdace004e9e38588c ;;
    def.scs) echo 15ad4f1b00ca5ecb260d05677e4391cbe5c0690d8d320961b4d63f85e219aa5d ;;
    effect.scs) echo c8203bc87a93cb9d634c843e3b8465e0b564d07fb31a174f1d5c27b229a79732 ;;
    locale.scs) echo 255917d3f697a23ce3c359b64bc08845ce53af564fe1083216a9aaf7e8c57225 ;;
  esac
}

say "--- 1. programa de teste (not the game): the app's fetch code on made-up files"
bash "$TOP/recomp/tests/fetch/run.sh" "$W/ft" 2> /dev/null | grep -E '^(ok|WRONG|RESULT|compiler|made-up)' | tee -a "$LOG"
grep -q '^RESULT fetch test: [0-9]* checks, 0 wrong' "$LOG" || { say "RESULT data release: NOT MADE, the fetch code fails its test"; exit 1; }
rm -rf "$W/ft"

say "--- 2. the data files, out of the package with the data inside (release $tag, parts $set_name.7z.*)"
P="$W/parts"; mkdir -p "$P"
for name in $(gh api "repos/$REPO/releases/tags/$tag" --jq '.assets[].name' | grep "^$set_name\.7z\." | sort); do
  curl -sS -L --fail --retry 4 --retry-delay 15 -o "$P/$name" "$SRC/$name" || { say "RESULT data release: NOT MADE, $name could not be downloaded"; exit 1; }
done
say "parts downloaded: $(ls "$P" | wc -l), $(du -sb "$P" | cut -f1) bytes"
( cd "$W" && 7z x -y -bso0 -bsp0 "$P/$set_name.7z.001" ) 2>&1 | tail -n 3 | tee -a "$LOG"
rm -rf "$P"
APK="$W/$artifact_name"
got="$(sha256sum "$APK" 2> /dev/null | cut -d' ' -f1)"
say "package: $(stat -c %s "$APK" 2> /dev/null) bytes, sha256 $got"
[ "$got" = "$sha256" ] || { say "RESULT data release: NOT MADE, the package is not the one named in release.conf"; exit 1; }
D="$W/data"; mkdir -p "$D"; LIST="$OUT/data-list.txt"; : > "$LIST"
for f in $SMALL; do
  unzip -p "$APK" "assets/game/$f" > "$D/$f" || { say "RESULT data release: NOT MADE, $f is not in the package"; exit 1; }
  echo "$(sha256sum "$D/$f" | cut -d' ' -f1) $(stat -c %s "$D/$f") $f $f" >> "$LIST"
done
for e in $(unzip -Z1 "$APK" 'assets/game/base.scs.piece*' | sort); do
  a="$(basename "$e")"
  unzip -p "$APK" "$e" > "$D/$a" || { say "RESULT data release: NOT MADE, $a could not be read"; exit 1; }
  echo "$(sha256sum "$D/$a" | cut -d' ' -f1) $(stat -c %s "$D/$a") $a base.scs" >> "$LIST"
done
rm -f "$APK"
say "pieces: $(wc -l < "$LIST"), $(awk '{s += $2} END {print s}' "$LIST") bytes (sha256, bytes, name of the piece, file it belongs to):"
cat "$LIST" | tee -a "$LOG"

say "--- 3. whole files against the SHA-256 measured from the publisher's installer"
bad=0
for f in $SMALL base.scs; do
  if [ "$f" = base.scs ]; then h="$(cat "$D"/base.scs.piece* | sha256sum | cut -d' ' -f1)"; s="$(cat "$D"/base.scs.piece* | wc -c)"; else h="$(sha256sum "$D/$f" | cut -d' ' -f1)"; s="$(stat -c %s "$D/$f")"; fi
  if [ "$h" = "$(want_sha "$f")" ]; then say "$f: $s bytes, sha256 $h, the installer's"; else say "$f: $s bytes, sha256 $h is NOT the installer's $(want_sha "$f")"; bad=1; fi
done
[ "$bad" = 0 ] || { say "RESULT data release: NOT MADE, a file is not the installer's"; exit 1; }

say "--- 4. the release"
N="$OUT/data-notes.md"
{
  echo "Arquivos de dados da demo oficial gratuita do Euro Truck Simulator 2 1.40.4.8, byte a byte como o instalador oficial da SCS Software os traz. São da SCS Software; este projeto não é da SCS nem tem ligação com ela."
  echo
  echo "**Não é preciso baixar nada daqui à mão.** O app \`ETS 2 Demo R\` (o APK pequeno deste repositório) busca estes arquivos sozinho na primeira abertura, confere cada trecho pelo SHA-256 e continua de onde parou se a rede cair ou o app for fechado."
  echo
  echo "\`base.scs\` (6.143.823.061 bytes) vem em 6 trechos de até 1 GiB, porque o GitHub aceita no máximo 2 GiB por arquivo; o app junta os trechos."
  echo
  echo '```'
  awk '{print $1 "  " $3 "  (" $2 " bytes)"}' "$LIST"
  echo '```'
} > "$N"
TITLE="ETS2 demo 1.40.4.8: arquivos de dados para o app Android (recomp)"
if gh release view "$data_tag" -R "$REPO" > /dev/null 2>&1; then
  say "the release '$data_tag' is there already: its notes are replaced, the pieces are put in (replaced if there)"
  gh release edit "$data_tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease > /dev/null 2>&1
elif gh release create "$data_tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease > "$W/create.txt" 2>&1; then
  say "release made (its tag on the default branch; the tag only holds the files)"
else
  say "$(tail -n 3 "$W/create.txt" | cut -c1-300)"; say "RESULT data release: NOT MADE, GitHub refused the release"; exit 1
fi
while read -r h s a f; do
  ok=0
  for attempt in 1 2 3; do
    t0=$(date +%s)
    if gh release upload "$data_tag" -R "$REPO" "$D/$a" --clobber < /dev/null > "$W/upload.txt" 2>&1; then ok=1; say "uploaded $a ($s bytes) in $(( $(date +%s) - t0 )) s"; break; fi
    say "upload of $a, attempt $attempt: $(tail -n 1 "$W/upload.txt" | cut -c1-300)"; sleep 20
  done
  [ "$ok" = 1 ] || { say "RESULT data release: NOT COMPLETE, $a could not be uploaded"; exit 1; }
done < "$LIST"
say "release page: https://github.com/$REPO/releases/tag/$data_tag"
gh api "repos/$REPO/releases/tags/$data_tag" --jq '"release id \(.id), draft \(.draft), prerelease \(.prerelease), files \(.assets | length)"' 2>&1 | tee -a "$LOG"
say "a piece asked for with no login (plain curl, no token): $(curl -sS -L -o /dev/null -r 0-99 -w 'HTTP %{http_code}, %{size_download} bytes of the 100 asked for' "$URL/core.scs" 2>&1)"

say "--- 5. the app's own fetch and network code (fetch_files.c + http_jni.c: java.net through JNI) on this machine's Java, from the public links"
JH="${JAVA_HOME:-${JAVA_HOME_17_X64:-}}"
[ -n "$JH" ] || JH="$(dirname "$(dirname "$(readlink -f "$(command -v javac 2> /dev/null || echo /nonexistent)")")")"
LJ="$(find "$JH" -name libjvm.so 2> /dev/null | head -1)"
if [ -z "$LJ" ] || [ ! -f "$JH/include/jni.h" ]; then say "RESULT data release: files uploaded, the app's code NOT TESTED on them (no Java development kit on this machine)"; exit 1; fi
say "Java: $("$JH/bin/java" -version 2>&1 | head -1)"
G="$TOP/recomp/android/game"
if ! cc -O2 -w -DWITH_JVM -I "$JH/include" -I "$JH/include/linux" -I "$G" -I "$TOP/recomp/data" -o "$W/fetch_jni" "$TOP/recomp/tests/fetch/fetch_cli.c" "$G/fetch_files.c" "$TOP/recomp/data/http_jni.c" \
     -L "$(dirname "$LJ")" -ljvm -Wl,-rpath,"$(dirname "$LJ")" 2> "$W/jni.err"; then
  say "the code does not compile here: $(head -3 "$W/jni.err" | tr '\n' ' ')"; say "RESULT data release: files uploaded, the app's code NOT TESTED on them"; exit 1
fi
t0=$(date +%s)
FETCH_STOP_AT=700000000 "$W/fetch_jni" "$LIST" "jni:$URL/" "$W/got" 2> "$W/j1.log" | tee -a "$LOG"                 # as when the app is closed, in the middle of the first piece of base.scs
FETCH_FAIL_AT=1500000000 "$W/fetch_jni" "$LIST" "jni:$URL/" "$W/got" 2> "$W/j2.log" | tee -a "$LOG"                # as when the network stays away, in the middle of another piece
ls -la "$W/got" | awk 'NR > 1 && $9 !~ /^\.+$/ {print "  on the disk now: " $9 ": " $5 " bytes"}' | tee -a "$LOG"
"$W/fetch_jni" "$LIST" "jni:$URL/" "$W/got" 2> "$W/j3.log" | tee "$W/j3.out" | tee -a "$LOG"
grep -h "network:" "$W"/j?.log | head -5 | cut -c1-240 | tee -a "$LOG"
say "three runs: $(( $(date +%s) - t0 )) s"
bad=0
grep -q '^result 0' "$W/j3.out" || { say "the fetch did not finish: $(tail -n 2 "$W/j3.log" | tr '\n' ' ' | cut -c1-300)"; bad=1; }
for f in $SMALL base.scs; do
  if [ ! -f "$W/got/$f" ]; then say "$f: missing"; bad=1; continue; fi
  if [ "$f" = base.scs ]; then cat "$D"/base.scs.piece* | cmp -s - "$W/got/$f"; same=$?; else cmp -s "$D/$f" "$W/got/$f"; same=$?; fi
  h="$(sha256sum "$W/got/$f" | cut -d' ' -f1)"
  if [ "$same" = 0 ] && [ "$h" = "$(want_sha "$f")" ]; then say "$f: $(stat -c %s "$W/got/$f") bytes, byte for byte the file taken out of the package (cmp), sha256 $h, the installer's"
  else say "$f: NOT the same (cmp exit $same, sha256 $h)"; bad=1; fi
done
say "left in the folder besides the six files: $(ls "$W/got" | grep -vE '^(base|base_cfg|core|def|effect|locale)\.scs$' | tr '\n' ' ')"
rm -rf "$W/got" "$D"
if [ "$bad" = 0 ]; then say "RESULT data release: $(wc -l < "$LIST") pieces in the release; fetched back by the app's own code from the public links, stopped twice on the way: 6 of 6 files byte for byte the installer's"
else say "RESULT data release: the files fetched back are NOT all right"; fi
exit "$bad"
