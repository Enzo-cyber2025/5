#!/usr/bin/env python3
"""Gera um modelo 3D (.obj + .mtl) de uma aeronave em madeira e plastico.

Escala real (milimetros):
  comprimento (X) = 4000 mm (4 m)
  envergadura (Y) = 10000 mm (10 m)
  altura      (Z) = 1000 mm (1 m)

Inclui:
  - Exterior: fuselagem oca com abertura de cabine, asa, empenagem, carenagem,
    cone do nariz, helice, cabine transparente e trem de pouso;
  - Interior (sem figura de piloto): piso, banco, painel com instrumentos,
    manche, pedais, parede de fogo, tanque e bateria;
  - Mecanismos: bloco de motor com aletas, virabrequim, servos, pushrods,
    superficies de controle (ailerons, profundor, leme) e dobradicas;
  - Redundancia: duas longarinas por asa, nervuras, costelas e longarinas na
    fuselagem, tirantes externos duplos, trem de pouso em V, dupla fixacao das
    asas, patim de cauda e pinos duplos de retencao da helice.

Coordenadas (mm, compativel com FreeCAD):
  +X = nariz / frente, -X = cauda, +/-Y = envergadura, +Z = cima.
Cada peca fisica e exportada como objeto "o" separado.
"""

import math
import os
from collections import defaultdict

OUT_DIR = os.path.dirname(os.path.abspath(__file__))
OBJ_PATH = os.path.join(OUT_DIR, "aviao_madeira_plastico.obj")
MTL_PATH = os.path.join(OUT_DIR, "aviao_madeira_plastico.mtl")

# Dimensoes-alvo do envelope (mm)
ALVO_X, ALVO_Y, ALVO_Z = 4000.0, 10000.0, 1000.0


# ---------------------------------------------------------------------------
# Construcao e validacao de malhas
# ---------------------------------------------------------------------------

class Malha:
    def __init__(self, nome, material):
        self.nome = nome
        self.material = material
        self.verts = []   # (x, y, z)
        self.faces = []   # tuplas de indices (0-based)

    def v(self, x, y, z):
        self.verts.append((float(x), float(y), float(z)))
        return len(self.verts) - 1

    def f(self, *idx):
        self.faces.append(tuple(idx))

    def juntar(self, outra):
        off = len(self.verts)
        self.verts.extend(outra.verts)
        self.faces.extend(tuple(i + off for i in f) for f in outra.faces)

    def loft(self, aneis, fechar_inicio=True, fechar_fim=True, ciclico=False):
        n = len(aneis)
        m = len(aneis[0])
        pares = [(i, i + 1) for i in range(n - 1)]
        if ciclico:
            pares.append((n - 1, 0))
        for i, j in pares:
            a, b = aneis[i], aneis[j]
            for k in range(m):
                k2 = (k + 1) % m
                self.f(a[k], a[k2], b[k2], b[k])
        if not ciclico:
            if fechar_inicio:
                c = self.centro(aneis[0])
                a = aneis[0]
                for k in range(m):
                    self.f(c, a[(k + 1) % m], a[k])
            if fechar_fim:
                c = self.centro(aneis[-1])
                a = aneis[-1]
                for k in range(m):
                    self.f(c, a[k], a[(k + 1) % m])

    def centro(self, anel):
        s = [0.0, 0.0, 0.0]
        for i in anel:
            for c in range(3):
                s[c] += self.verts[i][c]
        return self.v(s[0] / len(anel), s[1] / len(anel), s[2] / len(anel))

    def volume_signed(self):
        vol = 0.0
        for face in self.faces:
            p0 = self.verts[face[0]]
            for k in range(1, len(face) - 1):
                p1 = self.verts[face[k]]
                p2 = self.verts[face[k + 1]]
                cx = p1[1] * p2[2] - p1[2] * p2[1]
                cy = p1[2] * p2[0] - p1[0] * p2[2]
                cz = p1[0] * p2[1] - p1[1] * p2[0]
                vol += (p0[0] * cx + p0[1] * cy + p0[2] * cz) / 6.0
        return vol

    def compactar(self):
        usados = sorted({i for f in self.faces for i in f})
        remapa = {antigo: novo for novo, antigo in enumerate(usados)}
        self.verts = [self.verts[i] for i in usados]
        self.faces = [tuple(remapa[i] for i in f) for f in self.faces]

    def orientar_malha(self):
        """Orienta faces por adjacencia e garante normais para fora."""
        arestas = defaultdict(list)
        for fi, face in enumerate(self.faces):
            for k in range(len(face)):
                a, b = face[k], face[(k + 1) % len(face)]
                chave = (min(a, b), max(a, b))
                arestas[chave].append((fi, 1 if a < b else -1))
        for chave, lst in arestas.items():
            if len(lst) != 2:
                raise AssertionError("%s: aresta %s usada %d vezes" %
                                     (self.nome, chave, len(lst)))

        flip = [False] * len(self.faces)
        visitado = [False] * len(self.faces)
        for inicio in range(len(self.faces)):
            if visitado[inicio]:
                continue
            visitado[inicio] = True
            fila = [inicio]
            while fila:
                fi = fila.pop()
                face = self.faces[fi]
                for k in range(len(face)):
                    a, b = face[k], face[(k + 1) % len(face)]
                    chave = (min(a, b), max(a, b))
                    s = 1 if a < b else -1
                    if flip[fi]:
                        s = -s
                    for fj, sj in arestas[chave]:
                        if fj == fi:
                            continue
                        if not visitado[fj]:
                            flip[fj] = (sj != -s)
                            visitado[fj] = True
                            fila.append(fj)
        if any(flip):
            self.faces = [tuple(reversed(f)) if fl else f
                          for f, fl in zip(self.faces, flip)]
        if self.volume_signed() < 0:
            self.faces = [tuple(reversed(f)) for f in self.faces]

    def normais_vertice(self):
        acc = [[0.0, 0.0, 0.0] for _ in self.verts]
        for face in self.faces:
            p0 = self.verts[face[0]]
            for k in range(1, len(face) - 1):
                p1, p2 = self.verts[face[k]], self.verts[face[k + 1]]
                a = [p1[c] - p0[c] for c in range(3)]
                b = [p2[c] - p0[c] for c in range(3)]
                n = [a[1] * b[2] - a[2] * b[1],
                     a[2] * b[0] - a[0] * b[2],
                     a[0] * b[1] - a[1] * b[0]]
                for idx in (face[0], face[k], face[k + 1]):
                    for c in range(3):
                        acc[idx][c] += n[c]
        out = []
        for n in acc:
            ln = math.sqrt(sum(c * c for c in n))
            out.append(tuple(c / ln for c in n) if ln > 1e-12 else (0.0, 0.0, 1.0))
        return out

    def verificar_fechada(self):
        arestas = defaultdict(list)
        for face in self.faces:
            for k in range(len(face)):
                a, b = face[k], face[(k + 1) % len(face)]
                arestas[(min(a, b), max(a, b))].append(1 if a < b else -1)
        ruins = [k for k, v in arestas.items() if len(v) != 2 or sum(v) != 0]
        return len(ruins) == 0, len(ruins)


# ---------------------------------------------------------------------------
# Funcoes geometricas auxiliares
# ---------------------------------------------------------------------------

def soma(a, b, f=1.0):
    return (a[0] + f * b[0], a[1] + f * b[1], a[2] + f * b[2])


def esc(a, f):
    return tuple(c * f for c in a)


def prod(a, b):
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def norm(a):
    l = math.sqrt(sum(c * c for c in a))
    return tuple(c / l for c in a) if l > 1e-12 else (0.0, 0.0, 1.0)


def base_vetores(d):
    d = norm(d)
    ref = (0.0, 0.0, 1.0) if abs(d[2]) < 0.9 else (1.0, 0.0, 0.0)
    u = norm(prod(d, ref))
    v = norm(prod(d, u))
    return u, v


def catmull_rom(pontos, x):
    if x <= pontos[0][0]:
        return pontos[0][1:]
    if x >= pontos[-1][0]:
        return pontos[-1][1:]
    i = 0
    while i < len(pontos) - 2 and pontos[i + 1][0] < x:
        i += 1
    p0, p1 = pontos[max(0, i - 1)], pontos[i]
    p2, p3 = pontos[i + 1], pontos[min(len(pontos) - 1, i + 2)]
    t = (x - p1[0]) / (p2[0] - p1[0])
    t2, t3 = t * t, t * t * t
    return tuple(0.5 * ((2 * p1[c]) + (-p0[c] + p2[c]) * t
                        + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * t2
                        + (-p0[c] + 3 * p1[c] - 3 * p2[c] + p3[c]) * t3)
                 for c in range(1, len(p1)))


# ---------------------------------------------------------------------------
# Parametros em escala real (mm)
# ---------------------------------------------------------------------------

FUSELAGEM_CTRL = [
    (-1900.0, 18.0, 22.0, 60.0), (-1850.0, 45.0, 55.0, 60.0),
    (-1750.0, 85.0, 100.0, 55.0), (-1550.0, 130.0, 155.0, 45.0),
    (-1250.0, 175.0, 205.0, 35.0), (-900.0, 210.0, 240.0, 25.0),
    (-400.0, 235.0, 265.0, 15.0), (100.0, 245.0, 275.0, 10.0),
    (500.0, 245.0, 275.0, 10.0), (850.0, 230.0, 255.0, 5.0),
    (1200.0, 200.0, 220.0, 0.0), (1500.0, 160.0, 175.0, -5.0),
    (1680.0, 135.0, 145.0, -10.0), (1720.0, 125.0, 135.0, -10.0),
]
EXPOENTE_FUSE = 2.3
ESPESSURA_PAREDE = 20.0
CABINE_X0, CABINE_X1 = 520.0, 1220.0

ASA = dict(y_max=5000.0, x_le_root=480.0, chord_root=620.0, x_sweep=0.035,
           chord_tip_ratio=0.52, z_root=180.0, dihedral=0.032,
           espessura=0.15, camber=0.025, raio_ponta=220.0)
ESTAB = dict(y_max=900.0, x_le_root=-1480.0, chord_root=340.0, x_sweep=0.06,
             chord_tip_ratio=0.60, z_root=120.0, dihedral=0.02,
             espessura=0.12, camber=0.0, raio_ponta=110.0)
AILERON_Y0, AILERON_Y1, AILERON_RAMPA = 1700.0, 4100.0, 150.0
AILERON_CORDA = 0.24
FIN_Z0, FIN_Z_TOPO = 120.0, 600.0
FIN_RECORTE_LEME = 0.62
ESTAB_ELEVADOR = 0.58


def fuselagem_secao(x):
    ry, rz, zc = catmull_rom(FUSELAGEM_CTRL, x)
    return max(ry, 4.0), max(rz, 4.0), zc


def superelipse(ry, rz, zc, t, expoente=EXPOENTE_FUSE):
    c, s = math.cos(t), math.sin(t)
    e = 2.0 / expoente
    return (ry * math.copysign(abs(c) ** e, c),
            zc + rz * math.copysign(abs(s) ** e, s))


def perfil_naca(xc, espessura, camber=0.0, pos_camber=0.4):
    xc = min(1.0, max(0.0, xc))
    yt = 5.0 * espessura * (0.2969 * math.sqrt(xc) - 0.1260 * xc
                            - 0.3516 * xc ** 2 + 0.2843 * xc ** 3
                            - 0.1015 * xc ** 4)
    if camber > 0:
        p = pos_camber
        if xc < p:
            yc = camber / (p * p) * (2 * p * xc - xc * xc)
            dyc = 2 * camber / (p * p) * (p - xc)
        else:
            yc = camber / ((1 - p) ** 2) * ((1 - 2 * p) + 2 * p * xc - xc * xc)
            dyc = 2 * camber / ((1 - p) ** 2) * (p - xc)
        return yt, yc, math.atan(dyc)
    return yt, 0.0, 0.0


def amostragem_cosseno(n, a=0.0, b=1.0):
    return [a + (b - a) * 0.5 * (1.0 - math.cos(math.pi * i / (n - 1)))
            for i in range(n)]


def loop_ar(amostras, func):
    sup = [func(xc, +1) for xc in amostras]
    inf = [func(xc, -1) for xc in reversed(amostras)]
    loop = sup + inf
    if math.dist(loop[0], loop[-1]) < 1e-5:
        loop.pop()
    return loop


# ---------------------------------------------------------------------------
# Primitivas
# ---------------------------------------------------------------------------

def caixa(nome, material, centro, tam):
    m = Malha(nome, material)
    cx, cy, cz = centro
    hx, hy, hz = tam[0] / 2.0, tam[1] / 2.0, tam[2] / 2.0
    pts = [(cx + sx * hx, cy + sy * hy, cz + sz * hz)
           for sz in (-1, 1) for sy in (-1, 1) for sx in (-1, 1)]
    ids = [m.v(*p) for p in pts]
    for f in ((0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4),
              (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)):
        m.f(*(ids[i] for i in f))
    return m


def cilindro(nome, material, p0, p1, raio, lados=16, raio_fim=None):
    m = Malha(nome, material)
    d = norm(soma(p1, p0, -1.0))
    u, v = base_vetores(d)
    r1 = raio if raio_fim is None else raio_fim
    aneis = []
    for p, r in ((p0, raio), (p1, r1)):
        aneis.append([m.v(*soma(soma(p, u, r * math.cos(2 * math.pi * j / lados)),
                                v, r * math.sin(2 * math.pi * j / lados)))
                      for j in range(lados)])
    m.loft(aneis)
    return m


def esfera(nome, material, centro, raio, lat=12, lon=18):
    m = Malha(nome, material)
    aneis = []
    for i in range(1, lat):
        phi = math.pi * i / lat
        anel = []
        for j in range(lon):
            th = 2 * math.pi * j / lon
            anel.append(m.v(centro[0] + raio * math.sin(phi) * math.cos(th),
                            centro[1] + raio * math.sin(phi) * math.sin(th),
                            centro[2] + raio * math.cos(phi)))
        aneis.append(anel)
    topo = m.v(centro[0], centro[1], centro[2] + raio)
    fundo = m.v(centro[0], centro[1], centro[2] - raio)
    for j in range(lon):
        m.f(topo, aneis[0][j], aneis[0][(j + 1) % lon])
        m.f(fundo, aneis[-1][(j + 1) % lon], aneis[-1][j])
    for i in range(len(aneis) - 1):
        for j in range(lon):
            j2 = (j + 1) % lon
            m.f(aneis[i][j], aneis[i][j2], aneis[i + 1][j2], aneis[i + 1][j])
    return m


def toro(nome, material, centro, R, r, eixo=(0.0, 1.0, 0.0)):
    m = Malha(nome, material)
    u, v = base_vetores(eixo)
    eixo = norm(eixo)
    n_major, n_minor = 28, 12
    aneis = []
    for i in range(n_major):
        t = 2 * math.pi * i / n_major
        radial = soma(esc(u, math.cos(t)), v, math.sin(t))
        c = soma(centro, radial, R)
        anel = []
        for j in range(n_minor):
            a = 2 * math.pi * j / n_minor
            pt = soma(soma(c, radial, r * math.cos(a)), eixo, r * math.sin(a))
            anel.append(m.v(*pt))
        aneis.append(anel)
    m.loft(aneis, ciclico=True)
    return m


def placa_anular(nome, material, centro, eixo, raio_ext_u, raio_ext_v,
                 raio_int_u, raio_int_v, espessura, n=24, expoente=2.0):
    m = Malha(nome, material)
    eixo = norm(eixo)
    u, v = base_vetores(eixo)
    perfil = [(-espessura / 2, 1.0), (espessura / 2, 1.0),
              (espessura / 2, 0.0), (-espessura / 2, 0.0)]
    aneis = []
    for j in range(n):
        t = 2 * math.pi * j / n
        c, s = math.cos(t), math.sin(t)
        e = 2.0 / expoente
        eu = math.copysign(abs(c) ** e, c)
        ev = math.copysign(abs(s) ** e, s)
        anel = []
        for axial, camada in perfil:
            ru = (raio_int_u if camada == 0 else raio_ext_u) * eu
            rv = (raio_int_v if camada == 0 else raio_ext_v) * ev
            anel.append(m.v(*soma(soma(soma(centro, u, ru), v, rv), eixo, axial)))
        aneis.append(anel)
    m.loft(aneis, ciclico=True)
    return m


def anel_sobre_fuselagem(nome, material, x0, x1, dr_in, dr_out, n=36):
    m = Malha(nome, material)
    perfil = [(x0, dr_in), (x0, dr_out), (x1, dr_out), (x1, dr_in)]
    aneis = []
    for j in range(n):
        t = 2 * math.pi * j / n
        c, s = math.cos(t), math.sin(t)
        anel = []
        for x, dr in perfil:
            ry, rz, zc = fuselagem_secao(x)
            anel.append(m.v(x, (ry + dr) * c, zc + (rz + dr) * s))
        aneis.append(anel)
    m.loft(aneis, ciclico=True)
    return m


# ---------------------------------------------------------------------------
# 1. Fuselagem oca com abertura da cabine
# ---------------------------------------------------------------------------

def criar_fuselagem():
    m = Malha("Fuselagem_Madeira", "Madeira_Clara")
    r = 32
    xs = sorted(set([round(-1900.0 + 40.0 * i, 4) for i in range(81)]
                    + [CABINE_X0, CABINE_X1, 1720.0]))
    xs = [x for x in xs if -1900.0 <= x <= 1720.0]
    i0, i1 = xs.index(CABINE_X0), xs.index(CABINE_X1)
    ja, jb = 5, 11

    ext, ints = [], []
    for x in xs:
        ry, rz, zc = fuselagem_secao(x)
        w = min(ESPESSURA_PAREDE, 0.45 * ry, 0.45 * rz)
        ext.append([m.v(x, *superelipse(ry, rz, zc, 2 * math.pi * j / r))
                    for j in range(r)])
        ints.append([m.v(x, *superelipse(ry - w, rz - w, zc, 2 * math.pi * j / r))
                     for j in range(r)])

    for aneis in (ext, ints):
        for i in range(len(xs) - 1):
            for j in range(r):
                if i0 <= i < i1 and ja <= j < jb:
                    continue
                j2 = (j + 1) % r
                a, b = aneis[i], aneis[i + 1]
                m.f(a[j], a[j2], b[j2], b[j])
        for anel, inv in ((aneis[0], True), (aneis[-1], False)):
            c = m.centro(anel)
            for j in range(r):
                if inv:
                    m.f(c, anel[(j + 1) % r], anel[j])
                else:
                    m.f(c, anel[j], anel[(j + 1) % r])
    for j in range(ja, jb):
        m.f(ext[i0][j], ext[i0][j + 1], ints[i0][j + 1], ints[i0][j])
        m.f(ext[i1][j], ext[i1][j + 1], ints[i1][j + 1], ints[i1][j])
    for i in range(i0, i1):
        m.f(ext[i][ja], ext[i + 1][ja], ints[i + 1][ja], ints[i][ja])
        m.f(ext[i][jb], ext[i + 1][jb], ints[i + 1][jb], ints[i][jb])
    return m


# ---------------------------------------------------------------------------
# 2. Asas, empenagem e superficies de controle
# ---------------------------------------------------------------------------

def parametros_superficie(cfg, y):
    ay = abs(y)
    fator = 1.0
    if ay > cfg["y_max"] - cfg["raio_ponta"]:
        u = min(0.995, (ay - (cfg["y_max"] - cfg["raio_ponta"]))
                / cfg["raio_ponta"])
        fator = math.sqrt(1.0 - u * u)
    chord = (cfg["chord_root"]
             + (cfg["chord_root"] * cfg["chord_tip_ratio"] - cfg["chord_root"])
             * (ay / cfg["y_max"])) * fator
    return (max(chord, 12.0),
            cfg["x_le_root"] - cfg["x_sweep"] * ay,
            cfg["z_root"] + cfg["dihedral"] * ay,
            cfg["espessura"] * (1.0 - 0.15 * ay / cfg["y_max"]))


def recorte_ailerons(y):
    ay = abs(y)
    if ay <= AILERON_Y0 or ay >= AILERON_Y1:
        return 0.0
    if ay < AILERON_Y0 + AILERON_RAMPA:
        return AILERON_CORDA * (ay - AILERON_Y0) / AILERON_RAMPA
    if ay > AILERON_Y1 - AILERON_RAMPA:
        return AILERON_CORDA * (AILERON_Y1 - ay) / AILERON_RAMPA
    return AILERON_CORDA


def estacoes_span(y_max, passo=40.0, extra=()):
    ys = []
    y = -y_max
    while y < y_max - 1e-6:
        ys.append(y)
        y += passo
    ys.append(y_max)
    for s in (-1.0, 1.0):
        for d in (0.0, 10.0, 25.0, 50.0, 90.0, 140.0, 220.0):
            ys.append(s * (y_max - d))
    ys.extend(extra)
    return sorted(set(round(v, 4) for v in ys if -y_max <= v <= y_max))


def criar_superficie_span(nome, material, cfg, xc_ini, xc_fim,
                          espessura_extra=1.0, corte_extra=0.0,
                          so_ailerons=False):
    m = Malha(nome, material)
    extra = ((-AILERON_Y1, -AILERON_Y1 + AILERON_RAMPA,
              -AILERON_Y0 - AILERON_RAMPA, -AILERON_Y0,
              AILERON_Y0, AILERON_Y0 + AILERON_RAMPA,
              AILERON_Y1 - AILERON_RAMPA, AILERON_Y1)
             if so_ailerons else ())
    aneis = []
    for y in estacoes_span(cfg["y_max"], 40.0 if cfg["y_max"] > 2000 else 25.0, extra):
        rec = recorte_ailerons(y) if so_ailerons else corte_extra
        a, b = max(xc_ini, rec), min(xc_fim, 1.0)
        if b - a < 0.02:
            continue
        chord, x_le, z0, esp = parametros_superficie(cfg, y)
        amostras = amostragem_cosseno(17, a, b)

        def pt(xc, sinal):
            yt, yc, _ = perfil_naca(xc, esp * espessura_extra, cfg["camber"])
            return (x_le - xc * chord, y, z0 + (yc + sinal * yt) * chord)

        aneis.append([m.v(*p) for p in loop_ar(amostras, pt)])
    m.loft(aneis)
    return m


def dims_fin(z):
    u = max(0.0, min(1.0, (z - FIN_Z0) / (FIN_Z_TOPO - FIN_Z0)))
    chord = 420.0 * (1.0 - 0.32 * u)
    if u > 0.85:
        chord *= math.sqrt(max(0.02, 1.0 - ((u - 0.85) / 0.15) ** 2))
    return max(chord, 20.0), -1300.0 - 0.55 * (z - FIN_Z0), 0.12 * (1.0 - 0.35 * u)


def criar_estabilizador_vertical():
    m = Malha("Estabilizador_Vertical_Madeira", "Madeira_Escura")
    zs = [120.0, 160.0, 175.0, 185.0, 230.0, 290.0, 350.0, 410.0,
          470.0, 520.0, 560.0, 585.0, 600.0]
    aneis = []
    for z in zs:
        chord, x_le, esp = dims_fin(z)
        xc_fim = 1.0 if z <= 180.0 else FIN_RECORTE_LEME
        amostras = amostragem_cosseno(17, 0.0, xc_fim)

        def pt(xc, sinal):
            yt, _, _ = perfil_naca(xc, esp)
            return (x_le - xc * chord, sinal * yt * chord, z)

        aneis.append([m.v(*p) for p in loop_ar(amostras, pt)])
    m.loft(aneis)
    return m


def criar_leme():
    m = Malha("Leme_Madeira", "Madeira_Escura")
    zs = [185.0, 230.0, 290.0, 350.0, 410.0, 470.0, 520.0, 560.0, 585.0, 600.0]
    aneis = []
    for z in zs:
        chord, x_le, esp = dims_fin(z)
        amostras = amostragem_cosseno(11, FIN_RECORTE_LEME, 1.0)

        def pt(xc, sinal):
            yt, _, _ = perfil_naca(xc, esp)
            return (x_le - xc * chord, sinal * yt * chord, z)

        aneis.append([m.v(*p) for p in loop_ar(amostras, pt)])
    m.loft(aneis)
    return m


def criar_ailerons():
    p = []
    for lado, s in (("Direito", 1.0), ("Esquerdo", -1.0)):
        m = Malha("Aileron_" + lado + "_Madeira", "Madeira_Escura")
        ys = sorted(s * (AILERON_Y0 + 25.0 * i)
                    for i in range(int((AILERON_Y1 - AILERON_Y0) / 25.0) + 1))
        aneis = []
        for y in ys:
            rec = recorte_ailerons(y)
            chord, x_le, z0, esp = parametros_superficie(ASA, y)
            amostras = amostragem_cosseno(11, max(0.02, 1.0 - rec), 1.0)

            def pt(xc, sinal):
                yt, yc, _ = perfil_naca(xc, esp, ASA["camber"])
                return (x_le - xc * chord, y, z0 + (yc + sinal * yt) * chord)

            aneis.append([m.v(*q) for q in loop_ar(amostras, pt)])
        m.loft(aneis)
        p.append(m)
    return p


# ---------------------------------------------------------------------------
# 3. Exterior de plastico
# ---------------------------------------------------------------------------

def criar_cabine():
    m = Malha("Cabine_Plastico", "Plastico_Transparente")
    x0, x1 = 500.0, 1240.0
    n_arco = 18
    aneis = []
    k = 0
    while True:
        u = 0.025 + 0.95 * k / 28.0
        k += 1
        x = x0 + u * (x1 - x0)
        ry = 280.0 * (math.sin(math.pi * u) ** 0.65)
        rz = 300.0 * (math.sin(math.pi * u) ** 0.8)
        _, rz_fus, zc_fus = fuselagem_secao(x)
        z_borda = zc_fus + rz_fus * (math.sin(2 * math.pi * 5 / 32) ** (2 / EXPOENTE_FUSE))
        z_base = z_borda - 15.0
        anel = [m.v(x, ry * math.cos(math.pi * j / n_arco),
                    z_base + rz * math.sin(math.pi * j / n_arco))
                for j in range(n_arco + 1)]
        aneis.append(anel)
        if u >= 0.975 - 1e-9:
            break
    m.loft(aneis)
    return m


def criar_cone_nariz():
    m = Malha("Cone_Nariz_Plastico", "Plastico_Azul")
    r = 28
    estacoes = [(1700.0, 135.0, 145.0), (1720.0, 133.0, 142.0),
                (1760.0, 125.0, 125.0), (1810.0, 108.0, 108.0),
                (1855.0, 80.0, 80.0), (1885.0, 45.0, 45.0),
                (1900.0, 12.0, 12.0)]
    aneis = [[m.v(x, ry * math.cos(2 * math.pi * j / r),
                  -10.0 + rz * math.sin(2 * math.pi * j / r))
              for j in range(r)] for x, ry, rz in estacoes]
    m.loft(aneis)
    return m


def criar_cubo_helice():
    m = Malha("Cubo_Helice_Plastico", "Plastico_Preto")
    r = 20
    estacoes = [(1880.0, 55.0), (1900.0, 75.0), (1970.0, 75.0), (2000.0, 55.0)]
    aneis = [[m.v(x, rad * math.cos(2 * math.pi * j / r),
                  -10.0 + rad * math.sin(2 * math.pi * j / r))
              for j in range(r)] for x, rad in estacoes]
    m.loft(aneis)
    return m


def criar_helice():
    m = Malha("Helice_Plastico", "Plastico_Preto")
    n_perfil = 14
    raios = [60.0, 90.0, 135.0, 190.0, 240.0, 280.0, 310.0, 328.0]
    for p in range(2):
        phi = p * math.pi
        er = (0.0, math.cos(phi), math.sin(phi))
        et = (0.0, -math.sin(phi), math.cos(phi))
        ea = (1.0, 0.0, 0.0)
        aneis = []
        for rad in raios:
            u = (rad - 60.0) / 268.0
            corda = max(18.0, 55.0 + 70.0 * math.sin(math.pi * (0.12 + 0.8 * u)) * (1.0 - 0.55 * u))
            esp = 22.0 * (1.0 - 0.65 * u)
            beta = math.radians(38.0 - 26.0 * u)
            e_corda = norm(soma(et, ea, math.tan(beta)))
            e_esp = norm(prod(er, e_corda))
            centro = soma((1935.0, 0.0, -10.0), er, rad)
            anel = []
            for j in range(n_perfil):
                a = 2 * math.pi * j / n_perfil
                pt = soma(soma(centro, e_corda, 0.5 * corda * math.cos(a)),
                          e_esp, 0.5 * esp * math.sin(a))
                anel.append(m.v(*pt))
            aneis.append(anel)
        m.loft(aneis)
    return m


def criar_roda(nome, centro, raio=75.0, espessura=60.0, material="Plastico_Azul"):
    m = Malha(nome, material)
    eixo = (0.0, 1.0, 0.0)
    p0, p1 = soma(centro, eixo, -espessura / 2), soma(centro, eixo, espessura / 2)
    lados = 24
    u, v = base_vetores(eixo)
    a0 = [m.v(*soma(soma(p0, u, raio * math.cos(2 * math.pi * j / lados)),
                    v, raio * math.sin(2 * math.pi * j / lados))) for j in range(lados)]
    a1 = [m.v(*soma(soma(p1, u, raio * math.cos(2 * math.pi * j / lados)),
                    v, raio * math.sin(2 * math.pi * j / lados))) for j in range(lados)]
    m.loft([a0, a1])
    return m


# ---------------------------------------------------------------------------
# 4. Interior (sem figura de piloto)
# ---------------------------------------------------------------------------

def criar_interior():
    p = []
    p.append(caixa("Piso_Cabine_Madeira", "Madeira_Escura",
                   (860.0, 0.0, -80.0), (760.0, 420.0, 20.0)))
    p.append(placa_anular("Parede_Fogo_Plastico", "Plastico_Vermelho",
                          (1240.0, 0.0, 0.0), (1, 0, 0), 185.0, 200.0,
                          55.0, 55.0, 20.0, n=24))
    banco = Malha("Banco_Cabine_Plastico", "Plastico_Cinza")
    banco.juntar(caixa("", "", (735.0, 0.0, -45.0), (230.0, 380.0, 30.0)))
    banco.juntar(caixa("", "", (625.0, 0.0, 80.0), (30.0, 380.0, 250.0)))
    p.append(banco)
    p.append(caixa("Painel_Instrumentos_Plastico", "Plastico_Cinza",
                   (1150.0, 0.0, 45.0), (30.0, 380.0, 210.0)))
    most = Malha("Mostradores_Plastico", "Plastico_Preto")
    for y in (-110.0, 0.0, 110.0):
        most.juntar(cilindro("", "", (1132.0, y, 90.0), (1090.0, y, 90.0), 35.0, 14))
    p.append(most)
    manche = Malha("Manche_Comando_Plastico", "Plastico_Vermelho")
    manche.juntar(cilindro("", "", (1000.0, 0.0, -70.0), (950.0, 0.0, 160.0), 14.0, 12))
    manche.juntar(esfera("", "", (950.0, 0.0, 175.0), 25.0, 8, 12))
    p.append(manche)
    ped = Malha("Pedais_Leme_Plastico", "Plastico_Preto")
    for s in (-1.0, 1.0):
        ped.juntar(caixa("", "", (1100.0, s * 90.0, -55.0), (35.0, 60.0, 30.0)))
        ped.juntar(cilindro("", "", (1100.0, s * 90.0, -70.0),
                            (1100.0, s * 90.0, -110.0), 8.0, 8))
    p.append(ped)
    p.append(caixa("Tanque_Combustivel_Plastico", "Plastico_Transparente",
                   (880.0, 0.0, -145.0), (500.0, 320.0, 80.0)))
    p.append(caixa("Bateria_Plastico", "Plastico_Preto",
                   (430.0, 0.0, -120.0), (170.0, 240.0, 80.0)))
    return p


# ---------------------------------------------------------------------------
# 5. Mecanismos
# ---------------------------------------------------------------------------

def criar_mecanismos():
    p = []
    motor = Malha("Bloco_Motor_Plastico", "Plastico_Cinza")
    motor.juntar(cilindro("", "", (1280.0, 0.0, -10.0), (1660.0, 0.0, -10.0), 110.0, 20))
    for x in (1310.0, 1370.0, 1430.0, 1490.0, 1550.0, 1610.0):
        motor.juntar(placa_anular("", "", (x, 0.0, -10.0), (1, 0, 0),
                                  135.0, 135.0, 50.0, 50.0, 14.0, n=20))
    for s in (-1.0, 1.0):
        motor.juntar(cilindro("", "", (1450.0, s * 90.0, -10.0),
                              (1450.0, s * 150.0, -10.0), 35.0, 12))
    p.append(motor)
    p.append(cilindro("Virabrequim_Helice_Plastico", "Plastico_Preto",
                      (1550.0, 0.0, -10.0), (1950.0, 0.0, -10.0), 30.0, 16))
    pinos = Malha("Pinos_Retencao_Helice_Plastico", "Plastico_Vermelho")
    pinos.juntar(cilindro("", "", (1935.0, -30.0, 25.0), (1935.0, -30.0, -45.0), 9.0, 8))
    pinos.juntar(cilindro("", "", (1960.0, 30.0, 25.0), (1960.0, 30.0, -45.0), 9.0, 8))
    p.append(pinos)

    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        p.append(caixa("Servo_Aileron_" + lado + "_Plastico", "Plastico_Vermelho",
                       (250.0, s * 260.0, 165.0), (110.0, 70.0, 70.0)))
        p.append(cilindro("Haste_Aileron_" + lado + "_Plastico", "Plastico_Cinza",
                          (250.0, s * 280.0, 180.0), (100.0, s * 1850.0, 240.0), 10.0, 8))
    p.append(caixa("Servo_Profundor_Plastico", "Plastico_Vermelho",
                   (-850.0, 70.0, 80.0), (120.0, 60.0, 60.0)))
    p.append(caixa("Servo_Leme_Plastico", "Plastico_Vermelho",
                   (-850.0, -70.0, -40.0), (120.0, 60.0, 60.0)))
    for s in (-1.0, 1.0):
        lado = "Direita" if s > 0 else "Esquerda"
        p.append(cilindro("Pushrod_Profundor_" + lado + "_Plastico", "Plastico_Cinza",
                          (-900.0, s * 70.0, 80.0), (-1750.0, s * 70.0, 80.0), 10.0, 8))
        p.append(cilindro("Pushrod_Leme_" + lado + "_Plastico", "Plastico_Cinza",
                          (-900.0, s * 50.0, -40.0), (-1720.0, s * 50.0, -40.0), 10.0, 8))

    dobr = Malha("Dobradicas_Controle_Plastico", "Plastico_Preto")
    for s in (-1.0, 1.0):
        for y in (1900.0, 2800.0, 3800.0):
            chord, x_le, z0, _ = parametros_superficie(ASA, s * y)
            xc = 1.0 - recorte_ailerons(s * y)
            dobr.juntar(cilindro("", "", (x_le - xc * chord, s * y - 35.0, z0),
                                 (x_le - xc * chord, s * y + 35.0, z0), 12.0, 8))
    for y in (-700.0, -250.0, 250.0, 700.0):
        chord, x_le, z0, _ = parametros_superficie(ESTAB, y)
        dobr.juntar(cilindro("", "", (x_le - ESTAB_ELEVADOR * chord, y - 35.0, z0),
                             (x_le - ESTAB_ELEVADOR * chord, y + 35.0, z0), 12.0, 8))
    for z in (250.0, 380.0, 520.0):
        chord, x_le, _ = dims_fin(z)
        x_hinge = x_le - FIN_RECORTE_LEME * chord
        dobr.juntar(cilindro("", "", (x_hinge, -35.0, z),
                             (x_hinge, 35.0, z), 12.0, 8))
    p.append(dobr)
    return p


# ---------------------------------------------------------------------------
# 6. Redundancia estrutural
# ---------------------------------------------------------------------------

def criar_redundancia():
    p = []
    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        long = Malha("Longarinas_Asa_" + lado + "_Madeira", "Madeira_Escura")
        for xc, a0, a1, rad in ((0.28, 120.0, 4700.0, 38.0),
                                (0.65, 120.0, 4200.0, 28.0)):
            pts = []
            for y in (s * a0, s * a1):
                chord, x_le, z0, _ = parametros_superficie(ASA, y)
                pts.append((x_le - xc * chord, y, z0))
            long.juntar(cilindro("", "", pts[0], pts[1], rad, 10))
        p.append(long)

        nerv = Malha("Nervuras_Asa_" + lado + "_Madeira", "Madeira_Escura")
        for y in (300.0, 700.0, 1200.0, 1700.0, 2200.0, 2700.0,
                  3200.0, 3700.0, 4200.0, 4650.0):
            chord, x_le, z0, esp = parametros_superficie(ASA, s * y)
            nerv.juntar(placa_anular("", "", (x_le - 0.42 * chord, s * y, z0),
                                     (0, 1, 0), 0.40 * chord, 0.42 * chord * esp,
                                     0.13 * chord, 0.10 * chord * esp, 20.0, n=18))
        p.append(nerv)

        tir = Malha("Tirantes_Asa_" + lado + "_Madeira", "Madeira_Escura")
        origem = (100.0, s * 215.0, -180.0)
        for y in (1900.0, 3000.0):
            chord, x_le, z0, _ = parametros_superficie(ASA, s * y)
            tir.juntar(cilindro("", "", origem,
                                (x_le - 0.35 * chord, s * y, z0 - 30.0), 26.0, 10))
        p.append(tir)

        paraf = Malha("Fixacao_Asa_" + lado + "_Plastico", "Plastico_Vermelho")
        for x in (220.0, 60.0):
            paraf.juntar(cilindro("", "", (x, s * 200.0, 180.0),
                                  (x, s * 300.0, 180.0), 22.0, 10))
        p.append(paraf)

    cost = Malha("Costelas_Fuselagem_Madeira", "Madeira_Escura")
    for x in (-1600.0, -1250.0, -850.0, -400.0, 100.0, 500.0, 1150.0, 1500.0):
        ry, rz, zc = fuselagem_secao(x)
        w = min(ESPESSURA_PAREDE, 0.45 * ry, 0.45 * rz)
        cost.juntar(placa_anular("", "", (x, 0.0, zc), (1, 0, 0),
                                 ry - w - 3.0, rz - w - 3.0,
                                 max(15.0, (ry - w) * 0.45),
                                 max(15.0, (rz - w) * 0.45), 22.0, n=24,
                                 expoente=EXPOENTE_FUSE))
    p.append(cost)

    stri = Malha("Longarinas_Fuselagem_Madeira", "Madeira_Escura")
    for t in (math.pi / 4, 3 * math.pi / 4, 5 * math.pi / 4, 7 * math.pi / 4):
        pontos = []
        for x in (-1650.0, 1550.0):
            ry, rz, zc = fuselagem_secao(x)
            w = min(ESPESSURA_PAREDE, 0.45 * ry, 0.45 * rz)
            pontos.append((x,) + superelipse(ry - w - 12.0, rz - w - 12.0, zc, t))
        stri.juntar(cilindro("", "", pontos[0], pontos[1], 16.0, 8))
    p.append(stri)

    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        ref = Malha("Reforco_Trem_Pouso_" + lado + "_Plastico", "Plastico_Azul")
        ref.juntar(cilindro("", "", (-100.0, s * 180.0, -190.0),
                            (320.0, s * 600.0, -250.0), 24.0, 10))
        ref.juntar(cilindro("", "", (300.0, s * 210.0, -200.0),
                            (320.0, s * 600.0, -250.0), 32.0, 12))
        p.append(ref)
    p.append(cilindro("Patim_Cauda_Plastico", "Plastico_Preto",
                      (-2000.0, 0.0, -140.0), (-1750.0, 0.0, -140.0), 18.0, 10))
    return p


# ---------------------------------------------------------------------------
# Montagem e exportacao
# ---------------------------------------------------------------------------

def construir_pecas():
    p = [criar_fuselagem(),
         criar_superficie_span("Asa_Principal_Madeira", "Madeira_Clara",
                               ASA, 0.0, 1.0, so_ailerons=True)]
    p.extend(criar_ailerons())
    p.append(criar_superficie_span("Estabilizador_Horizontal_Madeira",
                                   "Madeira_Escura", ESTAB, 0.0, ESTAB_ELEVADOR))
    p.append(criar_superficie_span("Profundor_Madeira", "Madeira_Escura",
                                   ESTAB, ESTAB_ELEVADOR, 1.0))
    p.append(criar_estabilizador_vertical())
    p.append(criar_leme())

    p.append(anel_sobre_fuselagem("Anel_Motor_Plastico", "Plastico_Azul",
                                  1480.0, 1720.0, 5.0, 25.0))
    p.append(criar_cone_nariz())
    p.append(criar_cubo_helice())
    p.append(criar_helice())
    p.append(criar_cabine())

    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        p.append(cilindro("Suporte_Trem_Pouso_" + lado + "_Plastico",
                          "Plastico_Azul", (300.0, s * 210.0, -200.0),
                          (320.0, s * 600.0, -250.0), 32.0, 12))
        centro = (320.0, s * 640.0, -250.0)
        p.append(toro("Pneu_" + lado + "_Plastico", "Plastico_Preto",
                      centro, 110.0, 40.0))
        p.append(criar_roda("Aro_" + lado + "_Plastico", centro))
        p.append(cilindro("Eixo_" + lado + "_Plastico", "Plastico_Preto",
                          (320.0, s * 640.0 - 55.0, -250.0),
                          (320.0, s * 640.0 + 55.0, -250.0), 18.0))
    p.append(cilindro("Suporte_Cauda_Plastico", "Plastico_Azul",
                      (-1800.0, 0.0, -70.0), (-1850.0, 0.0, -190.0), 22.0))
    p.append(toro("Pneu_Cauda_Plastico", "Plastico_Preto",
                  (-1850.0, 0.0, -210.0), 50.0, 20.0))
    p.append(criar_roda("Aro_Cauda_Plastico", (-1850.0, 0.0, -210.0),
                        raio=35.0, espessura=35.0))

    p.extend(criar_interior())
    p.extend(criar_mecanismos())
    p.extend(criar_redundancia())

    for m in p:
        m.compactar()
        m.orientar_malha()
    return p


def escrever_mtl():
    materiais = {
        "Madeira_Clara": ((0.76, 0.54, 0.31), 12.0, 1.0, 2),
        "Madeira_Escura": ((0.45, 0.27, 0.13), 14.0, 1.0, 2),
        "Plastico_Azul": ((0.10, 0.40, 0.78), 60.0, 1.0, 2),
        "Plastico_Preto": ((0.08, 0.08, 0.10), 45.0, 1.0, 2),
        "Plastico_Cinza": ((0.52, 0.54, 0.58), 40.0, 1.0, 2),
        "Plastico_Vermelho": ((0.80, 0.16, 0.12), 55.0, 1.0, 2),
        "Plastico_Transparente": ((0.70, 0.88, 0.96), 120.0, 0.32, 4),
    }
    with open(MTL_PATH, "w", encoding="utf-8") as f:
        f.write("# Materiais do aviao de madeira e plastico (escala real)\n")
        for nome, (kd, ns, d, illum) in materiais.items():
            f.write("\nnewmtl %s\n" % nome)
            f.write("Ka %.3f %.3f %.3f\n" % (kd[0] * 0.2, kd[1] * 0.2, kd[2] * 0.2))
            f.write("Kd %.3f %.3f %.3f\n" % kd)
            f.write("Ks 0.25 0.25 0.25\n")
            f.write("Ns %.1f\n" % ns)
            f.write("d %.2f\n" % d)
            f.write("illum %d\n" % illum)


def escrever_obj(pecas):
    with open(OBJ_PATH, "w", encoding="utf-8") as f:
        f.write("# Aeronave em madeira e plastico - escala real 4m x 10m x 1m\n")
        f.write("# Unidades: milimetros | +X = nariz, +Z = cima\n")
        f.write("# Gerado por gerar_aviao.py | importavel no FreeCAD\n")
        f.write("mtllib %s\n" % os.path.basename(MTL_PATH))
        off_v, off_vn = 1, 1
        for m in pecas:
            nrm = m.normais_vertice()
            f.write("\no %s\n" % m.nome)
            f.write("usemtl %s\n" % m.material)
            f.write("s 1\n")
            for x, y, z in m.verts:
                f.write("v %.4f %.4f %.4f\n" % (x, y, z))
            for nx, ny, nz in nrm:
                f.write("vn %.5f %.5f %.5f\n" % (nx, ny, nz))
            for face in m.faces:
                f.write("f " + " ".join("%d//%d" % (i + off_v, i + off_vn)
                                        for i in face) + "\n")
            off_v += len(m.verts)
            off_vn += len(nrm)


def main():
    pecas = construir_pecas()
    escrever_mtl()
    escrever_obj(pecas)

    nv = nf = 0
    mn, mx = [1e9] * 3, [-1e9] * 3
    print("Peca                                       Material                 Vert   Faces  Fechada  Volume(mm3)")
    print("-" * 111)
    for m in pecas:
        fechada, ruins = m.verificar_fechada()
        vol = m.volume_signed()
        assert fechada, "%s: %d arestas invalidas" % (m.nome, ruins)
        assert vol > 0, "%s: volume nao positivo (%.3f)" % (m.nome, vol)
        assert len({i for f in m.faces for i in f}) == len(m.verts), m.nome
        nv += len(m.verts)
        nf += len(m.faces)
        for x, y, z in m.verts:
            for c, val in enumerate((x, y, z)):
                mn[c] = min(mn[c], val)
                mx[c] = max(mx[c], val)
        print("%-42s %-24s %5d %6d     OK   %11.1f" %
              (m.nome, m.material, len(m.verts), len(m.faces), vol))
    print("-" * 111)
    dims = (mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2])
    print("Total: %d objetos, %d vertices, %d faces" % (len(pecas), nv, nf))
    print("Caixa envolvente (mm): X [%.1f, %.1f]  Y [%.1f, %.1f]  Z [%.1f, %.1f]" %
          (mn[0], mx[0], mn[1], mx[1], mn[2], mx[2]))
    print("Dimensoes (mm): comprimento %.1f, envergadura %.1f, altura %.1f" % dims)
    print("Dimensoes (m):  comprimento %.2f, envergadura %.2f, altura %.2f" %
          tuple(d / 1000.0 for d in dims))
    assert all(abs(d - alvo) <= 1.0 for d, alvo in zip(dims, (ALVO_X, ALVO_Y, ALVO_Z))), \
        "Envelope fora das proporcoes solicitadas"
    print("Proporcoes 4 m x 10 m x 1 m: OK")


if __name__ == "__main__":
    main()
