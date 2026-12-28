#!/usr/bin/env python3
"""Print the facet count and bounding box of binary STL files."""
import glob
import os
import struct
import sys

for pattern in sys.argv[1:] or ["*.stl"]:
    for path in sorted(glob.glob(pattern)):
        try:
            with open(path, "rb") as fh:
                head = fh.read(84)
                if len(head) < 84:
                    print("%s: too short" % path)
                    continue
                count = struct.unpack("<I", head[80:84])[0]
                xs, ys, zs = [], [], []
                for _ in range(count):
                    data = fh.read(50)
                    if len(data) < 50:
                        break
                    vals = struct.unpack("<12f", data[:48])
                    for k in (3, 6, 9):
                        xs.append(vals[k])
                        ys.append(vals[k + 1])
                        zs.append(vals[k + 2])
        except Exception as exc:
            print("%s: %s" % (path, exc))
            continue
        if not xs:
            print("%s: no facets" % path)
            continue
        print("%s: %d facets, x %.1f..%.1f, y %.1f..%.1f, z %.1f..%.1f" % (
            os.path.basename(path), count,
            min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)))
