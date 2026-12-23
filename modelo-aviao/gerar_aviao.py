#!/usr/bin/env python3
"""Gera um modelo 3D (.obj + .mtl) de um aviao de madeira e plastico.

Inclui:
  - Exterior: fuselagem oca com abertura de cabine, asa, empenagem, carenagem,
    cone do nariz, helice, cabine transparente e trem de pouso;
  - Interior: piso, banco, piloto, painel com instrumentos, manche, pedais,
    parede de fogo, tanque e bateria;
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
        """Incorpora os vertices/faces de outra Malha nesta."""
        off = len(self.verts)
        self.verts.extend(outra.verts)
        self.faces.extend(tuple(i + off for i in f) for f in outra.faces)

    def loft(self, aneis, fechar_inicio=True, fechar_fim=True, ciclico=False):
        """Une aneis consecutivos de indices (mesmo comprimento) com quads."""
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
        """Remove vertices nao referenciados por nenhuma face."""
        usados = sorted({i for f in self.faces for i in f})
        remapa = {antigo: novo for novo, antigo in enumerate(usados)}
        self.verts = [self.verts[i] for i in usados]
        self.faces = [tuple(remapa[i] for i in f) for f in self.faces]

    def orientar_malha(self):
        """Orienta todas as faces de forma consistente e com normais para fora.

        Propagacao por adjacencia: faces vizinhas devem percorrer a aresta
        compartilhada em sentidos opostos. Funciona tambem para cascas ocas
        com aberturas (como a fuselagem com boca de cabine).
        """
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
        """Normais suaves ponderadas pela area de cada face."""
        acc = [[0.0, 0.0, 0.0] for _ in self.verts]
        for face in self.faces:
            p0 = self.verts[face[0]]
            for k in range(1, len(face) - 1):
                p1 = self.verts[face[k]]
                p2 = self.verts[face[k + 1]]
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
            ln = math.sqrt(n[0] ** 2 + n[1] ** 2 + n[2] ** 2)
            out.append((n[0] / ln, n[1] / ln, n[2] / ln) if ln > 1e-12
                       else (0.0, 0.0, 1.0))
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
    return (a[0] * f, a[1] * f, a[2] * f)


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


FUSELAGEM_CTRL = [
    (-125.0, 1.2, 1.6, -0.5), (-120.0, 3.0, 3.6, -0.5),
    (-110.0, 5.5, 6.5, -0.3), (-95.0, 8.5, 10.0, 0.0),
    (-75.0, 11.5, 13.2, 0.0), (-50.0, 14.0, 16.0, 0.0),
    (-20.0, 16.0, 18.0, 0.0), (10.0, 17.0, 19.0, 0.0),
    (40.0, 17.0, 19.0, 0.0), (65.0, 15.5, 17.2, -0.3),
    (85.0, 12.8, 14.0, -1.0), (100.0, 9.8, 10.5, -1.7),
    (110.0, 7.5, 8.0, -2.0),
]
EXPOente_FUSE = 2.3
CABINE_X0, CABINE_X1 = 42.0, 88.0


def fuselagem_secao(x):
    ry, rz, zc = catmull_rom(FUSELAGEM_CTRL, x)
    return max(ry, 0.4), max(rz, 0.4), zc


def superelipse(ry, rz, zc, t, expoente=EXPOente_FUSE):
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
    """Fecha um perfil com superficie superior + inferior a partir de func(xc)."""
    sup = [func(xc, +1) for xc in amostras]
    inf = [func(xc, -1) for xc in reversed(amostras)]
    loop = sup + inf
    # Remove vertice duplicado na borda de ataque (xc=0, espessura=0)
    if math.dist(loop[0], loop[-1]) < 1e-6:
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
    # indices: 0(-,-,-) 1(+,-,-) 2(-,+,-) 3(+,+,-) 4(-,-,+) 5(+,-,+) 6(-,+,+) 7(+,+,+)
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
    """Placa com furo de alivio (costela, nervura, anel, flange)."""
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
            p = soma(soma(soma(centro, u, ru), v, rv), eixo, axial)
            anel.append(m.v(*p))
        aneis.append(anel)
    m.loft(aneis, ciclico=True)
    return m


def anel_sobre_fuselagem(nome, material, x0, x1, dr_in, dr_out, n=36):
    """Anel/carenagem que acompanha a secao da fuselagem."""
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
# 1. Fuselagem oca com abertura da cabine (estrutura primaria de madeira)
# ---------------------------------------------------------------------------

def criar_fuselagem():
    m = Malha("Fuselagem_Madeira", "Madeira_Clara")
    r = 32
    xs = sorted(set([round(-125.0 + 4.0 * i, 4) for i in range(60)]
                    + [CABINE_X0, CABINE_X1, 110.0]))
    xs = [x for x in xs if -125.0 <= x <= 110.0]
    i0 = xs.index(CABINE_X0)
    i1 = xs.index(CABINE_X1)
    j_abertura = (5, 11)  # faces j=5..10 (topo da fuselagem)

    ext, ints = [], []
    for x in xs:
        ry, rz, zc = fuselagem_secao(x)
        w = min(2.0, 0.45 * ry, 0.45 * rz)
        ryi, rzi = ry - w, rz - w
        ext.append([m.v(x, *superelipse(ry, rz, zc, 2 * math.pi * j / r))
                    for j in range(r)])
        ints.append([m.v(x, *superelipse(ryi, rzi, zc, 2 * math.pi * j / r))
                     for j in range(r)])

    def na_abertura(i, j):
        return i0 <= i < i1 and j_abertura[0] <= j < j_abertura[1]

    # Cascas externa e interna (com a janela da cabine removida em ambas)
    for aneis in (ext, ints):
        for i in range(len(xs) - 1):
            for j in range(r):
                if na_abertura(i, j):
                    continue
                j2 = (j + 1) % r
                a, b = aneis[i], aneis[i + 1]
                m.f(a[j], a[j2], b[j2], b[j])
        # tampas de nariz e cauda
        for anel, invertido in ((aneis[0], True), (aneis[-1], False)):
            c = m.centro(anel)
            for j in range(r):
                if invertido:
                    m.f(c, anel[(j + 1) % r], anel[j])
                else:
                    m.f(c, anel[j], anel[(j + 1) % r])

    # Bordas (roda da abertura): ligam casca externa a interna
    ja, jb = j_abertura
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

ASA = dict(y_max=146.0, x_le_root=36.0, chord_root=68.0, x_sweep=0.055,
           chord_tip_ratio=0.58, z_root=13.5, dihedral=0.052,
           espessura=0.125, camber=0.03, raio_ponta=16.0)
ESTAB = dict(y_max=56.0, x_le_root=-90.0, chord_root=38.0, x_sweep=0.08,
             chord_tip_ratio=0.62, z_root=3.5, dihedral=0.02,
             espessura=0.11, camber=0.0, raio_ponta=9.0)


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
    return (max(chord, 1.2),
            cfg["x_le_root"] - cfg["x_sweep"] * ay,
            cfg["z_root"] + cfg["dihedral"] * ay,
            cfg["espessura"] * (1.0 - 0.15 * ay / cfg["y_max"]))


def recorte_ailerons(y):
    """Fração da corda ocupada pelo aileron (0 fora, ~0.22 na regiao)."""
    ay = abs(y)
    if ay <= 57.0 or ay >= 132.0:
        return 0.0
    if ay < 61.0:
        return 0.22 * (ay - 57.0) / 4.0
    if ay > 128.0:
        return 0.22 * (132.0 - ay) / 4.0
    return 0.22


def estacoes_span(y_max):
    ys = []
    y = -y_max
    while y < y_max - 1e-6:
        ys.append(y)
        y += 4.0
    ys.append(y_max)
    for s in (-1.0, 1.0):
        for d in (0.0, 1.0, 2.5, 5.0, 9.0, 14.0):
            ys.append(s * (y_max - d))
    # limites exatos dos ailerons
    for v in (-132.0, -128.0, -61.0, -57.0, 57.0, 61.0, 128.0, 132.0):
        if -y_max <= v <= y_max:
            ys.append(v)
    return sorted(set(round(v, 4) for v in ys if -y_max <= v <= y_max))


def criar_superficie_span(nome, material, cfg, xc_ini, xc_fim,
                          espessura_extra=1.0, corte_extra=0.0,
                          so_ailerons=False):
    """Loft de perfil NACA ao longo de Y, com recorte opcional da corda."""
    m = Malha(nome, material)
    aneis = []
    for y in estacoes_span(cfg["y_max"]):
        rec = recorte_ailerons(y) if so_ailerons else corte_extra
        a = max(xc_ini, rec)
        b = min(xc_fim, 1.0)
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


def criar_estabilizador_vertical(recorte=0.62):
    m = Malha("Estabilizador_Vertical_Madeira", "Madeira_Escura")
    zs = [0.0, 4.0, 5.9, 6.1, 8.0, 14.0, 20.0, 26.0, 32.0, 37.0, 41.0, 44.0, 46.0, 47.0]
    aneis = []
    for z in zs:
        u = z / 47.0
        chord = 43.0 * (1.0 - 0.45 * u)
        if u > 0.85:
            chord *= math.sqrt(max(0.02, 1.0 - ((u - 0.85) / 0.15) ** 2))
        chord = max(chord, 2.0)
        x_le = -83.0 - 21.0 * u
        esp = 0.10 * (1.0 - 0.35 * u)
        xc_fim = 1.0 if z <= 5.95 else recorte
        amostras = amostragem_cosseno(17, 0.0, xc_fim)

        def pt(xc, sinal):
            yt, _, _ = perfil_naca(xc, esp)
            return (x_le - xc * chord, sinal * yt * chord, z)

        aneis.append([m.v(*p) for p in loop_ar(amostras, pt)])
    m.loft(aneis)
    return m


def criar_leme():
    m = Malha("Leme_Madeira", "Madeira_Escura")
    zs = [6.1, 8.0, 14.0, 20.0, 26.0, 32.0, 37.0, 41.0, 44.0, 46.0, 47.0]
    aneis = []
    for z in zs:
        u = z / 47.0
        chord = max(43.0 * (1.0 - 0.45 * u), 2.0)
        if u > 0.85:
            chord *= math.sqrt(max(0.02, 1.0 - ((u - 0.85) / 0.15) ** 2))
        x_le = -83.0 - 21.0 * u
        esp = 0.10 * (1.0 - 0.35 * u)
        amostras = amostragem_cosseno(11, 0.62, 1.0)

        def pt(xc, sinal):
            yt, _, _ = perfil_naca(xc, esp)
            return (x_le - xc * chord, sinal * yt * chord, z)

        aneis.append([m.v(*p) for p in loop_ar(amostras, pt)])
    m.loft(aneis)
    return m


# ---------------------------------------------------------------------------
# 3. Exterior de plastico (cabine, nariz, helice, trem de pouso)
# ---------------------------------------------------------------------------

def criar_cabine():
    m = Malha("Cabine_Plastico", "Plastico_Transparente")
    x0, x1 = 39.0, 91.0
    n_arco = 18
    aneis = []
    k = 0
    while True:
        u = 0.025 + 0.95 * k / 28.0
        k += 1
        x = x0 + u * (x1 - x0)
        ry = 10.8 * (math.sin(math.pi * u) ** 0.65)
        rz = 16.0 * (math.sin(math.pi * u) ** 0.8)
        _, rz_fus, zc_fus = fuselagem_secao(x)
        # borda inferior da abertura (j=5 => 56,25 graus)
        z_borda = zc_fus + rz_fus * (math.sin(2 * math.pi * 5 / 32) ** (2 / EXPOente_FUSE))
        z_base = z_borda - 1.2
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
    estacoes = [(108.0, 8.2, 8.7), (110.0, 8.1, 8.5), (113.0, 7.6, 7.6),
                (117.0, 6.7, 6.7), (121.0, 5.3, 5.3), (125.0, 3.7, 3.7),
                (128.0, 2.0, 2.0), (130.0, 0.7, 0.7)]
    aneis = [[m.v(x, ry * math.cos(2 * math.pi * j / r),
                  -2.0 + rz * math.sin(2 * math.pi * j / r))
              for j in range(r)] for x, ry, rz in estacoes]
    m.loft(aneis)
    return m


def criar_cubo_helice():
    m = Malha("Cubo_Helice_Plastico", "Plastico_Preto")
    r = 20
    estacoes = [(128.0, 3.2), (129.0, 5.0), (134.0, 5.0), (136.0, 3.4)]
    aneis = [[m.v(x, rad * math.cos(2 * math.pi * j / r),
                  -2.0 + rad * math.sin(2 * math.pi * j / r))
              for j in range(r)] for x, rad in estacoes]
    m.loft(aneis)
    return m


def criar_helice():
    m = Malha("Helice_Plastico", "Plastico_Preto")
    n_perfil = 14
    raios = [4.0, 6.0, 9.0, 14.0, 19.0, 24.0, 28.0, 31.0, 33.0]
    for p in range(2):
        phi = p * math.pi
        er = (0.0, math.cos(phi), math.sin(phi))
        et = (0.0, -math.sin(phi), math.cos(phi))
        ea = (1.0, 0.0, 0.0)
        aneis = []
        for rad in raios:
            u = (rad - 4.0) / 29.0
            corda = max(1.2, 4.0 + 7.5 * math.sin(math.pi * (0.12 + 0.8 * u)) * (1.0 - 0.55 * u))
            esp = 1.9 * (1.0 - 0.65 * u)
            beta = math.radians(38.0 - 26.0 * u)
            e_corda = norm(soma(et, ea, math.tan(beta)))
            e_esp = norm(prod(er, e_corda))
            centro = soma((131.5, 0.0, -2.0), er, rad)
            anel = []
            for j in range(n_perfil):
                a = 2 * math.pi * j / n_perfil
                pt = soma(soma(centro, e_corda, 0.5 * corda * math.cos(a)),
                          e_esp, 0.5 * esp * math.sin(a))
                anel.append(m.v(*pt))
            aneis.append(anel)
        m.loft(aneis)
    return m


def criar_roda(nome, centro, raio=6.0, espessura=5.0, material="Plastico_Azul"):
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
# 4. Interior (cabine)
# ---------------------------------------------------------------------------

def criar_interior():
    p = []
    # Piso em madeira
    p.append(caixa("Piso_Cabine_Madeira", "Madeira_Escura",
                   (62.0, 0.0, -6.0), (46.0, 15.0, 1.6)))
    # Parede de fogo (plastico vermelho) separando cabine e motor
    p.append(placa_anular("Parede_Fogo_Plastico", "Plastico_Vermelho",
                          (90.0, 0.0, -1.0), (1, 0, 0), 10.3, 11.0,
                          3.0, 3.0, 1.4, n=24))
    # Banco (base + encosto)
    banco = Malha("Banco_Cabine_Plastico", "Plastico_Cinza")
    banco.juntar(caixa("", "", (58.0, 0.0, -4.0), (16.0, 13.0, 2.0)))
    enc = caixa("", "", (50.5, 0.0, 3.0), (2.0, 13.0, 14.0))
    banco.juntar(enc)
    p.append(banco)
    # Piloto simplificado (tronco + cabeca/ capacete)
    piloto = Malha("Piloto_Cabine_Plastico", "Plastico_Azul")
    piloto.juntar(caixa("", "", (57.0, 0.0, 3.0), (8.0, 8.0, 12.0)))
    piloto.juntar(esfera("", "", (57.0, 0.0, 11.5), 4.0, 10, 14))
    p.append(piloto)
    # Painel de instrumentos + 3 mostradores
    painel = Malha("Painel_Instrumentos_Plastico", "Plastico_Cinza")
    painel.juntar(caixa("", "", (83.0, 0.0, 2.0), (1.8, 15.0, 13.0)))
    p.append(painel)
    most = Malha("Mostradores_Plastico", "Plastico_Preto")
    for y in (-4.5, 0.0, 4.5):
        most.juntar(cilindro("", "", (81.9, y, 4.0), (80.3, y, 4.0), 2.0, 14))
    p.append(most)
    # Manche de comando
    manche = Malha("Manche_Comando_Plastico", "Plastico_Vermelho")
    manche.juntar(cilindro("", "", (73.0, 0.0, -5.2), (71.5, 0.0, 7.0), 0.9, 12))
    manche.juntar(esfera("", "", (71.5, 0.0, 7.5), 1.6, 8, 12))
    p.append(manche)
    # Pedais do leme (par)
    ped = Malha("Pedais_Leme_Plastico", "Plastico_Preto")
    for s in (-1.0, 1.0):
        ped.juntar(caixa("", "", (79.0, s * 4.0, -4.2), (2.2, 3.5, 2.0)))
        ped.juntar(cilindro("", "", (79.0, s * 4.0, -5.2), (79.0, s * 4.0, -7.5), 0.5, 8))
    p.append(ped)
    return p


# ---------------------------------------------------------------------------
# 5. Mecanismos
# ---------------------------------------------------------------------------

def criar_mecanismos():
    p = []
    # Bloco do motor + aletas de refrigeracao + dois cabeçotes
    motor = Malha("Bloco_Motor_Plastico", "Plastico_Cinza")
    motor.juntar(cilindro("", "", (91.5, 0.0, -2.0), (107.0, 0.0, -2.0), 6.2, 20))
    for x in (93.0, 95.5, 98.0, 100.5, 103.0, 105.5):
        motor.juntar(placa_anular("", "", (x, 0.0, -2.0), (1, 0, 0),
                                  7.8, 7.8, 3.0, 3.0, 0.8, n=20))
    for s in (-1.0, 1.0):
        motor.juntar(cilindro("", "", (99.0, s * 5.0, -2.0),
                              (99.0, s * 8.5, -2.0), 2.2, 12))
    p.append(motor)
    # Virabrequim / eixo da helice
    p.append(cilindro("Virabrequim_Helice_Plastico", "Plastico_Preto",
                      (101.0, 0.0, -2.0), (133.0, 0.0, -2.0), 2.2, 16))
    # Pinos duplos de retencao da helice (redundancia)
    pinos = Malha("Pinos_Retencao_Helice_Plastico", "Plastico_Vermelho")
    pinos.juntar(cilindro("", "", (131.0, -2.0, 1.0), (131.0, -2.0, -5.0), 0.65, 8))
    pinos.juntar(cilindro("", "", (133.0, 2.0, 1.0), (133.0, 2.0, -5.0), 0.65, 8))
    p.append(pinos)
    # Tanque de combustivel (abaixo do piso) e bateria
    p.append(caixa("Tanque_Combustivel_Plastico", "Plastico_Transparente",
                   (58.0, 0.0, -11.0), (34.0, 11.0, 4.5)))
    p.append(caixa("Bateria_Plastico", "Plastico_Preto",
                   (30.0, 0.0, -8.0), (11.0, 9.0, 5.0)))
    # Servos (dois para ailerons = redundancia, um para profundor, um para leme)
    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        p.append(caixa("Servo_Aileron_" + lado + "_Plastico", "Plastico_Vermelho",
                       (8.0, s * 17.0, 10.0), (7.0, 5.0, 5.0)))
        p.append(cilindro("Haste_Aileron_" + lado + "_Plastico", "Plastico_Cinza",
                          (8.0, s * 20.0, 11.0), (0.0, s * 62.0, 16.0), 0.7, 8))
    p.append(caixa("Servo_Profundor_Plastico", "Plastico_Vermelho",
                   (-52.0, 4.0, 5.0), (8.0, 4.0, 4.0)))
    p.append(caixa("Servo_Leme_Plastico", "Plastico_Vermelho",
                   (-52.0, -4.0, -3.0), (8.0, 4.0, 4.0)))
    # Pushrods duplicados (redundancia de comando)
    for s in (-1.0, 1.0):
        p.append(cilindro("Pushrod_Profundor_" + ("Direita" if s > 0 else "Esquerda")
                          + "_Plastico", "Plastico_Cinza",
                          (-55.0, s * 4.5, 5.0), (-115.0, s * 4.5, 5.0), 0.6, 8))
        p.append(cilindro("Pushrod_Leme_" + ("Direita" if s > 0 else "Esquerda")
                          + "_Plastico", "Plastico_Cinza",
                          (-55.0, s * 3.0, -3.5), (-112.0, s * 3.0, -3.5), 0.6, 8))
    # Dobradiças dos ailerons, profundor e leme
    dobr = Malha("Dobradicas_Controle_Plastico", "Plastico_Preto")
    for s in (-1.0, 1.0):
        for y in (65.0, 90.0, 120.0):
            chord, x_le, z0, _ = parametros_superficie(ASA, s * y)
            xc = 1.0 - recorte_ailerons(s * y)
            dobr.juntar(cilindro("", "", (x_le - xc * chord, s * y - 2.5, z0),
                                 (x_le - xc * chord, s * y + 2.5, z0), 0.8, 8))
    for y in (-42.0, -14.0, 14.0, 42.0):
        chord, x_le, z0, _ = parametros_superficie(ESTAB, y)
        dobr.juntar(cilindro("", "", (x_le - 0.58 * chord, y - 2.5, z0),
                             (x_le - 0.58 * chord, y + 2.5, z0), 0.8, 8))
    for z in (12.0, 26.0, 40.0):
        u = z / 47.0
        chord = 43.0 * (1.0 - 0.45 * u)
        x_hinge = -83.0 - 21.0 * u - 0.62 * chord
        dobr.juntar(cilindro("", "", (x_hinge, -2.5, z),
                             (x_hinge, 2.5, z), 0.8, 8))
    p.append(dobr)
    return p


# ---------------------------------------------------------------------------
# 6. Redundancia estrutural (madeira + reforcos de plastico)
# ---------------------------------------------------------------------------

def criar_redundancia():
    p = []
    # Duas longarinas por semiasa (principal + secundaria)
    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        long = Malha("Longarinas_Asa_" + lado + "_Madeira", "Madeira_Escura")
        for xc, a0, a1, h in ((0.28, 8.0, 138.0, 5.0), (0.65, 8.0, 120.0, 3.8)):
            pts = []
            for y in (s * a0, s * a1):
                chord, x_le, z0, _ = parametros_superficie(ASA, y)
                pts.append((x_le - xc * chord, y, z0))
            long.juntar(cilindro("", "", pts[0], pts[1], h / 2.0, 10))
        p.append(long)
        # Nervuras com furo de alivio distribuidas ao longo da asa
        nerv = Malha("Nervuras_Asa_" + lado + "_Madeira", "Madeira_Escura")
        for y in (22.0, 45.0, 70.0, 95.0, 118.0, 134.0):
            chord, x_le, z0, esp = parametros_superficie(ASA, s * y)
            nerv.juntar(placa_anular("", "", (x_le - 0.42 * chord, s * y, z0),
                                     (0, 1, 0), 0.40 * chord, 0.42 * chord * esp,
                                     0.13 * chord, 0.10 * chord * esp, 1.4, n=18))
        p.append(nerv)
        # Tirantes externos duplos (V) da fuselagem para a asa
        tir = Malha("Tirantes_Asa_" + lado + "_Madeira", "Madeira_Escura")
        origem = (18.0, s * 13.0, -11.0)
        for y in (74.0, 102.0):
            chord, x_le, z0, _ = parametros_superficie(ASA, s * y)
            tir.juntar(cilindro("", "", origem,
                                (x_le - 0.35 * chord, s * y, z0 - 2.0), 1.8, 10))
        p.append(tir)
        # Parafusos duplos de fixacao da asa na raiz
        paraf = Malha("Fixacao_Asa_" + lado + "_Plastico", "Plastico_Vermelho")
        for x in (22.0, 4.0):
            paraf.juntar(cilindro("", "", (x, s * 13.0, 14.0),
                                  (x, s * 19.0, 14.0), 1.5, 10))
        p.append(paraf)

    # Costelas (formers) e longarinas internas da fuselagem
    cost = Malha("Costelas_Fuselagem_Madeira", "Madeira_Escura")
    for x in (-100.0, -75.0, -45.0, -10.0, 20.0, 96.0):
        ry, rz, zc = fuselagem_secao(x)
        w = min(2.0, 0.45 * ry, 0.45 * rz)
        cost.juntar(placa_anular("", "", (x, 0.0, zc), (1, 0, 0),
                                 ry - w - 0.2, rz - w - 0.2,
                                 max(1.0, (ry - w) * 0.45),
                                 max(1.0, (rz - w) * 0.45), 1.5, n=24,
                                 expoente=EXPOente_FUSE))
    p.append(cost)
    stri = Malha("Longarinas_Fuselagem_Madeira", "Madeira_Escura")
    for t in (math.pi / 4, 3 * math.pi / 4, 5 * math.pi / 4, 7 * math.pi / 4):
        p0, p1 = [], []
        for x in (-105.0, 100.0):
            ry, rz, zc = fuselagem_secao(x)
            w = min(2.0, 0.45 * ry, 0.45 * rz)
            y, z = superelipse(ry - w - 0.8, rz - w - 0.8, zc, t)
            (p0 if x < 0 else p1).append((x, y, z))
        stri.juntar(cilindro("", "", p0[0], p1[0], 1.0, 8))
    p.append(stri)

    # Reforco duplo do trem de pouso (estrutura em V) + patim de cauda
    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        ref = Malha("Reforco_Trem_Pouso_" + lado + "_Plastico", "Plastico_Azul")
        ref.juntar(cilindro("", "", (4.0, s * 9.0, -14.0),
                            (28.0, s * 40.0, -47.0), 1.6, 10))
        ref.juntar(cilindro("", "", (33.0, s * 7.0, -13.0),
                            (28.0, s * 40.0, -47.0), 2.1, 12))
        p.append(ref)
    p.append(cilindro("Patim_Cauda_Plastico", "Plastico_Preto",
                      (-124.0, 0.0, -9.0), (-106.0, 0.0, -9.0), 1.3, 10))
    return p


# ---------------------------------------------------------------------------
# Montagem e exportacao
# ---------------------------------------------------------------------------

def construir_pecas():
    p = []
    p.append(criar_fuselagem())                       # casca oca com boca de cabine
    # Asa fixa (com recorte dos ailerons) + ailerons separados
    p.append(criar_superficie_span("Asa_Principal_Madeira", "Madeira_Clara",
                                   ASA, 0.0, 1.0, so_ailerons=True))
    for lado, s in (("Direito", 1.0), ("Esquerdo", -1.0)):
        # aileron: loft apenas na faixa de y do aileron
        m = Malha("Aileron_" + lado + "_Madeira", "Madeira_Escura")
        aneis = []
        ys = [round(57.0 + 1.0 * i, 3) for i in range(76)]
        seq = sorted([s * v for v in ys])
        for y in seq:
            rec = recorte_ailerons(y)
            chord, x_le, z0, esp = parametros_superficie(ASA, y)
            amostras = amostragem_cosseno(11, max(0.02, 1.0 - rec), 1.0)

            def pt(xc, sinal):
                yt, yc, _ = perfil_naca(xc, esp, ASA["camber"])
                return (x_le - xc * chord, y, z0 + (yc + sinal * yt) * chord)

            aneis.append([m.v(*q) for q in loop_ar(amostras, pt)])
        m.loft(aneis)
        p.append(m)
    # Estabilizador horizontal fixo + profundor
    p.append(criar_superficie_span("Estabilizador_Horizontal_Madeira",
                                   "Madeira_Escura", ESTAB, 0.0, 0.58))
    p.append(criar_superficie_span("Profundor_Madeira", "Madeira_Escura",
                                   ESTAB, 0.58, 1.0))
    p.append(criar_estabilizador_vertical())
    p.append(criar_leme())

    # Exterior de plastico
    p.append(anel_sobre_fuselagem("Anel_Motor_Plastico", "Plastico_Azul",
                                  94.0, 110.0, 0.3, 1.9))
    p.append(criar_cone_nariz())
    p.append(criar_cubo_helice())
    p.append(criar_helice())
    p.append(criar_cabine())

    # Trem de pouso principal e de cauda
    for lado, s in (("Direita", 1.0), ("Esquerda", -1.0)):
        p.append(cilindro("Suporte_Trem_Pouso_" + lado + "_Plastico",
                          "Plastico_Azul", (33.0, s * 7.0, -13.0),
                          (28.0, s * 40.0, -47.0), 2.1))
        centro = (28.0, s * 42.0, -50.0)
        p.append(toro("Pneu_" + lado + "_Plastico", "Plastico_Preto",
                      centro, 8.8, 3.6))
        p.append(criar_roda("Aro_" + lado + "_Plastico", centro))
        p.append(cilindro("Eixo_" + lado + "_Plastico", "Plastico_Preto",
                          (28.0, s * 42.0 - 4.5, -50.0),
                          (28.0, s * 42.0 + 4.5, -50.0), 1.4))
    p.append(cilindro("Suporte_Cauda_Plastico", "Plastico_Azul",
                      (-113.0, 0.0, -5.0), (-117.0, 0.0, -22.0), 1.5))
    p.append(toro("Pneu_Cauda_Plastico", "Plastico_Preto",
                  (-117.0, 0.0, -25.0), 4.4, 2.1))
    p.append(criar_roda("Aro_Cauda_Plastico", (-117.0, 0.0, -25.0),
                        raio=3.0, espessura=3.0))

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
        f.write("# Materiais do aviao de madeira e plastico\n")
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
        f.write("# Aviao de brinquedo em madeira e plastico (com interior, mecanismos e redundancia)\n")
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
                f.write("v %.5f %.5f %.5f\n" % (x, y, z))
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
        assert all(0 <= i < len(m.verts) for f in m.faces for i in f)
        nv += len(m.verts)
        nf += len(m.faces)
        for x, y, z in m.verts:
            for c, val in enumerate((x, y, z)):
                mn[c] = min(mn[c], val)
                mx[c] = max(mx[c], val)
        print("%-42s %-24s %5d %6d     OK   %10.1f" %
              (m.nome, m.material, len(m.verts), len(m.faces), vol))
    print("-" * 111)
    print("Total: %d objetos, %d vertices, %d faces" % (len(pecas), nv, nf))
    print("Caixa envolvente (mm): X [%.1f, %.1f]  Y [%.1f, %.1f]  Z [%.1f, %.1f]" %
          (mn[0], mx[0], mn[1], mx[1], mn[2], mx[2]))
    print("Dimensoes (mm): comprimento %.1f, envergadura %.1f, altura %.1f" %
          (mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]))


if __name__ == "__main__":
    main()
