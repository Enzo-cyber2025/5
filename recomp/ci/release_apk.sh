#!/usr/bin/env bash
# A package with the game data inside, uploaded by a demo run, into a release of this repository: a link that does not
# expire. Settings: ci/release.conf.
#   release_apk.sh get <folder> <report folder>      the package of that run into <folder>/<artifact_name>, checked
#   release_apk.sh publish <folder> <report folder>  cut into parts, the release, and every part downloaded back
# A file of a release can be at most 2 GiB, so the package goes as a 7z archive without compression in volumes of
# part_mib MiB (<set_name>.7z.001, .002, ...): 7-Zip, and ZArchiver on Android, open the .001 and give the .apk back.
# One part is stopped on purpose while it is downloaded back and continued through the same link, to show that a
# download that stopped can go on from where it was.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/release.conf"
MODE="$1"; DIR="$2"; OUT="$3"
REPO="${GITHUB_REPOSITORY:?}"
mkdir -p "$DIR" "$OUT"
LOG="$OUT/release.txt"
say() { echo "$*" | tee -a "$LOG"; }
APK="$DIR/$artifact_name"
BASE="${set_name:-${artifact_name%.apk}}"
MIB="${part_mib:-2000}"
URL="https://github.com/$REPO/releases/download/$tag"

if [ "$MODE" = get ]; then
  : > "$LOG"
  say "release '$tag' from the package of run $run_id (artifact $artifact_id, session $session); expected: $bytes bytes, sha256 $sha256"
  f="$(find "$DIR" -type f 2>/dev/null | head -1)"
  if [ -n "$f" ] && [ "$f" != "$APK" ]; then mv "$f" "$APK"; fi
  if [ ! -s "$APK" ]; then
    say "the download step gave no file; asking the API for the artifact"
    curl -sS -L --fail --retry 3 --retry-delay 10 -H "Authorization: Bearer ${GH_TOKEN:?}" -H "Accept: application/vnd.github+json" \
      "https://api.github.com/repos/$REPO/actions/artifacts/$artifact_id/zip" -o "$APK" || say "the API download failed"
  fi
  [ -s "$APK" ] || { say "RESULT release: NOT MADE, the package of run $run_id could not be downloaded (artifacts are kept 7 days)"; exit 1; }
  got="$(sha256sum "$APK" | cut -d' ' -f1)"
  if [ "$got" != "$sha256" ] && unzip -l "$APK" "$artifact_name" > /dev/null 2>&1; then      # the download came as a .zip around the .apk
    say "the download is a .zip around the package; taking the package out"
    unzip -p "$APK" "$artifact_name" > "$APK.in" && mv "$APK.in" "$APK"
    got="$(sha256sum "$APK" | cut -d' ' -f1)"
  fi
  say "downloaded: $(stat -c %s "$APK") bytes, sha256 $got"
  if [ "$got" != "$sha256" ] || [ "$(stat -c %s "$APK")" != "$bytes" ]; then
    say "RESULT release: NOT MADE, the downloaded file is not the package named in release.conf"; exit 1
  fi
  say "the downloaded file is the package of session $session, byte count and SHA-256 as in release.conf"
  exit 0
fi

[ "$MODE" = publish ] || { echo "usage: release_apk.sh get|publish <folder> <report folder>"; exit 2; }
[ -s "$APK" ] || { say "RESULT release: NOT MADE, no package in $DIR"; exit 1; }
P="$DIR/parts"; rm -rf "$P"; mkdir -p "$P"
say "--- parts"
say "one part: $MIB MiB"
( cd "$DIR" && 7z a -t7z -mx=0 "-v${MIB}m" -bso0 -bsp0 "$P/$BASE.7z" "$artifact_name" ) 2>&1 | tail -n 5 | tee -a "$LOG"
ls "$P"/"$BASE".7z.* > /dev/null 2>&1 || { say "RESULT release: NOT MADE, 7z made no parts"; exit 1; }
: > "$OUT/parts.sha256"; : > "$DIR/parts.size"
for f in "$P"/"$BASE".7z.*; do
  s="$(stat -c %s "$f")"
  [ "$s" -lt 2147483648 ] || { say "RESULT release: NOT MADE, part $(basename "$f") has $s bytes, a release takes less than 2 GiB in one file"; exit 1; }
  h="$(sha256sum "$f" | cut -d' ' -f1)"
  echo "$h  $(basename "$f")" >> "$OUT/parts.sha256"
  echo "$s $(basename "$f")" >> "$DIR/parts.size"
  say "$(basename "$f"): $s bytes, sha256 $h"
done
NPARTS="$(wc -l < "$OUT/parts.sha256")"
rm -f "$APK"                                           # room on the disk: from here on the package exists only as the parts
say "free space after cutting: $(df -BM --output=avail "$DIR" | tail -1 | tr -d ' ')"

head_sha="$(gh api "repos/$REPO/actions/runs/$run_id" --jq .head_sha 2>/dev/null)"
LAST="$(tail -n 1 "$OUT/parts.sha256" | awk '{print $2}')"
# files the release holds already under other names (an earlier cut of the same package): they stay, the notes name them
OTHER="$(gh api "repos/$REPO/releases/tags/$tag" --jq '.assets[] | "\(.name) \(.size) \(.digest // "")"' 2>/dev/null | grep -v "^$BASE\.7z\." || true)"
N="$OUT/notes.md"
{
  echo "APK da demo oficial gratuita do Euro Truck Simulator 2 recompilada para Android ARM64 (sessão $session; execução \`$run_id\`, commit \`${head_sha:0:8}\`). Experimental: só foi testado em um Android 14 emulado, sem placa de vídeo; nunca em um celular."
  echo
  echo "O GitHub aceita no máximo 2 GiB por arquivo de release, então o APK ($bytes bytes) vem em $NPARTS partes de até $MIB MiB de um arquivo 7z **sem compressão e sem senha**. Os links não expiram e não pedem login."
  echo
  echo "**Partes** (baixe uma de cada vez; se uma parar, baixe só ela de novo)"
  echo
  while read -r sz name; do echo "- [\`$name\`]($URL/$name) ($sz bytes)"; done < "$DIR/parts.size"
  echo
  echo "**Como juntar**"
  echo "1. Deixe as $NPARTS partes (\`$BASE.7z.001\` até \`$LAST\`) na mesma pasta, inteiras (confira o tamanho de cada uma)."
  echo "2. No Android: abra \`$BASE.7z.001\` com o ZArchiver e extraia. No PC: abra o \`.001\` com o 7-Zip e extraia (ou \`7z x $BASE.7z.001\`)."
  echo "3. Sai o arquivo \`$artifact_name\`. Apague as partes e instale-o."
  echo
  echo "Espaço livre necessário: 5,84 GiB para as partes mais 5,84 GiB para o APK extraído (11,7 GiB ao mesmo tempo); depois de apagar as partes, a instalação ocupa outros 5,84 GiB."
  echo
  echo "Com um programa que continua downloads (no PC ou no Termux: \`curl -L -C - -O $URL/$BASE.7z.001\`), uma parte que parou segue de onde estava."
  echo
  echo "**Conferência**"
  echo
  echo "\`$artifact_name\`: $bytes bytes, SHA-256 \`$sha256\`"
  echo
  echo '```'
  cat "$OUT/parts.sha256"
  echo '```'
  if [ -n "$OTHER" ]; then
    echo
    echo "**Corte anterior do mesmo APK** (partes maiores; continua válido para quem já baixou partes dele, mas não misture com as partes acima: abra o \`.001\` do mesmo conjunto)"
    echo
    echo '```'
    echo "$OTHER"
    echo '```'
  fi
  echo
  echo "O APK contém os arquivos de dados da demo oficial, que são da SCS Software; este projeto não é da SCS nem tem ligação com ela. Código e relatórios: pasta \`recomp/\` do repositório."
} > "$N"
[ -z "$OTHER" ] || say "files of the release under other names, left where they are: $(echo "$OTHER" | awk '{print $1}' | tr '\n' ' ')"

say "--- the release"
TITLE="ETS2 demo para Android ARM64 (recomp), APK com os dados, sessao $session"
if gh release view "$tag" -R "$REPO" > /dev/null 2>&1; then
  say "the release '$tag' is there already: its notes are replaced, the parts named $BASE.7z.* are put in (replaced if there)"
  gh release edit "$tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease 2>&1 | tail -n 2 | tee -a "$LOG"
else
  if [ -n "$head_sha" ] && gh release create "$tag" -R "$REPO" --target "$head_sha" --title "$TITLE" --notes-file "$N" --prerelease > "$DIR/create.txt" 2>&1; then
    say "release made, its tag on the commit the package was built from ($head_sha)"
  else
    say "could not put the tag on commit $head_sha: $(tail -n 2 "$DIR/create.txt" 2>/dev/null | tr '\n' ' ' | cut -c1-300)"
    if gh release create "$tag" -R "$REPO" --title "$TITLE" --notes-file "$N" --prerelease > "$DIR/create.txt" 2>&1; then
      say "release made, its tag on the default branch (the tag only holds the files; the package was built from $head_sha)"
    else
      say "$(tail -n 3 "$DIR/create.txt" | cut -c1-300)"
      say "RESULT release: NOT MADE, GitHub refused the release"; exit 1
    fi
  fi
fi
for f in "$P"/"$BASE".7z.*; do
  ok=0
  for attempt in 1 2 3; do
    t0=$(date +%s)
    if gh release upload "$tag" -R "$REPO" "$f" --clobber > "$DIR/upload.txt" 2>&1; then ok=1; say "uploaded $(basename "$f") in $(( $(date +%s) - t0 )) s"; break; fi
    say "upload of $(basename "$f"), attempt $attempt: $(tail -n 1 "$DIR/upload.txt" | cut -c1-300)"; sleep 20
  done
  [ "$ok" = 1 ] || { say "RESULT release: NOT COMPLETE, $(basename "$f") could not be uploaded"; exit 1; }
done
rm -rf "$P"
say "release page: https://github.com/$REPO/releases/tag/$tag"
gh api "repos/$REPO/releases/tags/$tag" --jq '"release id \(.id), draft \(.draft), prerelease \(.prerelease), published \(.published_at), tag on \(.target_commitish)", (.assets[] | "asset \(.name): \(.size) bytes, state \(.state), \(.browser_download_url)")' 2>&1 | tee -a "$LOG"

say "--- downloaded back from the public links, with no login (plain curl, no token)"
B="$DIR/back"; rm -rf "$B"; mkdir -p "$B"
bad=0; first=1
while read -r h name; do
  url="$URL/$name"
  t0=$(date +%s)
  cont=""
  if [ "$first" = 1 ]; then                              # a download that stops, then goes on from where it was
    first=0
    want="$(awk -v n="$name" '$2 == n {print $1}' "$DIR/parts.size")"
    curl -sS -L --max-time 4 -o "$B/$name" "$url" > /dev/null 2>&1 || true
    cut="$(stat -c %s "$B/$name" 2> /dev/null || echo 0)"
    if [ "$cut" -gt 0 ] && [ "$cut" -lt "${want:-0}" ]; then
      sleep 5
      say "$name: stopped on purpose after $cut of $want bytes; continued through the same link, asking only for the rest (curl -C -)"
      cont="-C -"
    else
      say "$name: the download could not be stopped half way ($cut of $want bytes after 4 s); downloaded whole"; rm -f "$B/$name"
    fi
  fi
  code="$(curl $cont -sS -L --fail --retry 4 --retry-delay 15 -o "$B/$name" -w '%{http_code}' "$url" 2>> "$LOG")" || true
  if [ -s "$B/$name" ]; then
    g="$(sha256sum "$B/$name" | cut -d' ' -f1)"
    if [ "$g" = "$h" ]; then say "$name: HTTP $code${cont:+ (206: the server sent only the rest)}, $(stat -c %s "$B/$name") bytes in $(( $(date +%s) - t0 )) s, sha256 the same as the part uploaded"; else say "$name: HTTP $code, sha256 $g is NOT the part uploaded"; bad=1; fi
  else
    say "$name: HTTP $code, nothing downloaded from $url"; bad=1
  fi
done < "$OUT/parts.sha256"
if [ "$bad" = 0 ]; then
  say "7z test of the downloaded parts: $(7z t "$B/$BASE.7z.001" 2>&1 | grep -E 'Everything is Ok|Error|ERROR' | head -3 | tr '\n' ' ')"
  joined="$(7z x -so "$B/$BASE.7z.001" 2>/dev/null | sha256sum | cut -d' ' -f1)"
  say "the .apk that the downloaded parts give: sha256 $joined"
  say "what the archive holds: $(7z l -slt "$B/$BASE.7z.001" 2>/dev/null | grep -E '^(Path|Size|Encrypted|Method) = ' | tail -n 4 | tr '\n' ';')"
  if [ "$joined" = "$sha256" ]; then
    say "RESULT release: the $NPARTS parts downloaded from the release, with no login, give byte for byte the package of session $session ($bytes bytes, sha256 $sha256)"
  else
    say "RESULT release: the parts downloaded back do NOT give the package"; bad=1
  fi
else
  say "RESULT release: NOT PROVEN, a part could not be downloaded back or differs"
fi
rm -rf "$B"
exit "$bad"
