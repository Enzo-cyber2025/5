#!/usr/bin/env python3
"""Print the byte offset of the squashfs payload inside an AppImage."""
import sys

path = sys.argv[1]
with open(path, "rb") as fh:
    data = fh.read()
for magic in (b"hsqs", b"sqsh"):
    idx = data.find(magic)
    if idx >= 0:
        print(idx)
        break
else:
    print(0)
