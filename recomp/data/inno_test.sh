#!/usr/bin/env bash
# Tests the extractor that goes into the Android app (recomp/data/inno_data.c):
#   1. on a small stand-in with the installer's structure, including "stop and go on later";
#   2. on the real thing: the installer is read from the publisher's own server while it is
#      unpacked (nothing but the game files is stored), and the result is compared with what
#      innoextract 1.9 produced from the same installer (SHA-256 measured in run 44163932208).
set -uo pipefail
OUT="$1"; mkdir -p "$OUT"; R="$OUT/extractor.txt"; : > "$R"
HERE="$(cd "$(dirname "$0")" && pwd)"
T="${RUNNER_TEMP:-/tmp}/inno-test"; rm -rf "$T"; mkdir -p "$T"
say() { echo "$*" | tee -a "$R"; }
URL="https://download.eurotrucksimulator2.com/EuroTruckSimulator2_1_40_4_8_setup.zip"
cc -O2 -Wall -Wno-unused-function -o "$T/inno_cli" "$HERE/inno_cli.c" "$HERE/inno_data.c" 2>&1 | tee -a "$R"
[ -x "$T/inno_cli" ] || { say "build failed"; exit 1; }
fails=0

say "== stand-in"
python3 "$HERE/make_fake.py" "$T/fk" | tee -a "$R"
"$T/inno_cli" "$T/fk/fake.zip" "$T/fk/got" "$T/fk/layout.txt" 2> /dev/null | tee -a "$R"
same=0; n=0; for f in "$T"/fk/expect/*; do n=$((n + 1)); cmp -s "$f" "$T/fk/got/$(basename "$f")" && same=$((same + 1)); done
say "in one go: $same of $n files identical"; [ "$same" = "$n" ] || fails=$((fails + 1))
for stop in 700000 1300000 1900000; do INNO_SAVE_EVERY=300000 INNO_STOP_AT=$stop "$T/inno_cli" "$T/fk/fake.zip" "$T/fk/g2" "$T/fk/layout.txt" > /dev/null 2>&1; done
INNO_SAVE_EVERY=300000 "$T/inno_cli" "$T/fk/fake.zip" "$T/fk/g2" "$T/fk/layout.txt" 2> /dev/null | tee -a "$R"
same=0; for f in "$T"/fk/expect/*; do cmp -s "$f" "$T/fk/g2/$(basename "$f")" && same=$((same + 1)); done
say "stopped three times and resumed: $same of $n files identical"; [ "$same" = "$n" ] || fails=$((fails + 1))
python3 -c "
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); d[1000000] ^= 1; open(sys.argv[2], 'wb').write(d)" "$T/fk/fake.zip" "$T/fk/bad.zip"
"$T/inno_cli" "$T/fk/bad.zip" "$T/fk/g3" "$T/fk/layout.txt" 2> /dev/null | tee -a "$R"
[ -f "$T/fk/g3/d_big.scs" ] && { say "a damaged installer was accepted"; fails=$((fails + 1)); } || say "one flipped bit: the damaged file is refused"

say "== the publisher's server"
say "link: $URL"
say "answer: $(curl -sI --max-time 40 "$URL" | tr -d '\r' | grep -iE '^(HTTP/|content-length|accept-ranges|last-modified):' | tr '\n' ';')"
ok=0
for k in 75:6964736b6133321a0055157d7a6c621a1ce82c64e0195d0026968e700017f7ec 2098550166:6964736b6133321a00752b7de9580df4b7768e027f24e4962338c1baac57d782 4198550241:6964736b6133321a96f34069f59da0063dac55aa92581bef8e60fb8e2e46da7a; do
  off=${k%%:*}
  [ "$(curl -s --max-time 40 -r "$off-$((off + 31))" "$URL" | head -c 32 | xxd -p -c 64)" = "${k##*:}" ] && ok=$((ok + 1))
done
say "bytes known from the installer in the CI cache, asked for by position: $ok of 3 match"
[ "$ok" = 3 ] || { say "the link does not serve the same installer"; echo "failures: $((fails + 1))" | tee -a "$R"; exit 1; }

say "== the real installer, unpacked while it downloads"
df -BM --output=avail "$T" | tail -1 | sed 's/^/free space before: /' | tee -a "$R"
# first stop in the middle of the big file, as when the app is closed, then go on
INNO_STOP_AT=2500000000 "$T/inno_cli" "$URL" "$T/game" 2> "$T/p1.log" | tee -a "$R"
ls -la "$T/game" | awk 'NR > 1 && $9 !~ /^\.+$/ {print "  " $9 ": " $5 " bytes"}' | tee -a "$R"
"$T/inno_cli" "$URL" "$T/game" 2> "$T/p2.log" | tee -a "$R"
tail -2 "$T/p2.log" | tee -a "$R"
want_base=f0e0f89490acc6699500755875b38062c2d1da6c24faf600485142470810f774
want_def=15ad4f1b00ca5ecb260d05677e4391cbe5c0690d8d320961b4d63f85e219aa5d
want_core=a24b7a1048364535992e1a6687379caeed976a0afc43f5ebdace004e9e38588c
for f in base_cfg core def locale effect base; do
  p="$T/game/$f.scs"
  [ -f "$p" ] || { say "$f.scs: missing"; fails=$((fails + 1)); continue; }
  h=$(sha256sum "$p" | cut -d' ' -f1); w=$(eval echo "\${want_$f:-}")
  if [ -z "$w" ]; then say "$f.scs: $(stat -c %s "$p") bytes, sha256 $h (the installer's own SHA-1 matched)"
  elif [ "$h" = "$w" ]; then say "$f.scs: $(stat -c %s "$p") bytes, sha256 $h = innoextract's, bit for bit"
  else say "$f.scs: $(stat -c %s "$p") bytes, sha256 $h DIFFERENT from innoextract's $w"; fails=$((fails + 1)); fi
done
say "left in the folder besides the game files: $(ls "$T/game" | grep -vE '\.scs(\.ok)?$' | tr '\n' ' ')"
say "failures: $fails"
rm -rf "$T"
[ "$fails" = 0 ]
