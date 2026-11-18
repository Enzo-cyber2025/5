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
  git rebase --abort > /dev/null 2>&1 || true
  # The branch changed the same report meanwhile (a run that was cancelled publishes late), so this commit cannot be
  # moved on top of it. Build the commit directly on the branch as it is now: its tree, with this report directory
  # replaced by the one here. The checkout itself (HEAD, index, files) is left alone.
  if git fetch -q origin "$BRANCH"; then
    tip=$(git rev-parse FETCH_HEAD)
    idx=$(mktemp -u)
    if tree=$(GIT_INDEX_FILE="$idx" sh -c 'git read-tree "$1" && git rm -r -q -f --cached --ignore-unmatch -- "$2" > /dev/null && git add -f -- "$2" && git write-tree' sh "$tip" "$REPORT"); then
      rm -f "$idx"
      if [ "$tree" = "$(git rev-parse "$tip^{tree}")" ]; then echo "nothing to publish"; exit 0; fi
      commit=$(git commit-tree "$tree" -p "$tip" -m "$MSG [skip ci]")
      if git push -q origin "$commit:refs/heads/$BRANCH"; then echo "published on top of $tip (the report had changed there)"; exit 0; fi
    fi
    rm -f "$idx"
  fi
  sleep $((attempt * 4))
done
exit 1
