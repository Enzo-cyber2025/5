#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Exporta as pistas REAIS (pontos à mão em ../../js/data.js) para OBJ em centímetros,
prontos para importar na Unreal Engine 6 (asfalto, zebras e muros).

Uso:  python3 export_tracks.py
Saída: Import/tracks_obj/<id>_asphalt.obj|.mtl, <id>_kerbs.obj|.mtl, <id>_walls.obj|.mtl
       e Import/tracks.json (pontos p/ o SplineActor de C++ no editor UE).

Coordenadas do OBJ: (x, elevação, z) do jogo, x100 (cm). Ao importar no UE
(OBJ = Y-up), vira UE (X=x, Y=-z, Z=elevação) — o build_ue6_project.py usa
exatamente essa conversão nos pontos do spline, então malha e spline coincidem.
"""
import json, math, os, re

HERE = os.path.dirname(os.path.abspath(__file__))
DATA_JS = os.path.normpath(os.path.join(HERE, "..", "..", "js", "data.js"))
OUT_DIR = os.path.join(HERE, "tracks_obj")

def balanced(text, start):
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "[": depth += 1
        elif text[i] == "]":
            depth -= 1
            if depth == 0: return text[start:i+1]
    return "[]"

def parse_tracks():
    txt = open(DATA_JS, encoding="utf-8").read()
    tracks = []
    for block in txt.split("{ id:")[1:]:
        def f(pat, cast=str, default=""):
            m = re.search(pat, block); return cast(m.group(1)) if m else default
        pm = re.search(r"points:\s*\[", block)
        cm = re.search(r"corners:\s*\[", block)
        if not pm: continue
        pts = eval(balanced(block, pm.end() - 1))
        corners = []
        if cm:
            cblock = balanced(block, cm.end() - 1)
            for name, idx in re.findall(r"\{i:(\d+),name:'([^']+)'\}", cblock):
                corners.append({"i": int(name), "name": idx})
        tracks.append(dict(
            id=f(r"'([^']+)'"), name=f(r"name:'([^']+)'"), country=f(r"country:'([^']+)'"),
            lapKm=f(r"lapKm:'([^']+)'"), width=f(r"width:([\d.]+)", float, 13),
            points=[[float(p[0]), float(p[1]), float(p[2]) if len(p) > 2 else 0.0] for p in pts],
            corners=corners))
    return tracks

def sub(a, b): return [a[0]-b[0], a[1]-b[1], a[2]-b[2]]
def add(a, b): return [a[0]+b[0], a[1]+b[1], a[2]+b[2]]
def mul(a, s): return [a[0]*s, a[1]*s, a[2]*s]
def dist(a, b): return math.sqrt(sum((x-y)**2 for x, y in zip(a, b)))
def norm(a):
    d = math.sqrt(sum(x*x for x in a)) or 1.0
    return [x/d for x in a]

def cr_point(p0, p1, p2, p3, t):
    # Catmull-Rom centrípeto (mesmo regime do THREE.CatmullRomCurve3 'centripetal')
    def knot(a, b): return max(0.01, dist(a, b) ** 0.5)
    t0, t1 = 0.0, knot(p0, p1)
    t2, t3 = t1 + knot(p1, p2), t1 + knot(p1, p2) + knot(p2, p3)
    tt = t0 + (t3 - t0 + 1e-9) * 0  # placeholder (substituído abaixo)
    # avalia em u∈[0,1] mapeado para [t1,t2]
    u = t1 + t * (t2 - t1)
    def A(a, b, ta, tb):
        f = (u - ta) / max(1e-9, tb - ta)
        return [a[i] + (b[i] - a[i]) * f for i in range(3)]
    A1, A2, A3 = A(p0, p1, t0, t1), A(p1, p2, t1, t2), A(p2, p3, t2, t3)
    def B(a, b, ta, tb):
        f = (u - ta) / max(1e-9, tb - ta)
        return [a[i] + (b[i] - a[i]) * f for i in range(3)]
    B1, B2 = B(A1, A2, t0, t2), B(A2, A3, t1, t3)
    f = (u - t1) / max(1e-9, t2 - t1)
    return [B1[i] + (B2[i] - B1[i]) * f for i in range(3)]

def sample_track(points, step=5.0):
    samples = []
    n = len(points)
    for i in range(n):
        p0, p1, p2, p3 = points[i-1], points[i], points[(i+1) % n], points[(i+2) % n]
        segs = max(2, int(dist(p1, p2) / step))
        for s in range(segs):
            samples.append(cr_point(p0, p1, p2, p3, s / segs))
    # tangentes por diferença finita + esquerda do piloto (x,z) -> (tz,-tx)
    out = []
    arc = 0.0
    for i, p in enumerate(samples):
        q = samples[(i+1) % len(samples)]; r = samples[i-1]
        tan = norm(sub(q, r))
        left = [tan[1], -tan[0], 0.0]  # coords (x,z,elev): esquerda=(tz,-tx,0)
        if i: arc += dist(p, samples[i-1])
        out.append(dict(p=p, tan=tan, left=left, arc=arc))
    return out

def obj_vertex(p):
    # jogo (x,z,elev) -> OBJ (x, elev, z), em cm
    return f"v {p[0]*100:.1f} {p[2]*100:.1f} {p[1]*100:.1f}"

def write_obj(path, vertex_lines, face_groups, mtl_name, uv_lines=None):
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(f"mtllib {mtl_name}\n")
        fh.write("\n".join(vertex_lines) + "\n")
        if uv_lines:
            fh.write("\n".join(uv_lines) + "\n")
        for mat, faces in face_groups:
            fh.write(f"usemtl {mat}\n")
            for f in faces:
                if uv_lines:
                    toks = f.split()
                    f = "f " + " ".join(f"{tok}/{tok}" for tok in toks[1:])
                fh.write(f + "\n")

def ribbon_vertices(samples, offset, width, cols=(-1, -0.5, 0, 0.5, 1), crown=0.07, base=0.03):
    """Fita com 5 colunas e abaulamento central (coroa do asfalto, +7 cm no meio)."""
    verts = []
    for s in samples:
        c = add(s["p"], mul(s["left"], offset))
        for frac in cols:
            p = add(c, mul(s["left"], frac * width / 2))
            y = p[2] + base + crown * (1 - frac * frac)
            verts.append(obj_vertex([p[0], p[1], y]))
    return verts

def ribbon_uvs(samples, cols=(-1, -0.5, 0, 0.5, 1), v_scale=8.0):
    uvs = []
    for s in samples:
        for frac in cols:
            uvs.append(f"vt {(frac + 1) / 2:.3f} {s['arc'] / v_scale:.3f}")
    return uvs

def ribbon_faces(samples, cols=5, closed=True):
    faces = []
    n = len(samples)
    for i in range(n - 1):
        for c in range(cols - 1):
            a = i * cols + c + 1
            faces.append(f"f {a} {a+cols} {a+1}")
            faces.append(f"f {a+1} {a+cols} {a+cols+1}")
    for c in range(cols - 1):  # fecha a volta
        a = (n - 1) * cols + c + 1
        faces.append(f"f {a} {c+1} {a+1}")
        faces.append(f"f {a+1} {c+1} {c+2}")
    return faces

def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    tracks = parse_tracks()
    summary = []
    for tr in tracks:
        samples = sample_track(tr["points"], step=4.0)
        length = samples[-1]["arc"] + dist(samples[-1]["p"], samples[0]["p"])
        half = tr["width"] / 2
        # --- asfalto ---
        v = ribbon_vertices(samples, 0, tr["width"])
        write_obj(os.path.join(OUT_DIR, f"{tr['id']}_asphalt.obj"), v,
                  [("asphalt", ribbon_faces(samples))], f"{tr['id']}_asphalt.mtl",
                  uv_lines=ribbon_uvs(samples))
        open(os.path.join(OUT_DIR, f"{tr['id']}_asphalt.mtl"), "w").write(
            "newmtl asphalt\nKd 0.20 0.21 0.23\nd 1.0\nillum 1\n")
        # --- zebras (segmentos vermelho/branco por arco) ---
        kv, kuv, red, white = [], [], [], []
        for side_sign in (-1, 1):
            base = len(kv)
            for s in samples:
                for ui, off in enumerate((side_sign*half, side_sign*(half+1.05))):
                    p = add(s["p"], mul(s["left"], off))
                    kv.append(obj_vertex([p[0], p[1], p[2] + 0.045]))
                    kuv.append(f"vt {ui} {s['arc'] / 8.0:.3f}")
            n = len(samples)
            for i in range(n):
                j = (i+1) % n
                a, b, c, d = base+i*2+1, base+i*2+2, base+j*2+1, base+j*2+2
                seg = red if int(samples[i]["arc"] // 9) % 2 == 0 else white
                seg.append(f"f {a} {c} {b}"); seg.append(f"f {b} {c} {d}")
                seg.append(f"f {a} {b} {c}"); seg.append(f"f {b} {d} {c}")  # verso visível
        write_obj(os.path.join(OUT_DIR, f"{tr['id']}_kerbs.obj"), kv,
                  [("kerb_red", red), ("kerb_white", white)], f"{tr['id']}_kerbs.mtl", uv_lines=kuv)
        open(os.path.join(OUT_DIR, f"{tr['id']}_kerbs.mtl"), "w").write(
            "newmtl kerb_red\nKd 0.78 0.02 0.05\nd 1.0\nillum 1\n"
            "newmtl kerb_white\nKd 0.94 0.94 0.94\nd 1.0\nillum 1\n")
        # --- muros ---
        wv, wuv, wr, ww = [], [], [], []
        H = 0.95
        for side_sign in (-1, 1):
            base = len(wv)
            for s in samples:
                p = add(s["p"], mul(s["left"], side_sign*(half+2.4)))
                wv.append(obj_vertex([p[0], p[1], p[2]]))
                wv.append(obj_vertex([p[0], p[1], p[2] + H]))
                wuv.append(f"vt {s['arc'] / 14.0:.3f} 0")
                wuv.append(f"vt {s['arc'] / 14.0:.3f} 1")
            n = len(samples)
            for i in range(n):
                j = (i+1) % n
                a, b, c, d = base+i*2+1, base+i*2+2, base+j*2+1, base+j*2+2
                seg = wr if int(samples[i]["arc"] // 14) % 2 == 0 else ww
                seg.append(f"f {a} {c} {b}"); seg.append(f"f {b} {c} {d}")
                seg.append(f"f {a} {b} {c}"); seg.append(f"f {b} {d} {c}")
        write_obj(os.path.join(OUT_DIR, f"{tr['id']}_walls.obj"), wv,
                  [("wall_red", wr), ("wall_white", ww)], f"{tr['id']}_walls.mtl", uv_lines=wuv)
        open(os.path.join(OUT_DIR, f"{tr['id']}_walls.mtl"), "w").write(
            "newmtl wall_red\nKd 0.72 0.06 0.10\nd 1.0\nillum 1\n"
            "newmtl wall_white\nKd 0.88 0.88 0.88\nd 1.0\nillum 1\n")
        summary.append(dict(id=tr["id"], name=tr["name"], country=tr["country"], lapKm=tr["lapKm"],
                            width=tr["width"], lengthM=round(length), points=tr["points"], corners=tr["corners"]))
        print(f"{tr['id']}: {len(samples)} samples, {length:.0f} m")
    with open(os.path.join(HERE, "tracks.json"), "w", encoding="utf-8") as fh:
        json.dump(summary, fh, indent=1, ensure_ascii=False)
    print("tracks.json gravado com", len(summary), "pistas")

if __name__ == "__main__":
    main()
