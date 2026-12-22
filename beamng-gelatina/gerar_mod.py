#!/usr/bin/env python3
"""Gera o mod "Bloco de Gelatina" para BeamNG.drive.

Escreve em mod/vehicles/bloco_gelatina/ os .jbeam, a malha .dae, os materiais, as
configuracoes (.pc) e os info*.json, e empacota tudo em bloco_gelatina.zip.
O controlador (lua/controller/gelatina.lua) e as fotos (.jpg) ja ficam na pasta.

Uso: python3 gerar_mod.py
"""

import json
import math
import random
import zipfile
from pathlib import Path

AQUI = Path(__file__).resolve().parent
PASTA_MOD = AQUI / "mod"
VEICULO = "bloco_gelatina"
PASTA = PASTA_MOD / "vehicles" / VEICULO
ZIP = AQUI / f"{VEICULO}.zip"
AUTOR = "Enzo-cyber2025"
ANO = 2026

DENSIDADE = 1000  # kg/m3: gelatina e quase toda agua

# lado em metros; nos = nos por aresta; frequencia = balanco lateral em Hz
# zero_cem = segundos de 0 a 100 km/h, medidos num simulador (o pequeno nao chega a 100)
TAMANHOS = {
    "pequeno": dict(
        nome="Pequeno", medida="20 x 20 x 20 cm", lado=0.2, nos=5, prefixo="p", frequencia=3.8,
        velMax=22, velRe=6, acel=5.5, potencia=90, freio=7.5, aderencia=0.75, raioMin=0.9,
        camera=1.3, voltaDeVolante=300, zero_cem=None, valor=50,
    ),
    "medio": dict(
        nome="M\u00e9dio", medida="1 x 1 x 1 m", lado=1.0, nos=5, prefixo="m", frequencia=1.6,
        velMax=50, velRe=12, acel=5.5, potencia=110, freio=7.5, aderencia=0.75, raioMin=3.2,
        camera=4.2, voltaDeVolante=360, zero_cem=5.7, valor=1500,
    ),
    "grande": dict(
        nome="Grande", medida="3 x 3 x 3 m", lado=3.0, nos=7, prefixo="g", frequencia=0.95,
        velMax=36, velRe=9, acel=4.5, potencia=60, freio=7, aderencia=0.72, raioMin=7.5,
        camera=10.5, voltaDeVolante=450, zero_cem=8.6, valor=27000,
    ),
}

# sabor -> (nome, cor base linear, opacidade)
SABORES = {
    "morango": ("Morango", (0.70, 0.012, 0.030), 0.66),
    "limao": ("Lim\u00e3o", (0.10, 0.52, 0.020), 0.62),
    "uva": ("Uva", (0.20, 0.012, 0.42), 0.70),
    "laranja": ("Laranja", (0.86, 0.20, 0.006), 0.62),
    "abacaxi": ("Abacaxi", (0.86, 0.56, 0.020), 0.56),
    "framboesa_azul": ("Framboesa azul", (0.010, 0.17, 0.66), 0.64),
}
SABOR_PADRAO = "morango"


def num(valor):
    """Numero curto, sem -0 nem zeros sobrando."""
    texto = f"{valor:.5f}".rstrip("0").rstrip(".")
    return "0" if texto in ("-0", "") else texto


# ---------------------------------------------------------------- estrutura


def grade(t):
    n, lado = t["nos"], t["lado"]
    h = lado / (n - 1)
    pos = {}
    for k in range(n):
        for j in range(n):
            for i in range(n):
                pos[(i, j, k)] = (-lado / 2 + i * h, -lado / 2 + j * h, k * h)
    return pos, h


def nome_no(t, ijk):
    return t["prefixo"] + "".join(str(c) for c in ijk)


def pesos(t):
    """Massa de cada no. Os da borda representam menos volume, mas nunca ficam leves demais."""
    n = t["nos"]
    bruto = {}
    for ijk in grade(t)[0]:
        parte = 1.0
        for c in ijk:
            if c in (0, n - 1):
                parte *= 0.5
        bruto[ijk] = 0.45 + 0.55 * parte
    massa = DENSIDADE * t["lado"] ** 3
    fator = massa / sum(bruto.values())
    return {ijk: valor * fator for ijk, valor in bruto.items()}


def vigas(t):
    """Barras entre nos, separadas por tipo.

    So com vizinhos, um bloco dobrado para dentro respeita todas as distancias e fica
    preso assim depois de uma batida; as barras "longa" (pulam um no) impedem isso.
    """
    n = t["nos"]
    grupos = {"eixo": [], "face": [], "volume": [], "longa": []}
    direcoes = [
        (dx, dy, dz)
        for dx in (-1, 0, 1) for dy in (-1, 0, 1) for dz in (-1, 0, 1)
        if (dz, dy, dx) > (0, 0, 0)
    ]
    for ijk in grade(t)[0]:
        for d in direcoes:
            outro = tuple(a + b for a, b in zip(ijk, d))
            if all(0 <= c < n for c in outro):
                tipo = ("eixo", "face", "volume")[sum(map(abs, d)) - 1]
                grupos[tipo].append((ijk, outro))
        for eixo in range(3):
            outro = tuple(c + (2 if q == eixo else 0) for q, c in enumerate(ijk))
            if outro[eixo] < n:
                grupos["longa"].append((ijk, outro))
    return grupos


def triangulos(t):
    """Casca externa, com a face da frente (sentido anti-horario) virada para fora."""
    n = t["nos"]
    tris = []
    for eixo in range(3):
        a, b = (eixo + 1) % 3, (eixo + 2) % 3
        for lado in (0, n - 1):
            for u in range(n - 1):
                for w in range(n - 1):
                    def no(du, dw):
                        c = [0, 0, 0]
                        c[eixo], c[a], c[b] = lado, u + du, w + dw
                        return tuple(c)
                    q = [no(0, 0), no(1, 0), no(1, 1), no(0, 1)]
                    if lado == 0:
                        q.reverse()
                    if (u + w) % 2 == 0:
                        tris += [(q[0], q[1], q[2]), (q[2], q[3], q[0])]
                    else:
                        tris += [(q[1], q[2], q[3]), (q[3], q[0], q[1])]
    return tris


def rigidez(t):
    """Mola e amortecimento das barras de eixo a partir do balanco desejado.

    Um bloco apoiado no chao balanca de lado com f = raiz(G/densidade) / (4 * lado),
    entao o modulo G sai da frequencia. Na grade, G vem das diagonais.
    """
    onda = 4 * t["lado"] * t["frequencia"]
    g = DENSIDADE * onda ** 2
    h = t["lado"] / (t["nos"] - 1)
    # G = (k_face + 4/3 k_volume) / h, com k_face = 0.45 k e k_volume = 0.2 k
    k = g * h / (PROPORCAO["face"] + 4 / 3 * PROPORCAO["volume"])
    amortecimento = 2 * AMORTECIMENTO / (2 * math.pi * t["frequencia"])
    return k, k * amortecimento


PROPORCAO = {"eixo": 0.7, "face": 0.45, "volume": 0.2, "longa": 0.35}
AMORTECIMENTO = 0.09  # fracao do critico no balanco lateral: balanca umas 3 ou 4 vezes e para


def linhas(itens, por_linha, recuo="        "):
    itens = list(itens)
    return "\n".join(
        recuo + " ".join(f"{x}," for x in itens[i:i + por_linha]) for i in range(0, len(itens), por_linha)
    )


def jbeam_tamanho(chave, t):
    n, lado = t["nos"], t["lado"]
    c, u = (n - 1) // 2, n - 1
    pos, h = grade(t)
    massa = pesos(t)
    k, d = rigidez(t)
    grupo = f"gelatina_{chave}"

    def no(*ijk):
        return '"' + nome_no(t, ijk) + '"'

    base_txt, nos_txt = [], []
    for ijk, p in pos.items():
        (nos_txt if ijk[2] else base_txt).append(f'["{nome_no(t, ijk)}", {num(p[0])}, {num(p[1])}, {num(p[2])}, {{"nodeWeight":{num(massa[ijk])}}}]')

    blocos_vigas = []
    titulos = {
        "eixo": "vizinhos em linha",
        "face": "diagonais das faces: seguram o balanco",
        "volume": "diagonais por dentro",
        "longa": "pulam um no: o bloco nao fica dobrado para dentro",
    }
    for tipo, pares in vigas(t).items():
        fator = PROPORCAO[tipo]
        blocos_vigas.append(
            f"        // {titulos[tipo]}\n"
            f'        {{"beamSpring":"$=$gel_firmeza*{num(k * fator)}", "beamDamp":"$=$gel_firmeza*{num(d * fator)}"}},\n'
            f'        {{"beamLimitSpring":"$=$gel_firmeza*{num(k * fator * LIMITE["mola"])}", "beamLimitDamp":"$=$gel_firmeza*{num(d * fator * LIMITE["amortecedor"])}"}},\n'
            + linhas((f'["{nome_no(t, a)}","{nome_no(t, b)}"]' for a, b in pares), 8)
        )

    tris = linhas((f'["{nome_no(t, a)}","{nome_no(t, b)}","{nome_no(t, e)}"]' for a, b, e in triangulos(t)), 6)

    # camera "capo": fica logo acima do topo, perto da frente
    peso_cam = num(DENSIDADE * lado ** 3 * 0.004)
    mola_cam, amort_cam = num(k * 1.2), num(d * 1.2)

    return f"""{{
// Bloco de Gelatina {t["nome"].lower()}: {t["medida"]}, {num(DENSIDADE * lado ** 3)} kg
// Arquivo gerado por gerar_mod.py
"{VEICULO}_{chave}": {{
    "information":{{
        "authors":"{AUTOR}",
        "name":"{t["nome"]} ({t["medida"]})",
        "value":{t["valor"]},
    }},
    "slotType" : "{VEICULO}_tamanho",
    "refNodes":[
        ["ref:", "back:", "left:", "up:", "leftCorner:", "rightCorner:"],
        [{no(c, c, 0)}, {no(c, u, 0)}, {no(u, c, 0)}, {no(c, c, c)}, {no(u, 0, 0)}, {no(0, 0, 0)}],
    ],
    "controller": [
        ["fileName"],
        ["gelatina"],
    ],
    // valores lidos por lua/controller/gelatina.lua
    "gelatina": {{
        "velMax":{t["velMax"]},           // m/s
        "velRe":{t["velRe"]},             // m/s
        "acel":{t["acel"]},               // m/s^2
        "potencia":"$=$gel_potencia*{t["potencia"]}",  // W por kg
        "freio":{t["freio"]},             // m/s^2
        "aderencia":"$=$gel_aderencia*{t["aderencia"]}",  // fracao da gravidade
        "raioMin":{t["raioMin"]},         // m
    }},
    "input": {{"steeringWheelLock":{t["voltaDeVolante"]}}},
    // sem barulho de plastico raspando; o resto do som de batida continua
    "sounds": {{"scrapePlastic":false, "scrapeMetal":false}},
    "cameraExternal":{{
        "distance":{t["camera"]},
        "distanceMin":{num(lado * 1.2)},
        "offset":{{"x":0, "y":0, "z":{num(lado * 0.55)}}},
        "fov":65,
    }},
    "cameraChase":{{
        "distance":{t["camera"]},
        "distanceMin":{num(lado * 1.2)},
        "defaultRotation":{{"x":0,"y":-14,"z":0}},
        "offset":{{"x":0, "y":0, "z":{num(lado * 0.8)}}},
        "fov":65,
    }},
    "camerasInternal":[
        ["type", "x", "y", "z", "fov", "id1:", "id2:", "id3:", "id4:", "id5:", "id6:"],
        {{"nodeWeight":{peso_cam}}},
        {{"collision":false, "selfCollision":false}},
        {{"beamSpring":{mola_cam}, "beamDamp":{amort_cam}, "beamDeform":"FLT_MAX", "beamStrength":"FLT_MAX"}},
        ["hood", 0, {num(-lado * 0.28)}, {num(lado * 1.16)}, 75, {no(0, 0, u)}, {no(u, 0, u)}, {no(0, c, u)}, {no(u, c, u)}, {no(c, 0, u - 1)}, {no(c, c, u - 1)}],
    ],
    "flexbodies": [
        ["mesh", "[group]:", "nonFlexMaterials"],
        ["{VEICULO}_{chave}", ["{grupo}"]],
        ["{VEICULO}_{chave}_bolhas", ["{grupo}"]],
    ],
    "nodes": [
        ["id", "posX", "posY", "posZ"],
        {{"collision":true, "selfCollision":false}},
        {{"nodeMaterial":"|NM_PLASTIC"}},
        {{"group":"{grupo}", "tag":"gelatina"}},
        // base: o atrito destes nos e trocado pelo controlador
        {{"frictionCoef":1, "slidingFrictionCoef":1}},
{linhas(base_txt, 3)}
        // resto do bloco: escorrega, para nao tropecar quando a base afunda num pouso forte
        {{"frictionCoef":{ATRITO_CORPO}, "slidingFrictionCoef":{ATRITO_CORPO}}},
{linhas(nos_txt, 3)}
        {{"group":"", "tag":""}},
    ],
    "beams": [
        ["id1:", "id2:"],
        // nunca quebra nem amassa: sempre volta a ser um cubo
        {{"beamStrength":"FLT_MAX", "beamDeform":"FLT_MAX"}},
        // muito espremida ou esticada, a gelatina endurece para nao virar do avesso
        {{"beamType":"|BOUNDED", "beamLongBound":{LIMITE["esticar"]}, "beamShortBound":{LIMITE["espremer"]}, "boundZone":{num(h * LIMITE["zona"])}}},
{chr(10).join(blocos_vigas)}
        {{"beamType":"|NORMAL"}},
    ],
    "triangles": [
        ["id1:","id2:","id3:"],
        {{"dragCoef":50, "liftCoef":10, "groundModel":"rubber"}},
        {{"group":"{grupo}"}},
{tris}
        {{"group":""}},
    ],
}},
}}
"""


ATRITO_CORPO = 0.3
LIMITE = dict(mola=12, amortecedor=2, esticar=0.6, espremer=0.4, zona=0.25)


def jbeam_principal():
    skins = []
    for chave, (nome, _, _) in SABORES.items():
        if chave == SABOR_PADRAO:
            continue
        skins.append(f""""{VEICULO}_sabor_{chave}": {{
    "information":{{
        "authors":"{AUTOR}",
        "name":"{nome}",
        "value":0,
    }},
    "slotType" : "paint_design",
    "skinName" : "{chave}",
}},""")
    return f"""{{
// Arquivo gerado por gerar_mod.py
"{VEICULO}": {{
    "information":{{
        "authors":"{AUTOR}",
        "name":"Bloco de Gelatina",
        "value":0,
    }},
    "slotType" : "main",
    "slots2": [
        ["name", "allowTypes", "denyTypes", "default", "description"],
        ["{VEICULO}_tamanho", ["{VEICULO}_tamanho"], [], "{VEICULO}_medio", "Tamanho", {{"coreSlot":true}}],
        ["paint_design", ["paint_design"], [], "", "Sabor"],
    ],
    "variables": [
        ["name", "type", "unit", "category", "default", "min", "max", "title", "description"],
        ["$gel_firmeza", "range", "%", "Gelatina", 1, 0.6, 2, "Firmeza", "Menos = mais mole e balancando mais", {{"minDis":60, "maxDis":200}}],
        ["$gel_potencia", "range", "%", "Gelatina", 1, 0.5, 3, "Pot\u00eancia", "For\u00e7a do motor", {{"minDis":50, "maxDis":300}}],
        ["$gel_aderencia", "range", "%", "Gelatina", 1, 0.4, 1.3, "Ader\u00eancia", "Quanto o bloco segura nas curvas", {{"minDis":40, "maxDis":130}}],
    ],
}},
{chr(10).join(skins)}
}}
"""


# ---------------------------------------------------------------- malha


def cubo_arredondado(lado, raio, divisoes=14, voltas=4):
    """Vertices, normais, uv e triangulos de um cubo com cantos arredondados, base em z=0."""
    meio = lado / 2
    plano = [-(meio - raio) + 2 * (meio - raio) * i / divisoes for i in range(divisoes + 1)]
    # parametros ao longo de uma aresta: parte curva, parte plana, parte curva
    curva = [raio * math.tan(math.radians(45) * i / voltas) for i in range(1, voltas + 1)]
    eixo = [-(meio - raio) - c for c in reversed(curva)] + plano + [(meio - raio) + c for c in curva]
    verts, normais, uvs, faces = [], [], [], []
    for e in range(3):
        a, b = (e + 1) % 3, (e + 2) % 3
        for sinal in (-1, 1):
            base = len(verts)
            for u in eixo:
                for w in eixo:
                    p = [0.0, 0.0, 0.0]
                    p[e], p[a], p[b] = sinal * meio, u, w
                    # aproxima do cubo interno e recua ate o raio
                    dentro = [max(-(meio - raio), min(meio - raio, x)) for x in p]
                    d = [x - y for x, y in zip(p, dentro)]
                    comp = math.sqrt(sum(x * x for x in d))
                    nrm = [x / comp for x in d]
                    q = [y + x * raio for x, y in zip(nrm, dentro)]
                    verts.append((q[0], q[1], q[2] + meio))
                    normais.append(tuple(nrm))
                    uvs.append(((u / lado) + 0.5, (w / lado) + 0.5))
            m = len(eixo)
            for i in range(m - 1):
                for j in range(m - 1):
                    q = [base + i * m + j, base + (i + 1) * m + j, base + (i + 1) * m + j + 1, base + i * m + j + 1]
                    if sinal < 0:
                        q.reverse()
                    faces += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
    return verts, normais, uvs, faces


def esfera(centro, raio, voltas=6, setores=8):
    verts, normais, uvs, faces = [], [], [], []
    for i in range(voltas + 1):
        fi = math.pi * i / voltas
        for j in range(setores + 1):
            te = 2 * math.pi * j / setores
            nrm = (math.sin(fi) * math.cos(te), math.sin(fi) * math.sin(te), math.cos(fi))
            verts.append(tuple(c + raio * x for c, x in zip(centro, nrm)))
            normais.append(nrm)
            uvs.append((j / setores, i / voltas))
    m = setores + 1
    for i in range(voltas):
        for j in range(setores):
            a, b, c, d = i * m + j, (i + 1) * m + j, (i + 1) * m + j + 1, i * m + j + 1
            if i < voltas - 1:
                faces.append((a, b, c))
            if i > 0:
                faces.append((a, c, d))
    return verts, normais, uvs, faces


def bolhas(lado, quantidade=34, semente=7):
    """Bolhinhas de ar presas dentro do bloco; deixam o balanco visivel por dentro."""
    sorteio = random.Random(semente)
    verts, normais, uvs, faces = [], [], [], []
    for _ in range(quantidade):
        raio = lado * sorteio.uniform(0.005, 0.016)
        margem = lado * 0.42
        centro = (
            sorteio.uniform(-margem, margem),
            sorteio.uniform(-margem, margem),
            lado / 2 + sorteio.uniform(-margem, margem),
        )
        v, n, t, f = esfera(centro, raio)
        base = len(verts)
        verts += v
        normais += n
        uvs += t
        faces += [tuple(base + i for i in tri) for tri in f]
    return verts, normais, uvs, faces


def malhas():
    saida = []
    for chave, t in TAMANHOS.items():
        saida.append((f"{VEICULO}_{chave}", VEICULO, cubo_arredondado(t["lado"], t["lado"] * 0.075)))
        saida.append((f"{VEICULO}_{chave}_bolhas", f"{VEICULO}_bolhas", bolhas(t["lado"])))
    return saida


def dae(lista):
    def fonte(ident, dados, eixos):
        plano = " ".join(num6(x) for linha in dados for x in linha)
        params = "".join(f'<param name="{e}" type="float"/>' for e in eixos)
        return (
            f'<source id="{ident}"><float_array id="{ident}-array" count="{len(dados) * len(eixos)}">{plano}</float_array>'
            f'<technique_common><accessor source="#{ident}-array" count="{len(dados)}" stride="{len(eixos)}">{params}</accessor></technique_common></source>'
        )

    materiais = sorted({m for _, m, _ in lista})
    geos, nos = [], []
    for nome, material, (verts, normais, uvs, faces) in lista:
        g = f"{nome}-mesh"
        indices = " ".join(f"{i} {i} {i}" for tri in faces for i in tri)
        geos.append(
            f'<geometry id="{g}" name="{nome}"><mesh>\n'
            + fonte(f"{g}-pos", verts, "XYZ") + "\n"
            + fonte(f"{g}-nrm", normais, "XYZ") + "\n"
            + fonte(f"{g}-uv", uvs, "ST") + "\n"
            + f'<vertices id="{g}-vtx"><input semantic="POSITION" source="#{g}-pos"/></vertices>\n'
            f'<triangles material="{material}-material" count="{len(faces)}">'
            f'<input semantic="VERTEX" source="#{g}-vtx" offset="0"/>'
            f'<input semantic="NORMAL" source="#{g}-nrm" offset="1"/>'
            f'<input semantic="TEXCOORD" source="#{g}-uv" offset="2" set="0"/>'
            f"<p>{indices}</p></triangles>\n</mesh></geometry>"
        )
        nos.append(
            f'<node id="{nome}" name="{nome}" type="NODE"><matrix sid="transform">1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1</matrix>'
            f'<instance_geometry url="#{g}" name="{nome}"><bind_material><technique_common>'
            f'<instance_material symbol="{material}-material" target="#{material}-material">'
            f'<bind_vertex_input semantic="UVMap" input_semantic="TEXCOORD" input_set="0"/></instance_material>'
            f"</technique_common></bind_material></instance_geometry></node>"
        )
    efeitos = "\n".join(
        f'<effect id="{m}-effect"><profile_COMMON><technique sid="common"><lambert><diffuse><color sid="diffuse">0.8 0.8 0.8 1</color></diffuse></lambert></technique></profile_COMMON></effect>'
        for m in materiais
    )
    mats = "\n".join(f'<material id="{m}-material" name="{m}"><instance_effect url="#{m}-effect"/></material>' for m in materiais)
    data = f"{ANO}-01-01T00:00:00"
    return f"""<?xml version="1.0" encoding="utf-8"?>
<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">
<asset><contributor><author>{AUTOR}</author><authoring_tool>gerar_mod.py</authoring_tool></contributor><created>{data}</created><modified>{data}</modified><unit name="meter" meter="1"/><up_axis>Z_UP</up_axis></asset>
<library_effects>
{efeitos}
</library_effects>
<library_materials>
{mats}
</library_materials>
<library_geometries>
{chr(10).join(geos)}
</library_geometries>
<library_visual_scenes><visual_scene id="Scene" name="Scene">
{chr(10).join(nos)}
</visual_scene></library_visual_scenes>
<scene><instance_visual_scene url="#Scene"/></scene>
</COLLADA>
"""


def num6(x):
    texto = f"{x:.6f}".rstrip("0").rstrip(".")
    return "0" if texto in ("-0", "") else texto


# ---------------------------------------------------------------- materiais e fichas


def material(nome, cor, opacidade):
    return {
        "name": nome,
        "mapTo": nome,
        "class": "Material",
        "Stages": [
            {
                "baseColorFactor": [*cor, 1],
                "clearCoatFactor": 1,
                "clearCoatRoughnessFactor": 0.03,
                "metallicFactor": 0,
                "opacityFactor": opacidade,
                "roughnessFactor": 0.12,
            },
            {}, {}, {},
        ],
        "activeLayers": 1,
        "alphaRef": 0,
        "castShadows": True,
        "dynamicCubemap": True,
        "materialTag0": "beamng",
        "materialTag1": "vehicle",
        "translucent": True,
        "translucentBlendOp": "PreMulAlpha",
        "translucentRecvShadows": True,
        "version": 1.5,
    }


def materiais():
    saida = {}
    for chave, (_, cor, opacidade) in SABORES.items():
        nome = VEICULO if chave == SABOR_PADRAO else f"{VEICULO}.skin.{chave}"
        saida[nome] = material(nome, cor, opacidade)
    nome = f"{VEICULO}_bolhas"
    saida[nome] = {
        "name": nome,
        "mapTo": nome,
        "class": "Material",
        "Stages": [
            {"baseColorFactor": [0.9, 0.82, 0.8, 1], "metallicFactor": 0, "roughnessFactor": 0.25},
            {}, {}, {},
        ],
        "activeLayers": 1,
        "castShadows": False,
        "dynamicCubemap": True,
        "materialTag0": "beamng",
        "materialTag1": "vehicle",
        "translucentBlendOp": "None",
        "version": 1.5,
    }
    return saida


def fichas():
    saida = {
        "info.json": {
            "Name": "Bloco de Gelatina",
            "Author": AUTOR,
            "Type": "Car",
            "Body Style": "Bloco",
            "Country": "Brazil",
            "Description": "Um bloco de gelatina que se dirige como um carro.",
            "Years": {"min": ANO, "max": ANO},
            "default_pc": "medio",
        }
    }
    for chave, t in TAMANHOS.items():
        ficha = {
            "Configuration": f"{t['nome']} ({t['medida']})",
            "Description": f"Gelatina de {t['medida']}, {num(DENSIDADE * t['lado'] ** 3)} kg.",
            "Config Type": "Custom",
            "Population": 0,  # nao aparece no transito: a IA do jogo nao dirige veiculo sem rodas
            "Value": t["valor"],
            "Weight": round(DENSIDADE * t["lado"] ** 3),
            "Top Speed": t["velMax"],
        }
        if t["zero_cem"]:
            ficha["0-100 km/h"] = t["zero_cem"]
        saida[f"info_{chave}.json"] = ficha
        saida[f"{chave}.pc"] = {
            "format": 2,
            "mainPartName": VEICULO,
            "model": VEICULO,
            "parts": {f"{VEICULO}_tamanho": f"{VEICULO}_{chave}", "paint_design": ""},
            "vars": {},
        }
    return saida


def escrever(nome, texto):
    destino = PASTA / nome
    destino.parent.mkdir(parents=True, exist_ok=True)
    destino.write_text(texto, encoding="utf-8", newline="\n")


def gerar():
    escrever(f"{VEICULO}.jbeam", jbeam_principal())
    for chave, t in TAMANHOS.items():
        escrever(f"{VEICULO}_{chave}.jbeam", jbeam_tamanho(chave, t))
    escrever(f"{VEICULO}.dae", dae(malhas()))
    escrever("main.materials.json", json.dumps(materiais(), indent=2, ensure_ascii=False) + "\n")
    for nome, dados in fichas().items():
        escrever(nome, json.dumps(dados, indent=2, ensure_ascii=False) + "\n")


def empacotar():
    arquivos = sorted(p for p in PASTA_MOD.rglob("*") if p.is_file())
    with zipfile.ZipFile(ZIP, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in arquivos:
            info = zipfile.ZipInfo(p.relative_to(PASTA_MOD).as_posix(), (ANO, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, p.read_bytes())
    return arquivos


if __name__ == "__main__":
    gerar()
    arquivos = empacotar()
    print(f"{ZIP.name}: {len(arquivos)} arquivos, {ZIP.stat().st_size / 1024:.0f} KB")
