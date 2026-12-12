#!/usr/bin/env bash
# Where can a phone fetch the official demo installer from, with nothing but HTTPS?
# Tries the known public places and checks every candidate against bytes we know from the
# installer kept in the CI cache (the first 32 bytes of each slice). Prints hosts and path
# shapes only.
set -uo pipefail
OUT="$1"; mkdir -p "$OUT"; R="$OUT/urls.txt"; : > "$R"
T="$(mktemp -d)"
say() { echo "$*" | tee -a "$R"; }
UA_PC="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
UA_AN="Mozilla/5.0 (Linux; Android 14; SM-S911B) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
shape() { sed -E 's#(https?://[^/]+)(/[^?"]*)(\?[^"]*)?#\1\2\3#; s#[0-9a-zA-Z_-]{28,}#<token>#g' | cut -c1-220; }
# known bytes: offset in the zip, 32 bytes as hex
KNOWN="75:6964736b6133321a0055157d7a6c621a1ce82c64e0195d0026968e700017f7ec 2098550166:6964736b6133321a00752b7de9580df4b7768e027f24e4962338c1baac57d782 4198550241:6964736b6133321a96f34069f59da0063dac55aa92581bef8e60fb8e2e46da7a"
check() {   # url, user agent, referer -> prints how the candidate behaves
  local url="$1" ua="$2" ref="${3:-}" ok=0 n=0
  local head; head=$(curl -s -A "$ua" ${ref:+-e "$ref"} --max-time 40 -r 0-3 -L -D - -o "$T/c.bin" "$url" | tr -d '\r' | grep -iE '^(HTTP/|content-range|content-length|accept-ranges|content-type|server):' | tail -6 | tr '\n' ';')
  say "    answer: $(echo "$head" | cut -c1-300) first bytes $(head -c 4 "$T/c.bin" | xxd -p)"
  for k in $KNOWN; do
    local off=${k%%:*} want=${k##*:}
    local got; got=$(curl -s -A "$ua" ${ref:+-e "$ref"} --max-time 40 -r "$off-$((off + 31))" -L "$url" | head -c 32 | xxd -p -c 64)
    n=$((n + 1)); [ "$got" = "$want" ] && ok=$((ok + 1))
  done
  say "    known bytes found at the known places: $ok of $n"
  [ "$ok" = "$n" ]
}

say "== TechSpot page"
for ua in "$UA_PC" "$UA_AN" "curl/8.5.0"; do
  code=$(curl -sL --compressed -A "$ua" --max-time 60 -H "Accept: text/html,application/xhtml+xml" -H "Accept-Language: en-US,en;q=0.9" -o "$T/p.html" -w '%{http_code}' "https://www.techspot.com/downloads/5653-euro-truck-simulator-2-demo.html")
  say "agent '${ua:0:28}...': status $code, $(stat -c %s "$T/p.html") bytes, title '$(grep -oiE '<title>[^<]*' "$T/p.html" | head -1 | cut -c8-90)', downloadnow links $(grep -c 'downloadnow' "$T/p.html"), challenge words $(grep -ciE 'just a moment|cf-chl|captcha|access denied' "$T/p.html")"
  grep -oE "(https?:)?//?[^\"'<> ]*downloadnow[^\"'<> ]*" "$T/p.html" | sort -u | head -6 | shape | sed 's/^/    link: /' | tee -a "$R"
  if grep -q 'downloadnow' "$T/p.html"; then cp "$T/p.html" "$T/ts.html"; TSUA="$ua"; fi
done
if [ -f "$T/ts.html" ]; then
  ref="https://www.techspot.com/downloads/5653-euro-truck-simulator-2-demo.html"
  for l in $(grep -oE "(https?://www\.techspot\.com)?/downloads/downloadnow/5653/[^\"'<> ]*" "$T/ts.html" | sort -u | head -4); do
    case "$l" in /*) l="https://www.techspot.com$l" ;; esac; l=${l//&amp;/&}
    curl -sL --compressed -A "$TSUA" -e "$ref" --max-time 60 -o "$T/s.html" "$l"
    say "  step page $(echo "$l" | shape): $(stat -c %s "$T/s.html") bytes, first bytes $(head -c 2 "$T/s.html" | xxd -p)"
    for f in $(grep -aoE "https?://[^\"'<> ]*(downloadnowfile|\.zip|\.exe)[^\"'<> ]*" "$T/s.html" | sort -u | head -5); do
      f=${f//&amp;/&}
      say "  file link $(echo "$f" | shape)"
      curl -s -A "$TSUA" -e "$l" --max-time 40 -r 0-3 -o /dev/null -w '%{url_effective}\n' -L "$f" | shape | sed 's/^/    ends at: /' | tee -a "$R"
      check "$f" "$TSUA" "$l" && say "    => this is the installer, with byte ranges"
      say "    without the referring page:"; check "$f" "curl/8.5.0" "" && say "    => works as a bare link"
    done
  done
fi

say "== the Internet Archive"
for q in 'euro_truck_simulator_2_1.40.4.8' 'scs_esd' 'euro truck simulator 2 1.40' 'title:(euro truck simulator 2) AND mediatype:software'; do
  curl -s --max-time 60 -G "https://archive.org/advancedsearch.php" --data-urlencode "q=$q" --data-urlencode 'fl[]=identifier' --data-urlencode 'rows=40' --data-urlencode 'output=json' -o "$T/ia.json"
  ids=$(python3 -c 'import json,sys
try: print(" ".join(d["identifier"] for d in json.load(open(sys.argv[1]))["response"]["docs"]))
except Exception as e: print("")' "$T/ia.json")
  say "search '$q': $(echo $ids | wc -w) items"
  for id in $ids; do
    grep -qx "$id" "$T/seen.txt" 2>/dev/null && continue; echo "$id" >> "$T/seen.txt"
    curl -s --max-time 40 "https://archive.org/metadata/$id" -o "$T/m.json"
    python3 - "$T/m.json" "$id" > "$T/m.txt" <<'PY'
import json, sys
try: m = json.load(open(sys.argv[1]))
except Exception as e:
    print("  item %s: metadata not readable" % sys.argv[2]); sys.exit(0)
big = [(int(f.get("size", 0) or 0), f.get("name", "")) for f in m.get("files", [])]
big.sort(reverse=True)
print("  item %s ('%s'): %d files, largest: %s" % (sys.argv[2], str(m.get("metadata", {}).get("title", ""))[:60], len(big), "; ".join("%s = %d" % (n[:70], s) for s, n in big[:4])))
for s, n in big:
    if s == 5965775665 or "1.40.4.8" in n:
        print("CAND https://archive.org/download/%s/%s" % (sys.argv[2], n.replace(" ", "%20")))
PY
    grep -v '^CAND ' "$T/m.txt" | tee -a "$R"
    grep '^CAND ' "$T/m.txt" | cut -d' ' -f2- | while read -r u; do say "  candidate $u"; check "$u" "curl/8.5.0" "" && say "    => this is the installer, with byte ranges, as a bare link"; done
  done
done

say "== the publisher"
curl -sL --compressed -A "$UA_PC" --max-time 40 -o "$T/o.html" "https://eurotrucksimulator2.com/download.php"
grep -aoE "https?://download\.eurotrucksimulator2\.com/[^\"'<> ]*" "$T/o.html" | sort -u | grep -v torrent | tee "$T/pub.txt" | sed 's/^/  on the download page: /' | tee -a "$R"
while read -r u; do
  say "  $(basename "$u"): $(curl -sI -A "$UA_PC" --max-time 30 "$u" | tr -d '\r' | grep -iE '^(HTTP/|content-length|accept-ranges|last-modified):' | tr '\n' ';')"
done < "$T/pub.txt"
base="https://download.eurotrucksimulator2.com"
for n in euro_truck_simulator_2_1.40.4.8_scs_esd.zip euro_truck_simulator_2_1.40.4.8_scs_esd.exe euro_truck_simulator_2_1_40_4_8_scs_esd.zip euro_truck_simulator_2_1_40_4_8.zip euro_truck_simulator_2_1_40_4_8s.zip euro_truck_simulator_2_1_40_4_8s_esd.zip ets2_1_40_4_8.zip euro_truck_simulator_2_1.40.4.8.zip euro_truck_simulator_2_1.40.4.8s.zip; do
  say "  guess $n: $(curl -sI -A "$UA_PC" --max-time 30 "$base/$n" | tr -d '\r' | grep -iE '^(HTTP/|content-length):' | tr '\n' ';')"
  curl -sI -A "$UA_PC" --max-time 30 "$base/$n" | grep -q '^HTTP/[0-9.]* 200' && { check "$base/$n" "curl/8.5.0" "" && say "    => this is the installer, with byte ranges, as a bare link"; }
done
rm -rf "$T"
