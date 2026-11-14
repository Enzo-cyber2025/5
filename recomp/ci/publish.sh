#!/usr/bin/env bash
# Commit a bounded report directory to the working branch. This repository is public:
# only text reports and screenshots are published, never binaries from the game.
set -euo pipefail
REPORT="$1"; MSG="$2"
BRANCH="${BRANCH:?}"
if find "$REPORT" -type f \( -iname '*.exe' -o -iname '*.dll' -o -iname '*.scs' -o -iname '*.zip' -o -iname '*.bin' -o -iname '*.so' -o -iname '*.o' \) | grep -q .; then
  echo "refusing to publish: binary payload in report"; exit 1
fi
if find "$REPORT" -type f -size +2048k | grep -q .; then
  echo "refusing to publish: file larger than 2 MiB"; find "$REPORT" -type f -size +2048k; exit 1
fi
git config user.name 'recomp CI'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
git add -f "$REPORT"
if git diff --cached --quiet; then echo "nothing to publish"; exit 0; fi
git commit -q -m "$MSG [skip ci]"
for attempt in 1 2 3 4 5; do
  if git pull -q --rebase origin "$BRANCH" && git push -q origin "HEAD:$BRANCH"; then exit 0; fi
  sleep $((attempt * 4))
done
exit 1
