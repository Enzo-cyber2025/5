#!/usr/bin/env python3
"""Generate a low-poly car-like body as an STL (metres, Z-up, centred on the CG).

Used to exercise the CfdOF / OpenFOAM pipeline without needing a real BeamNG
vehicle.  The shape is a lofted body: a rear face, a rising cabin, a flat roof,
a raked windscreen, a long hood and a blunt nose.

Usage:
    python tools/make_test_vehicle_stl.py -o settings/fluiddyn/meshes/vehicle.stl
"""

import argparse
import math
import os

# (x, half width, z bottom, z top) sections from rear to front
SECTIONS = [
    (-2.20, 0.80, 0.30, 0.85),   # rear face
    (-1.60, 0.88, 0.22, 1.30),   # rear window base
    (-0.30, 0.88, 0.22, 1.42),   # roof
    ( 0.55, 0.88, 0.22, 1.02),   # windscreen base
    ( 1.40, 0.85, 0.25, 0.82),   # hood
    ( 2.20, 0.78, 0.32, 0.68),   # nose
]


def section_corners(sec):
    """Four corners of a cross-section: bottom-left, top-left, top-right, bottom-right."""
    x, w, z0, z1 = sec
    return [
        (x, -w, z0),
        (x, -w, z1),
        (x, w, z1),
        (x, w, z0),
    ]


def normal(a, b, c):
    ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
    vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
    nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    length = math.sqrt(nx * nx + ny * ny + nz * nz)
    if length < 1e-12:
        return (0.0, 0.0, 0.0)
    return (nx / length, ny / length, nz / length)


def build_triangles():
    tris = []
    rings = [section_corners(s) for s in SECTIONS]

    # side walls between consecutive sections (quad per corner pair)
    for i in range(len(rings) - 1):
        a, b = rings[i], rings[i + 1]
        for k in range(4):
            k2 = (k + 1) % 4
            p0, p1, p2, p3 = a[k], a[k2], b[k2], b[k]
            tris.append((p0, p1, p2))
            tris.append((p0, p2, p3))

    # end caps (fan)
    for ring, flip in ((rings[0], True), (rings[-1], False)):
        for k in range(1, 3):
            tri = (ring[0], ring[k], ring[k + 1])
            tris.append(tuple(reversed(tri)) if flip else tri)

    # centre on the mass-weighted centre of gravity (uniform density -> volume centroid)
    cx = sum(t[0][0] for t in tris) / (3 * len(tris))
    cy = sum(t[0][1] for t in tris) / (3 * len(tris))
    cz = sum(t[0][2] for t in tris) / (3 * len(tris))
    centred = [
        tuple((p[0] - cx, p[1] - cy, p[2] - cz) for p in tri) for tri in tris
    ]
    return centred


def write_stl(path, tris, solid="testvehicle"):
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    lines = ["solid {}".format(solid)]
    for a, b, c in tris:
        n = normal(a, b, c)
        lines.append("facet normal {:.6f} {:.6f} {:.6f}".format(*n))
        lines.append("  outer loop")
        for p in (a, b, c):
            lines.append("    vertex {:.6f} {:.6f} {:.6f}".format(*p))
        lines.append("  endloop")
        lines.append("endfacet")
    lines.append("endsolid {}".format(solid))
    with open(path, "w") as fh:
        fh.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", default="settings/fluiddyn/meshes/vehicle.stl")
    args = ap.parse_args()

    tris = build_triangles()
    xs = [p[0] for t in tris for p in t]
    ys = [p[1] for t in tris for p in t]
    zs = [p[2] for t in tris for p in t]

    write_stl(args.out, tris)
    print("triangles: {}".format(len(tris)))
    print("size (m): {:.2f} x {:.2f} x {:.2f}".format(
        max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs)))
    print("front projected area: {:.3f} m^2".format(
        (max(ys) - min(ys)) * (max(zs) - min(zs))))
    print("wrote {}".format(args.out))


if __name__ == "__main__":
    main()
