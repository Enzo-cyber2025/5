#!/usr/bin/env python3
"""Convert a BeamNG jbeam file into an STL mesh (metres, Z-up).

Useful when you want to validate a vehicle offline without launching the game.
The mod itself exports the same mesh at runtime
(``cfd.exportSTL`` in ``lua/vehicle/extensions/fluiddyn/cfd.lua``), so this tool
is mainly for batch work and for vehicles you cannot spawn.

The output uses the same frame as the mod: x = forward, y = right, z = up,
centred on the mass-weighted centre of gravity.

Usage
-----
    python tools/jbeam_to_stl.py path/to/vehicle.jbeam -o vehicle.stl
    python tools/jbeam_to_stl.py path/to/vehicle.jbeam --stats
"""

import argparse
import json
import math
import re
import sys


# --------------------------------------------------------------------------
# tolerant jbeam parsing (JSON with comments and trailing commas)
# --------------------------------------------------------------------------
def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def strip_trailing_commas(text):
    return re.sub(r",(\s*[}\]])", r"\1", text)


def load_jbeam(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    text = strip_trailing_commas(strip_comments(text))
    try:
        return json.loads(text)
    except json.JSONDecodeError as exc:
        raise SystemExit("Could not parse {}: {}".format(path, exc))


# --------------------------------------------------------------------------
# mesh construction
# --------------------------------------------------------------------------
def _as_records(section):
    """jbeam stores nodes/triangles either as an array of {id: ...} objects or
    as a dictionary keyed by id.  Normalise both to (id, record) pairs."""
    if isinstance(section, dict):
        return list(section.items())
    if isinstance(section, list):
        out = []
        for i, rec in enumerate(section):
            if isinstance(rec, dict) and "id" in rec:
                out.append((rec["id"], rec))
            else:
                out.append((i + 1, rec))
        return out
    return []


def build_mesh(data):
    nodes = _as_records(data.get("nodes") or [])
    triangles = _as_records(data.get("triangles") or [])

    # node id -> (x, y, z, mass)
    node_pos = {}
    for key, node in nodes:
        if not isinstance(node, dict):
            continue
        try:
            nid = int(key)
        except (TypeError, ValueError):
            continue
        x = float(node.get("x", 0.0))
        y = float(node.get("y", 0.0))
        z = float(node.get("z", 0.0))
        mass = float(node.get("nodeWeight", node.get("mass", 1.0)) or 1.0)
        node_pos[nid] = (x, y, z, mass)

    if len(node_pos) < 3:
        raise SystemExit("Not enough nodes in the jbeam")

    total_mass = sum(v[3] for v in node_pos.values()) or 1.0
    cg = (
        sum(v[0] * v[3] for v in node_pos.values()) / total_mass,
        sum(v[1] * v[3] for v in node_pos.values()) / total_mass,
        sum(v[2] * v[3] for v in node_pos.values()) / total_mass,
    )

    tris = []
    for _key, tri in triangles:
        if not isinstance(tri, dict):
            continue
        ids = (tri.get("node1"), tri.get("node2"), tri.get("node3"))
        if None in ids:
            continue
        try:
            ids = tuple(int(i) for i in ids)
        except (TypeError, ValueError):
            continue
        if not all(i in node_pos for i in ids):
            continue
        pts = [node_pos[i] for i in ids]
        # centre on the centre of gravity
        p = [(pt[0] - cg[0], pt[1] - cg[1], pt[2] - cg[2]) for pt in pts]
        ax, ay, az = p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]
        bx, by, bz = p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]
        nx, ny, nz = ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx
        length = math.sqrt(nx * nx + ny * ny + nz * nz)
        if length < 1e-12:
            continue
        nx, ny, nz = nx / length, ny / length, nz / length
        tris.append((nx, ny, nz, p[0], p[1], p[2]))

    if not tris:
        raise SystemExit("No usable triangles in the jbeam")

    return tris, cg


def write_stl(path, tris, solid="fluiddyn"):
    lines = ["solid {}".format(solid)]
    for nx, ny, nz, a, b, c in tris:
        lines.append("facet normal {:.6f} {:.6f} {:.6f}".format(nx, ny, nz))
        lines.append("  outer loop")
        for p in (a, b, c):
            lines.append("    vertex {:.6f} {:.6f} {:.6f}".format(p[0], p[1], p[2]))
        lines.append("  endloop")
        lines.append("endfacet")
    lines.append("endsolid {}".format(solid))
    with open(path, "w") as fh:
        fh.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("jbeam")
    ap.add_argument("-o", "--out", help="output STL (default: <jbeam>.stl)")
    ap.add_argument("--stats", action="store_true", help="print mesh statistics only")
    args = ap.parse_args()

    data = load_jbeam(args.jbeam)
    tris, cg = build_mesh(data)

    xs = [t[3 + i][j] for t in tris for i in range(3) for j in (0,)]
    ys = [t[3 + i][1] for t in tris for i in range(3)]
    zs = [t[3 + i][2] for t in tris for i in range(3)]
    size = (max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs))
    area = sum(
        0.5 * math.sqrt(
            (t[4][0] - t[3][0]) ** 2 + (t[4][1] - t[3][1]) ** 2 + (t[4][2] - t[3][2]) ** 2
        )
        for t in tris
    )

    print("nodes/triangles: {} triangles".format(len(tris)))
    print("size (m): {:.2f} x {:.2f} x {:.2f}".format(*size))
    print("centre of gravity: {:.3f} {:.3f} {:.3f}".format(*cg))
    print("front projected area (y-z): {:.3f} m^2".format(size[1] * size[2]))

    if args.stats:
        return

    out = args.out or (args.jbeam.rsplit(".", 1)[0] + ".stl")
    write_stl(out, tris)
    print("wrote {}".format(out))


if __name__ == "__main__":
    main()
