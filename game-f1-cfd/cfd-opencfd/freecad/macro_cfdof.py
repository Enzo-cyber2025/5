# -*- coding: utf-8 -*-
"""
FreeCAD + CFDOF — malha do carro para o OpenFOAM
=================================================
Rode no FreeCAD (GUI: Macro → Macros… → executar, ou
    freecadcmd macro_cfdof.py
com a variável de ambiente CAR_NAME opcional, ex.: "Ferrari SF-25").

1) Lê o perfil À MÃO do carro em ../../../js/data.js (mesmas seções do jogo).
2) Constrói o sólido por loft (Part.makeLoft) das seções desenhadas à mão.
3) Grava  ../case/car.stl  e  ../case/car-info.json  (Cd/Cl alvo do mapa do jogo).
Depois, no workbench CFDOF (dentro do FreeCAD):
   - CfdOF → New case → importar ../case como base
   - Boundary: inlet 55 m/s | outlet 0 Pa | car = wall (no-slip)
   - Mesh: snappyHexMesh (dict já incluído em ../case/system/snappyHexMeshDict)
   - Turbulência: kOmegaSST · Solver: simpleFoam
   - Run → post-process: forceCoeffs no patch do carro → Cd/Cl por ângulo de asa
   - Cole os coeficientes nas linhas "aero map" de js/data.js (AERO_MAPS).
O resultado alimenta o CFD EM TEMPO REAL do jogo (js/cfd.js, computeAero).
"""
import os, re, json

RING = [(-0.92,0.00),(-1.00,0.32),(-0.90,0.78),(-0.60,1.00),(0,1.06),
        (0.60,1.00),(0.90,0.78),(1.00,0.32),(0.92,0.00)]

def balanced(text, start):
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "[": depth += 1
        elif text[i] == "]":
            depth -= 1
            if depth == 0: return text[start:i+1]
    return "[]"

def find_car():
    here = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
    candidates = [os.path.join(here, "..", "..", "js", "data.js"),
                  os.path.join(here, "..", "js", "data.js"),
                  os.path.join(os.getcwd(), "game-f1-cfd", "js", "data.js")]
    data_path = next((c for c in candidates if os.path.exists(c)), None)
    if not data_path:
        raise FileNotFoundError("js/data.js não encontrado (rode a partir de game-f1-cfd/)")
    txt = open(data_path, encoding="utf-8").read()
    wanted = os.environ.get("CAR_NAME", "Ferrari SF-25")
    for block in txt.split("CARA({")[1:]:
        m = re.search(r"name:'([^']+)'", block)
        if not m or m.group(1) != wanted: continue
        def f(pat, cast=str, default=""):
            mm = re.search(pat, block); return cast(mm.group(1)) if mm else default
        pm = re.search(r"profile:\s*\[", block)
        profile = eval(balanced(block, pm.end() - 1))
        return dict(name=wanted, cat=f(r"cat:'([^']+)'"), team=f(r"team:'([^']+)'"),
                    color=f(r"color:'([^']+)'"), length=f(r"length:([\d.]+)", float),
                    width=f(r"width:([\d.]+)", float), height=f(r"height:([\d.]+)", float),
                    cd=f(r"cd:([\d.]+)", float), clf=f(r"clf:([\d.]+)", float), clr=f(r"clr:([\d.]+)", float),
                    profile=profile)
    raise KeyError(f"carro '{wanted}' não está em js/data.js")

def build_car_solid(car):
    import FreeCAD as App
    import Part
    L, W, H = car["length"], car["width"], car["height"]
    y_bot = 0.055 if car["cat"] == "F1" else 0.09
    wires = []
    for (zf, hwf, tf) in car["profile"]:
        x = zf * L                       # FreeCAD: X = comprimento (frente em -X)
        hw, top = hwf * W, tf * H
        pts = []
        for (xf, yf) in RING:
            pts.append(App.Vector(x, xf*hw, y_bot + (top-y_bot)*yf))
        pts.append(pts[0])
        wires.append(Part.makePolygon(pts))
    solid = Part.makeLoft(wires, True, False)   # sólido pelas seções à mão
    return solid

def main():
    import FreeCAD as App
    import Mesh
    car = find_car()
    solid = build_car_solid(car)
    here = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
    case_dir = os.path.normpath(os.path.join(here, "..", "case"))
    os.makedirs(os.path.join(case_dir, "constant", "triSurface"), exist_ok=True)
    stl_path = os.path.join(case_dir, "constant", "triSurface", "car.stl")
    mesh = Mesh.Mesh(solid.tessellate(0.02))
    mesh.write(stl_path)
    info = dict(car=car["name"], team=car["team"], cat=car["cat"],
                length=car["length"], width=car["width"], height=car["height"],
                targetCd=car["cd"], targetClf=car["clf"], targetClr=car["clr"],
                stl="constant/triSurface/car.stl",
                note="Rode no CFDOF: inlet 55 m/s, kOmegaSST, snappyHexMesh; exporte forceCoeffs -> AERO_MAPS no jogo.")
    with open(os.path.join(case_dir, "car-info.json"), "w", encoding="utf-8") as fh:
        json.dump(info, fh, indent=2, ensure_ascii=False)
    doc = App.newDocument("CFD_car")
    obj = doc.addObject("Part::Feature", "CarBody")
    obj.Shape = solid
    doc.recompute()
    print(f"[CFDOF] {car['name']} -> {stl_path}")
    print("[CFDOF] Abra o workbench CFDOF, crie o case nesta pasta e rode o snappyHexMesh + simpleFoam.")

main()
