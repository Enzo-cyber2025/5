#!/usr/bin/env bash
# Byte for byte: are the game's data files inside the package the files of the publisher's installer?
#
#   data_proof.sh <package.apk> <folder with the files innoextract took out of the installer> <report folder> [installer facts]
#
# For each of the files:
#   1. the bytes are read OUT OF THE PACKAGE with Info-ZIP's unzip (a program that had no part in writing the
#      package), pieces of a large file one after the other, and compared with the extracted file by cmp, which
#      compares every byte and stops at the first one that differs;
#   2. SHA-256 of both sides, for the table (data-sha256.txt: anybody can repeat it on the official installer);
#   3. where innoextract can list them: the checksum that the installer itself carries for the file (the
#      publisher wrote it when the installer was made) against the same checksum of the bytes in the package.
# Only names, lengths and checksums are written. Exit 1 when a file is not identical.
set -uo pipefail
APK="$1"; DATA="$2"; OUT="$3"; FACTS="${4:-${RUNNER_TEMP:-/tmp}/installer-facts}"
mkdir -p "$OUT"; REP="$OUT/data-proof.txt"; : > "$REP"; : > "$OUT/data-sha256.txt"
say() { echo "$*" | tee -a "$REP"; }
from_package() {            # the bytes of one data file as they are inside the package, to stdout
  local rel="$1" p
  if unzip -Z1 "$APK" "assets/game/$rel" > /dev/null 2>&1; then unzip -p "$APK" "assets/game/$rel"
  else for p in $(unzip -Z1 "$APK" "assets/game/$rel.piece*" 2>/dev/null | sort); do unzip -p "$APK" "$p"; done; fi
}
say "package: $(stat -c %s "$APK") bytes, sha256 $(sha256sum "$APK" | cut -d' ' -f1)"
say "read out of the package by: $(unzip -v 2>/dev/null | head -1 | cut -c1-60); compared by: $(cmp --version | head -1)"
if [ -s "$FACTS/installer.txt" ]; then
  read -r isz isha < "$FACTS/installer.txt"
  say "installer on this machine (the file the publisher's server gives: EuroTruckSimulator2_1_40_4_8_setup.zip): $isz bytes, sha256 $isha"
fi
[ -s "$FACTS/innoextract-version.txt" ] && say "files taken out of the installer by: $(cat "$FACTS/innoextract-version.txt")"
[ -s "$FACTS/extract-base.txt" ] && say "innoextract on base.scs (it checks each file against the installer's checksum while writing it): $(cat "$FACTS/extract-base.txt")"
LIST="$FACTS/installer-list.txt"
n=0; same=0; bytes=0; inst_ok=0; inst_seen=0; bad=0
say ""
say "file | bytes | byte for byte (cmp) | SHA-256 of the bytes inside the package | checksum in the installer"
while IFS= read -r rel; do
  n=$((n + 1)); src="$DATA/$rel"; size=$(stat -c %s "$src")
  pieces=$(unzip -Z1 "$APK" "assets/game/$rel.piece*" 2>/dev/null | wc -l)
  if from_package "$rel" | cmp -s - "$src"; then verdict="identical"; same=$((same + 1)); bytes=$((bytes + size)); else verdict="DIFFERENT"; bad=1; fi
  h_pkg=$(from_package "$rel" | sha256sum | cut -d' ' -f1); h_src=$(sha256sum "$src" | cut -d' ' -f1)
  [ "$h_pkg" = "$h_src" ] || { verdict="DIFFERENT"; bad=1; }
  echo "$h_pkg  $size  $rel" >> "$OUT/data-sha256.txt"
  inst="not listed"
  if [ -s "$LIST" ]; then
    # a line of the list names the file ("app\\base.scs" or app/base.scs), its size and "<kind> <hex digits>"
    read -r kind want < <(python3 - "$LIST" "$rel" <<'PY'
import re, sys
rel = sys.argv[2].lower()
for line in open(sys.argv[1], errors="replace"):
    low = line.lower().replace("\\", "/")
    names = re.findall(r'"([^"]+)"', low) or [low.strip().split(" ")[-1]]
    if not any(n == rel or n.endswith("/" + rel) for n in names): continue
    m = re.search(r'(sha-?1|sha-?256|md5|crc32|adler32)[ :=]+(?:0x)?([0-9a-f]{8,64})', low)
    if m: print(m.group(1).replace("-", ""), m.group(2)); break
PY
)
    tool=""
    case "$kind" in sha1) tool=sha1sum ;; sha256) tool=sha256sum ;; md5) tool=md5sum ;; crc32) tool=python ;; esac
    if [ -n "$tool" ] && [ -n "$want" ]; then
      inst_seen=$((inst_seen + 1))
      if [ "$kind" = crc32 ]; then got=$(from_package "$rel" | python3 -c "
import sys, zlib
c = 0
while True:
    b = sys.stdin.buffer.read(1 << 22)
    if not b: break
    c = zlib.crc32(b, c)
print('%08x' % c)"); else got=$(from_package "$rel" | $tool | cut -d' ' -f1); fi
      if [ "$got" = "$want" ]; then inst="$kind $want: the bytes in the package give the same"; inst_ok=$((inst_ok + 1)); else inst="$kind $want: the bytes in the package give $got: DIFFERENT"; fi   # reported, not fatal: cmp above is what decides
    elif [ -n "$kind" ]; then inst="$kind $want (a kind this script does not compute)"; fi
  fi
  say "$rel | $size$([ "$pieces" -gt 0 ] && echo " (in $pieces pieces)") | $verdict | $h_pkg | $inst"
done < <(cd "$DATA" && find . -type f | sed 's|^\./||' | LC_ALL=C sort)
say ""
in_pkg=$(unzip -Z1 "$APK" 'assets/game/*' 2>/dev/null | sed 's|^assets/game/||; s|\.piece[0-9]*$||' | sort -u | wc -l)
say "data files inside the package: $in_pkg; data files from the installer: $n"
[ "$in_pkg" = "$n" ] || bad=1
if [ -s "$LIST" ]; then
  say "files the installer holds in all: $(grep -ciE 'sha-?1|md5|crc32|adler32' "$LIST") (the ones not in the package are the Windows programs and libraries)"
  # the installer's own list (names, sizes and checksums; no content), as innoextract prints it
  head -c 20000 "$LIST" | cut -c1-300 > "$OUT/installer-checksums.txt"
fi
say "RESULT byte for byte: $same of $n files identical, $bytes bytes compared one by one, 0 skipped"
say "RESULT installer checksums: $inst_ok of $inst_seen files give the checksum the installer carries for them$([ "$inst_seen" = 0 ] && echo " (the list was not available)")"
exit "$bad"
