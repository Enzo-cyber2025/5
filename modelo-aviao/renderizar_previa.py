#!/usr/bin/env python3
"""Renderiza previews PNG do OBJ (sem dependencias externas).

Uso:
  python3 renderizar_previa.py [arquivo.png] [vx vy vz] [--hide Nome_Objeto ...]
Ex.:
  python3 renderizar_previa.py previa_corte.png --hide Fuselagem_Madeira
"""

import math
import os
import struct
import sys
import zlib

DIR = os.path.dirname(os.path.abspath(__file__))
OBJ = os.path.join(DIR, "aviao_madeira_plastico.obj")
PNG = os.path.join(DIR, "previa.png")
OLHAR = (1.25, -1.45, 0.78)

args = sys.argv[1:]
ocultos = set()
pos = []
i = 0
while i < len(args):
    if args[i] == "--hide" and i + 1 < len(args):
        ocultos.add(args[i + 1])
        i += 2
    else:
        pos.append(args[i])
        i += 1
if pos:
    PNG = pos[0]
if len(pos) >= 4:
    OLHAR = tuple(float(v) for v in pos[1:4])

CORES = {
    "Madeira_Clara": (194, 138, 79),
    "Madeira_Escura": (115, 69, 33),
    "Plastico_Azul": (26, 102, 199),
    "Plastico_Preto": (30, 31, 36),
    "Plastico_Cinza": (135, 140, 150),
    "Plastico_Vermelho": (205, 45, 35),
    "Plastico_Transparente": (150, 210, 235),
}
ALFA = {"Plastico_Transparente": 0.42}


def ler_obj(caminho):
    verts, nrms, tris = [], [], []
    obj_atual, mat_atual = "", "Madeira_Clara"
    with open(caminho, encoding="utf-8") as f:
        for linha in f:
            p = linha.split()
            if not p:
                continue
            if p[0] == "o":
                obj_atual = p[1]
            elif p[0] == "usemtl":
                mat_atual = p[1]
            elif p[0] == "v":
                verts.append(tuple(float(x) for x in p[1:4]))
            elif p[0] == "vn":
                nrms.append(tuple(float(x) for x in p[1:4]))
            elif p[0] == "f" and obj_atual not in ocultos:
                ids = [int(item.split("/")[0]) - 1 for item in p[1:]]
                nis = [int(item.split("/")[2]) - 1 for item in p[1:]]
                for k in range(1, len(ids) - 1):
                    tris.append(((ids[0], ids[k], ids[k + 1]),
                                 (nis[0], nis[k], nis[k + 1]),
                                 mat_atual, mat_atual in ALFA))
    return verts, nrms, tris


def norm(a):
    l = math.sqrt(sum(c * c for c in a))
    return tuple(c / l for c in a) if l > 1e-12 else (0.0, 0.0, 1.0)


def prod(a, b):
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def soma(a, b, f=1.0):
    return tuple(a[i] + f * b[i] for i in range(3))


def escrever_png(caminho, w, h, rgb):
    linhas = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(tipo, dados):
        return (struct.pack(">I", len(dados)) + tipo + dados
                + struct.pack(">I", zlib.crc32(tipo + dados) & 0xffffffff))
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(linhas, 6))
           + chunk(b"IEND", b""))
    with open(caminho, "wb") as f:
        f.write(png)


def main():
    W, H = 1000, 720
    verts, nrms, tris = ler_obj(OBJ)
    centro = (0.0, 0.0, 100.0)
    olhar_de = norm(OLHAR)
    direita = norm(prod((0.0, 0.0, 1.0), olhar_de))
    cima = norm(prod(olhar_de, direita))
    luz = norm((0.7, -0.8, 1.1))

    def bruto(p):
        r = soma(p, centro, -1.0)
        return (sum(r[i] * direita[i] for i in range(3)),
                -sum(r[i] * cima[i] for i in range(3)),
                sum(r[i] * olhar_de[i] for i in range(3)))

    br = [bruto(v) for v in verts]
    minx, maxx = min(q[0] for q in br), max(q[0] for q in br)
    miny, maxy = min(q[1] for q in br), max(q[1] for q in br)
    escala = min(0.84 * W / (maxx - minx), 0.80 * H / (maxy - miny))
    offx = W / 2 - escala * (minx + maxx) / 2
    offy = H / 2 - escala * (miny + maxy) / 2
    pv = [(offx + escala * q[0], offy + escala * q[1], q[2]) for q in br]
    fundo = (246, 244, 239)
    buf = bytearray(bytes(fundo) * (W * H))
    zbuf = [-1e9] * (W * H)

    def rasterizar(tri, ns, cor, alfa):
        (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = (pv[i] for i in tri)
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-9:
            return
        n = norm(tuple(sum(nrms[j][c] for j in ns) / 3.0 for c in range(3)))
        if sum(n[i] * olhar_de[i] for i in range(3)) < 0:
            n = tuple(-c for c in n)
        dif = max(0.0, sum(n[i] * luz[i] for i in range(3)))
        brilho = 0.34 + 0.66 * dif
        spec = max(0.0, sum(n[i] * norm(soma(luz, olhar_de))[i] for i in range(3))) ** 24
        cor_lit = tuple(min(255, int(c * brilho + 70 * spec)) for c in cor)

        xmin, xmax = max(0, int(min(x0, x1, x2))), min(W - 1, int(max(x0, x1, x2)) + 1)
        ymin, ymax = max(0, int(min(y0, y1, y2))), min(H - 1, int(max(y0, y1, y2)) + 1)
        inv = 1.0 / area
        for py in range(ymin, ymax + 1):
            for px in range(xmin, xmax + 1):
                cx, cy = px + 0.5, py + 0.5
                w0 = ((x1 - cx) * (y2 - cy) - (x2 - cx) * (y1 - cy)) * inv
                w1 = ((x2 - cx) * (y0 - cy) - (x0 - cx) * (y2 - cy)) * inv
                w2 = 1.0 - w0 - w1
                if w0 < -1e-6 or w1 < -1e-6 or w2 < -1e-6:
                    continue
                z = w0 * z0 + w1 * z1 + w2 * z2
                k = py * W + px
                if z <= zbuf[k]:
                    continue
                if alfa < 1.0:
                    for c in range(3):
                        buf[3 * k + c] = int(buf[3 * k + c] * (1 - alfa) + cor_lit[c] * alfa)
                else:
                    zbuf[k] = z
                    buf[3 * k:3 * k + 3] = bytes(cor_lit)

    opacos = [t for t in tris if not t[3]]
    transparentes = [t for t in tris if t[3]]
    for tri, ns, mat, _ in opacos:
        rasterizar(tri, ns, CORES[mat], 1.0)
    transparentes.sort(key=lambda t: sum(pv[i][2] for i in t[0]) / 3.0)
    for tri, ns, mat, _ in transparentes:
        rasterizar(tri, ns, CORES[mat], ALFA[mat])

    escrever_png(PNG, W, H, buf)
    print("Previa salva em", PNG)


if __name__ == "__main__":
    main()
