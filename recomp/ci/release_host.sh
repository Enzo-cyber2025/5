#!/usr/bin/env bash
# The Android package with the data inside (one .apk of 5.84 GiB), put on a file host outside GitHub: gofile.io, with
# no account (the host makes a guest account for the upload). The repository owner asked for it: a file of a GitHub
# release can be at most 2 GiB, and the one-piece download from GitHub's artifact storage stopped for him at 2.6 GB.
# The host deletes files of guests that nobody downloads for some days: this is NOT a link without an end.
# Settings: ci/release.conf (kind=host).
#   release_host.sh <work folder> <report folder>
# 1. the package: the parts in the release `tag` are downloaded and joined; SHA-256 as in release.conf;
# 2. upload (https://gofile.io/api: POST /uploadfile with no token); the host's answer, without the guest token, goes
#    into the report; the MD5 and length the host computed are compared with the file's;
# 3. the whole file downloaded back from the host's storage server with the uploader's guest account, stopped on
#    purpose and continued; SHA-256 against the package;
# 4. as another visitor (a second guest account): a range of bytes beyond 2.7 GB, compared with the package.
# The guest tokens stay on the runner (masked in the log, never written to the report): after the run nobody can
# change or delete the upload. Only names, lengths, checksums and the link are written to the report.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/release.conf"
W="$1"; OUT="$2"; REPO="${GITHUB_REPOSITORY:?}"
mkdir -p "$W" "$OUT"; LOG="$OUT/host-release.txt"; : > "$LOG"
say() { echo "$*" | tee -a "$LOG"; }
SRC="https://github.com/$REPO/releases/download/$tag"

APK="$W/$artifact_name"
if [ "${host_from:-parts}" = artifact ]; then
  # host_from=artifact: the workflow's steps before this one downloaded the artifact of run $run_id into this folder and
  # compared it with release.conf (release_apk.sh get); nothing to join
  say "--- 1. the package (artifact $artifact_id of run $run_id, session $session)"
  [ -s "$APK" ] || { say "RESULT host: NOT UPLOADED, the artifact of run $run_id is not here"; exit 1; }
else
say "--- 1. the package (release $tag, parts $set_name.7z.*)"
P="$W/parts"; mkdir -p "$P"
for name in $(gh api "repos/$REPO/releases/tags/$tag" --jq '.assets[].name' | grep "^$set_name\.7z\." | sort); do
  curl -sS -L --fail --retry 4 --retry-delay 15 -o "$P/$name" "$SRC/$name" || { say "RESULT host: NOT UPLOADED, $name could not be downloaded"; exit 1; }
done
say "parts downloaded: $(ls "$P" | wc -l), $(du -sb "$P" | cut -f1) bytes"
( cd "$W" && 7z x -y -bso0 -bsp0 "$P/$set_name.7z.001" ) 2>&1 | tail -n 3 | tee -a "$LOG"
rm -rf "$P"
fi
got="$(sha256sum "$APK" 2> /dev/null | cut -d' ' -f1)"; size="$(stat -c %s "$APK" 2> /dev/null)"
say "package: $size bytes, sha256 $got"
[ "$got" = "$sha256" ] || { say "RESULT host: NOT UPLOADED, the package is not the one named in release.conf"; exit 1; }
md5="$(md5sum "$APK" | cut -d' ' -f1)"
say "md5 of the package (the checksum this host reports): $md5"

say "--- 2. upload to gofile.io, no account"
up=0
# HTTP/1.1 and no "Expect: 100-continue": the first try (HTTP/2, curl's defaults) went at 2 MB/s and the host's
# front server answered 502 "Error forwarding request to upload server" after 386 MB (sa-sao) and after 23 MB.
n_try=0
for ep in $host_endpoints; do
  n_try=$((n_try + 1)); [ "$n_try" -gt 1 ] && sleep 30
  t0=$(date +%s)
  w="$(curl -sS --http1.1 -H 'Expect:' -X POST "https://$ep/uploadfile" -F "file=@$APK;filename=$artifact_name;type=application/vnd.android.package-archive" \
        --connect-timeout 30 --max-time 6000 -D "$W/up.hdr" -o "$W/up.json" -w 'HTTP %{http_code}, %{size_upload} bytes sent, %{speed_upload} bytes/s' 2> "$W/up.err")"; rc=$?
  say "try $n_try, $ep: curl exit $rc after $(( $(date +%s) - t0 )) s; $w $(head -c 200 "$W/up.err" | tr '\n' ' ')"
  if [ "$rc" = 0 ] && python3 -c 'import json, sys; sys.exit(0 if json.load(open(sys.argv[1])).get("status") == "ok" else 1)' "$W/up.json" 2> /dev/null; then up=1; break; fi
  say "  the host's answer: $(head -c 300 "$W/up.json" 2> /dev/null | tr '\n' ' ') | headers: $(grep -iE '^(server|via|x-|cf-|retry-after|content-type):' "$W/up.hdr" 2> /dev/null | tr -d '\r' | tr '\n' ';' | cut -c1-300)"
done
[ "$up" = 1 ] || { say "RESULT host: NOT UPLOADED, the host did not take the file"; exit 1; }
TOKEN="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["data"].get("guestToken", ""))' "$W/up.json")"
[ -n "$TOKEN" ] && echo "::add-mask::$TOKEN"
python3 - "$W/up.json" "$OUT/host-answer.json" "$W/vars.sh" <<'PY'
import json, shlex, sys, urllib.parse
d = json.load(open(sys.argv[1]))["data"]
d.pop("guestToken", None)                      # the token never leaves the runner
json.dump(d, open(sys.argv[2], "w"), indent=1, sort_keys=True)
srv = (d.get("servers") or [""])[0]
with open(sys.argv[3], "w") as f:
    for k, v in (("H_PAGE", d.get("downloadPage", "")), ("H_MD5", d.get("md5", "")), ("H_SIZE", d.get("size", "")), ("H_ID", d.get("id", "")), ("H_SRV", srv),
                 ("H_NAME", urllib.parse.quote(d.get("name", ""))), ("H_KEYS", " ".join(sorted(d)))):
        f.write("%s=%s\n" % (k, shlex.quote(str(v))))
PY
. "$W/vars.sh"; rm -f "$W/up.json"
say "the host's answer (fields: $H_KEYS)"
say "link (the host's download page): $H_PAGE"
say "the host computed: $H_SIZE bytes, md5 $H_MD5"
if [ "$H_MD5" = "$md5" ] && [ "$H_SIZE" = "$size" ]; then say "what the host holds: the length and MD5 of the package"; held=1
else say "what the host holds is NOT the package (ours: $size bytes, md5 $md5)"; held=0; fi
say "the download page asked for with no account: $(curl -sS -L -o /dev/null --max-time 60 -w 'HTTP %{http_code}, %{size_download} bytes, %{content_type}' "$H_PAGE" 2>&1) (a page with a script; a program cannot press its button)"

say "--- 3. the whole file back from the host's storage server (the uploader's guest account), stopped once on purpose"
back="NOT TESTED"
if [ -n "$TOKEN" ] && [ -n "$H_SRV" ] && [ -n "$H_ID" ]; then
  URL="https://$H_SRV.gofile.io/download/web/$H_ID/$H_NAME"; B="$W/back.apk"; t0=$(date +%s)
  c1="$(curl -sS -L --max-time 25 -H "Cookie: accountToken=$TOKEN" -o "$B" -w '%{http_code}' "$URL" 2> /dev/null)"
  s1="$(stat -c %s "$B" 2> /dev/null || echo 0)"
  say "first request: HTTP $c1, cut after 25 s at $s1 bytes; first bytes: $(head -c 4 "$B" 2> /dev/null | od -An -c | tr -s ' ')"
  if [ "$c1" = 200 ] && [ "$s1" -gt 1000000 ] && [ "$s1" -lt "$size" ]; then
    n=0; codes=""
    while [ "$(stat -c %s "$B")" -lt "$size" ] && [ $(( $(date +%s) - t0 )) -lt 5400 ] && [ "$n" -lt 60 ]; do
      n=$((n + 1)); before="$(stat -c %s "$B")"
      c="$(curl -sS -L -C - --max-time 2700 -H "Cookie: accountToken=$TOKEN" -o "$B" -w '%{http_code}' "$URL" 2> /dev/null)"
      codes="$codes $c@$before"
      [ "$(stat -c %s "$B")" -gt "$before" ] || sleep 20
    done
    say "continued $n time(s) (HTTP code @ byte it went on from):$codes"
    say "downloaded back: $(stat -c %s "$B") bytes in $(( $(date +%s) - t0 )) s ($(( $(stat -c %s "$B") / ( $(date +%s) - t0 + 1 ) / 1000000 )) MB/s on this machine)"
    hb="$(sha256sum "$B" | cut -d' ' -f1)"
    if [ "$hb" = "$sha256" ]; then back="byte for byte the package (sha256 $hb), with a stop at $s1 bytes and the rest asked for from there"
    else back="NOT the package: $(stat -c %s "$B") bytes, sha256 $hb"; fi
  elif [ "$c1" = 200 ] && [ "$s1" = "$size" ]; then
    hb="$(sha256sum "$B" | cut -d' ' -f1)"; [ "$hb" = "$sha256" ] && back="byte for byte the package (sha256 $hb); it came whole before the planned stop" || back="NOT the package: sha256 $hb"
  else
    say "the storage server did not hand the file to a program: $(head -c 200 "$B" 2> /dev/null | tr -c '[:print:]' ' ')"
  fi
  rm -f "$B"
fi
say "download back: $back"

say "--- 4. as another visitor (a second guest account, https://gofile.io/api: POST /accounts): bytes 2,700,000,000 to 2,700,999,999"
other="NOT TESTED"
T2="$(curl -sS -X POST https://api.gofile.io/accounts -H 'Content-Type: application/json' -d '{}' --max-time 60 2> /dev/null | python3 -c 'import json, sys; print(json.load(sys.stdin)["data"]["token"])' 2> /dev/null)"
if [ -n "$T2" ] && [ -n "$H_SRV" ] && [ -n "$H_ID" ]; then
  echo "::add-mask::$T2"
  c="$(curl -sS -L --max-time 300 -r 2700000000-2700999999 -H "Cookie: accountToken=$T2" -o "$W/range.bin" -w '%{http_code}' "https://$H_SRV.gofile.io/download/web/$H_ID/$H_NAME" 2> /dev/null)"
  say "HTTP $c, $(stat -c %s "$W/range.bin" 2> /dev/null || echo 0) bytes"
  if [ "$c" = 206 ] && dd if="$APK" bs=1000000 skip=2700 count=1 2> /dev/null | cmp -s - "$W/range.bin"; then other="HTTP 206, the 1,000,000 bytes are the package's at that place"
  else other="NOT as expected (HTTP $c)"; fi
else say "no second guest account could be made"; fi
say "another visitor, a range beyond 2.7 GB: $other"
rm -f "$APK" "$W/range.bin"

if [ "$held" = 1 ]; then say "RESULT host: uploaded; link $H_PAGE; the host's own MD5 and length are the package's; whole download back: $back; another visitor's range: $other"; exit 0
else say "RESULT host: uploaded, but what the host holds is NOT the package"; exit 1; fi
