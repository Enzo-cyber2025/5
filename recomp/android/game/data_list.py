#!/usr/bin/env python3
"""data_list.txt -> data_list.h: the pieces of the game's data files the app fetches by itself (fetch_files.c).
Lines of the list: <sha256> <bytes> <name of the piece in the release> <data file it belongs to>; the list is written by
ci/release_data.sh from the files it put into the release (ci-results/recomp/release-data/data-list.txt)."""
import re, sys
rows = []
for line in open(sys.argv[1]):
    line = line.strip()
    if not line or line.startswith("#"):
        continue
    sha, size, asset, name = line.split()
    assert re.fullmatch(r"[0-9a-f]{64}", sha) and re.fullmatch(r"[A-Za-z0-9._-]+", asset) and re.fullmatch(r"[A-Za-z0-9._-]+", name), line
    rows.append((name, asset, int(size), sha))
assert rows and any(r[0] == "base.scs" for r in rows), "no base.scs in the list"
with open(sys.argv[2], "w") as f:
    f.write("/* made by data_list.py from data_list.txt */\nstatic const FetchPiece g_data_list[] = {\n")
    for name, asset, size, sha in rows:
        f.write('  {"%s", "%s", %dull, "%s"},\n' % (name, asset, size, sha))
    f.write("};\n#define G_DATA_LIST_N %d\n" % len(rows))
print("data the app fetches by itself: %d pieces, %d files, %d bytes" % (len(rows), len(set(r[0] for r in rows)), sum(r[2] for r in rows)))
