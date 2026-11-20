#!/usr/bin/env bash
# The small Android package: the recompiled game with NO game data inside. On its first start the app fetches the data
# by itself from a release of this project (android/game/fetch_files.c, data_list.txt). 66 MB, one ordinary .apk.
#   demo_small.sh make <dir with ets2-nodata-unsigned.apk, sign-key.pem, sign-cert.pem> <out.apk> <report dir>
#       signs the package of the build job (with the shader pack already added to it) the same way and with the same
#       key as the package with the data inside (JAR signature, android/game/embed_data.py), and checks it.
#   demo_small.sh publish <apk> <report dir>
#       only when the Android session before it proved the package (installed, fetched everything, every file byte
#       for byte the installer's, the game drew frames): puts the .apk into the release `small_tag` (ci/demo_live.conf),
#       downloads it back with no login and compares.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; TOP="$(cd "$HERE/../.." && pwd)"; EMBED="$HERE/../android/game/embed_data.py"
. "$HERE/demo_live.conf"
say() { echo "$*" | tee -a "$LOG"; }
case "${1:-}" in
make)
  IN="$2"; APK="$3"; OUT="$4"; mkdir -p "$OUT" "$(dirname "$APK")"; LOG="$OUT/small-apk.log"; : > "$LOG"
  for f in ets2-nodata-unsigned.apk sign-key.pem sign-cert.pem; do
    [ -s "$IN/$f" ] || { say "RESULT: $f is missing from the build job's output: the small package could not be made"; exit 1; }
  done
  say "package of the build job, unsigned: $(stat -c %s "$IN/ets2-nodata-unsigned.apk") bytes; shader pack in it: $(unzip -Z1 "$IN/ets2-nodata-unsigned.apk" | grep -c '^assets/vkr/shaders.vkpack$')"
  python3 "$EMBED" build --base "$IN/ets2-nodata-unsigned.apk" --data - --key "$IN/sign-key.pem" --cert "$IN/sign-cert.pem" --out "$APK" 2>&1 | tee -a "$LOG"
  if [ "${PIPESTATUS[0]}" != 0 ] || [ ! -s "$APK" ]; then say "RESULT: the small package could not be written"; rm -f "$APK"; exit 1; fi
  say "--- check 1: read back with Python's ZIP reader, every entry against the signature"
  python3 "$EMBED" verify "$APK" --cert "$IN/sign-cert.pem" 2>&1 | tee -a "$LOG"
  [ "${PIPESTATUS[0]}" = 0 ] || { say "RESULT: the small package does not pass its own check"; exit 1; }
  say "--- check 2: unzip -t"; unzip -tq "$APK" 2>&1 | tail -2 | tee -a "$LOG"
  say "--- check 3: Java's jarsigner"
  JS="$(command -v jarsigner || ls -d /usr/lib/jvm/*/bin/jarsigner "${JAVA_HOME:-/nonexistent}/bin/jarsigner" 2>/dev/null | head -1)"
  if [ -n "$JS" ]; then "$JS" -verify "$APK" > "$OUT/jarsigner.txt" 2>&1; say "jarsigner exit $?"; grep -E "^jar verified|^jar is unsigned|[Ee]rror|SecurityException|not signed" "$OUT/jarsigner.txt" | head -5 | cut -c1-300 | tee -a "$LOG"
  else say "jarsigner is not on this machine"; fi
  say "--- what is inside"
  say "entries: $(unzip -Z1 "$APK" | wc -l); game data files (assets/game/...): $(unzip -Z1 "$APK" | grep -c '^assets/game/'); .scs files anywhere: $(unzip -Z1 "$APK" | grep -ci '\.scs')"
  unzip -lv "$APK" | awk 'NR > 3 && $1 ~ /^[0-9]+$/ && NF >= 8 {print "  " $8 ": " $1 " bytes"}' | head -40 | tee -a "$LOG"
  say "the pieces the app will ask for (android/game/data_list.txt): $(grep -c . "$TOP/recomp/android/game/data_list.txt"), $(awk '{s += $2} END {print s}' "$TOP/recomp/android/game/data_list.txt") bytes"
  # whole files of the installer, for the comparison after the session (measured in session 47 from the installer itself)
  grep -E ' (base|base_cfg|core|def|effect|locale)\.scs$' "$TOP/ci-results/recomp/demo-android/data-sha256.txt" > "$OUT/data-sha256.txt"
  say "whole files to compare with after the session: $(wc -l < "$OUT/data-sha256.txt")"
  say "RESULT: small package: $(stat -c %s "$APK") bytes, sha256 $(sha256sum "$APK" | cut -d' ' -f1)"
  ;;
publish)
  APK="$2"; OUT="$3"; LOG="$OUT/small-release.txt"; : > "$LOG"; REPO="${GITHUB_REPOSITORY:?}"
  h="$(sha256sum "$APK" | cut -d' ' -f1)"; size="$(stat -c %s "$APK")"
  say "the small package: $size bytes, sha256 $h"
  ok=1
  grep -q '^RESULT install: Android accepted the package' "$OUT/android.log" || { say "not proven: the install"; ok=0; }
  grep -q '^RESULT installed file: byte for byte' "$OUT/android.log" || { say "not proven: the installed file is the package"; ok=0; }
  np="$(grep -c . "$TOP/recomp/android/game/data_list.txt")"; nf="$(awk '{print $4}' "$TOP/recomp/android/game/data_list.txt" | sort -u | wc -l)"
  grep -q "^RESULT fetch on Android: $np of $np pieces and $nf of $nf files byte for byte" "$OUT/fetch-proof.txt" 2> /dev/null || { say "not proven: the data fetched on Android ($(tail -n 1 "$OUT/fetch-proof.txt" 2> /dev/null))"; ok=0; }
  frames="$(sed -n 's/^RESULT vulkan renderer: frames \([0-9]*\),.*/\1/p' "$OUT/render-vulkan.txt" 2> /dev/null | tail -1)"
  [ "${frames:-0}" -ge 300 ] || { say "not proven: the game drawing after the fetch (frames: ${frames:-none})"; ok=0; }
  say "the session: fetch $(tail -n 1 "$OUT/fetch-proof.txt" 2> /dev/null | cut -c1-200); frames drawn by the game after it: ${frames:-none}"
  if [ "$ok" != 1 ]; then say "RESULT small release: NOT PUBLISHED, the session did not prove the package"; exit 1; fi
  N="$OUT/small-notes.md"
  {
    echo "**ETS 2 Demo R** — a demo oficial gratuita do Euro Truck Simulator 2 (1.40.4.8), recompilada para Android ARM64."
    echo
    echo "Um arquivo só: \`$small_name\` ($(( size / 1000000 )) MB). Baixe, toque nele e instale (o Android pede para permitir a instalação de apps desta fonte)."
    echo
    echo "Os dados do jogo (6,2 GB) **não** vêm dentro deste APK. Na primeira abertura o app mostra uma tela, você toca nela e ele baixa os dados sozinho, confere e começa o jogo. Precisa de uns 7 GB livres e de Wi-Fi. Se a rede cair ou o app for fechado, ele continua de onde parou ao ser aberto de novo. Depois disso não usa mais a internet."
    echo
    echo "Testado só em um Android 14 ARM64 dentro de um contêiner no CI, com Vulkan por software. Nunca em um celular de verdade."
    echo
    echo "O jogo e os dados são da SCS Software; este projeto não é da SCS nem tem ligação com ela."
    echo
    echo '```'
    echo "$h  $small_name  ($size bytes)"
    echo '```'
  } > "$N"
  TITLE="ETS 2 Demo R para Android (APK pequeno, baixa os dados sozinho)"
  if gh release view "$small_tag" -R "$REPO" > /dev/null 2>&1; then gh release edit "$small_tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease > /dev/null 2>&1; say "the release '$small_tag' is there already: notes replaced"
  elif gh release create "$small_tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease > "$OUT/../create.txt" 2>&1; then say "release made"
  else say "$(tail -n 3 "$OUT/../create.txt" | cut -c1-300)"; say "RESULT small release: NOT PUBLISHED, GitHub refused the release"; exit 1; fi
  D="$(mktemp -d)"; cp "$APK" "$D/$small_name"
  up=0
  for attempt in 1 2 3; do
    if gh release upload "$small_tag" -R "$REPO" "$D/$small_name" --clobber < /dev/null > "$D/up.txt" 2>&1; then up=1; break; fi
    say "upload, attempt $attempt: $(tail -n 1 "$D/up.txt" | cut -c1-300)"; sleep 15
  done
  [ "$up" = 1 ] || { say "RESULT small release: NOT PUBLISHED, the upload failed"; exit 1; }
  URL="https://github.com/$REPO/releases/download/$small_tag/$small_name"
  say "link: $URL"
  say "release page: https://github.com/$REPO/releases/tag/$small_tag"
  gh api "repos/$REPO/releases/tags/$small_tag" --jq '"release id \(.id), draft \(.draft), prerelease \(.prerelease), files: \([.assets[] | "\(.name) \(.size) bytes"] | join(", "))"' 2>&1 | tee -a "$LOG"
  sleep 5
  say "downloaded back with no login (plain curl, no token): $(curl -sS -L --fail --retry 4 --retry-delay 10 -o "$D/back.apk" -w 'HTTP %{http_code}, %{size_download} bytes, %{time_total} s, content type %{content_type}' "$URL" 2>&1)"
  say "first bytes of the download: $(head -c 4 "$D/back.apk" | od -An -c | tr -s ' ') (a .apk starts with P K 003 004)"
  if cmp -s "$APK" "$D/back.apk"; then say "RESULT small release: published; the download is byte for byte the package that was installed and played in this session ($size bytes, sha256 $(sha256sum "$D/back.apk" | cut -d' ' -f1))"
  else say "RESULT small release: the download is NOT the package of this session"; exit 1; fi
  ;;
*) echo "usage: demo_small.sh make|publish ..."; exit 2 ;;
esac
