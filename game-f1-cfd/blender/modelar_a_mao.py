# -*- coding: utf-8 -*-
"""
Modelagem À MÃO no Blender — F1 3GHz · CFD
================================================
Execute dentro do Blender (aba "Scripting" → abra este arquivo → Run Script),
ou por linha de comando:
    blender --background --python modelar_a_mao.py

O que ele faz, SEM nada procedural/aleatório:
  * Lê os perfis escritos à mão em ../js/data.js (seções [z, meia-largura, altura]
    de cada carro real: F1, Indy, GT e rua).
  * Constrói cada carroça com um "loft" pelas seções (mesma matemática do jogo),
    adiciona asas, rodas, halo (F1), cabine (GT/rua), barbatana e difusor
    posicionados à mão por categoria.
  * Cria a rede de NÓS do BeamNG (vértices das seções) numa coleção separada.
  * Exporta um .glb por carro em blender/exportados/ — pronto para Unreal,
    para o jogo (categoria MOD) ou para o FreeCAD gerar a malha do CFD.
"""
import bpy, os, re, math, sys

# --------------------------------------------------------------------------
# localizar o data.js do jogo (perfis à mão)
# --------------------------------------------------------------------------
def find_data_js():
    here = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
    for cand in (os.path.join(here, "..", "js", "data.js"),
                 os.path.join(here, "js", "data.js"),
                 os.path.join(os.getcwd(), "game-f1-cfd", "js", "data.js")):
        if os.path.exists(cand):
            return os.path.normpath(cand)
    raise FileNotFoundError("js/data.js não encontrado ao lado de blender/")

def balanced(text, start):
    """Retorna a substring [...] balanceada a partir de text[start]=='['."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "[": depth += 1
        elif text[i] == "]":
            depth -= 1
            if depth == 0: return text[start:i+1]
    return "[]"

def parse_cars(path):
    txt = open(path, encoding="utf-8").read()
    cars = []
    for block in txt.split("CARA({")[1:]:
        def field(pat, cast=str, default=""):
            m = re.search(pat, block)
            return cast(m.group(1)) if m else default
        pm = re.search(r"profile:\s*\[", block)
        if not pm: continue
        profile_txt = balanced(block, pm.end() - 1)
        profile = eval(profile_txt)  # só números/listas literais do próprio jogo
        cars.append(dict(
            cat=field(r"cat:'([^']+)'"), name=field(r"name:'([^']+)'"),
            team=field(r"team:'([^']+)'"), color=field(r"color:'([^']+)'"),
            accent=field(r"accent:'([^']+)'"), number=field(r"number:(\d+)", int, 0),
            length=field(r"length:([\d.]+)", float, 4.6),
            width=field(r"width:([\d.]+)", float, 2.0),
            height=field(r"height:([\d.]+)", float, 1.1),
            wheelbase=field(r"wheelbase:([\d.]+)", float, 2.7),
            wingF=field(r"wingF:([\d.]+)", float, 1.9),
            wingR=field(r"wingR:([\d.]+)", float, 1.2),
            profile=profile,
        ))
    return cars

# --------------------------------------------------------------------------
# materiais
# --------------------------------------------------------------------------
def make_mat(name, hexcolor, metallic=0.55, roughness=0.32):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes["Principled BSDF"]
    c = tuple(int(hexcolor[i:i+2], 16)/255.0 for i in (1, 3, 5))
    bsdf.inputs["Base Color"].default_value = (*c, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = 1.0
    return mat

def link_obj(obj, collection):
    collection.objects.link(obj)
    return obj

def add_box(name, dims, loc, mat, collection, rot=(0,0,0)):
    bpy.ops.mesh.primitive_cube_add(location=loc, rotation=rot)
    o = bpy.context.active_object; o.name = name; o.dimensions = dims
    bpy.ops.object.transform_apply(scale=True)
    if mat: o.data.materials.append(mat)
    for c in list(o.users_collection): c.objects.unlink(o)
    collection.objects.link(o)
    return o

def add_cylinder(name, radius, depth, loc, mat, collection, rot=(0,0,0)):
    bpy.ops.mesh.primitive_cylinder_add(radius=radius, depth=depth, location=loc, rotation=rot, vertices=24)
    o = bpy.context.active_object; o.name = name
    if mat: o.data.materials.append(mat)
    for c in list(o.users_collection): c.objects.unlink(o)
    collection.objects.link(o)
    return o

# --------------------------------------------------------------------------
# loft da carroceria pelas seções desenhadas à mão
# (anel de 9 pontos idêntico ao do jogo, em js/carModel.js)
# --------------------------------------------------------------------------
RING = [(-0.92,0.00),(-1.00,0.32),(-0.90,0.78),(-0.60,1.00),(0,1.06),
        (0.60,1.00),(0.90,0.78),(1.00,0.32),(0.92,0.00)]

def build_body(car, mat, collection):
    L, W, H = car["length"], car["width"], car["height"]
    y_bot = 0.055 if car["cat"] == "F1" else 0.09
    verts, faces = [], []
    for (zf, hwf, tf) in car["profile"]:
        z, hw, top = zf*L, hwf*W, tf*H
        for (xf, yf) in RING:
            verts.append((xf*hw, -z, y_bot + (top-y_bot)*yf))  # Blender: +Y=frente (exporta p/ -Z no glTF), Z=up
    R = len(RING)
    for s in range(len(car["profile"])-1):
        for r in range(R-1):
            a = s*R+r; b = a+R
            faces.append((a, b, b+1, a+1))
    # tampas
    def cap(sections_idx, flip):
        s = sections_idx
        idxs = [s*R+r for r in range(R)]
        cx = sum(verts[i][0] for i in idxs)/R; cy = sum(verts[i][1] for i in idxs)/R; cz = sum(verts[i][2] for i in idxs)/R
        ci = len(verts); verts.append((cx, cy, cz))
        for r in range(R-1):
            faces.append((ci, idxs[r+1], idxs[r]) if flip else (ci, idxs[r], idxs[r+1]))
    cap(0, False); cap(len(car["profile"])-1, True)
    mesh = bpy.data.meshes.new(car["name"] + "_body")
    mesh.from_pydata(verts, [], faces); mesh.update()
    obj = bpy.data.objects.new(car["name"] + " body", mesh)
    if mat: mesh.materials.append(mat)
    link_obj(obj, collection)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.object.shade_smooth()
    obj.select_set(False)
    return obj

def build_wheel(name, radius, width, mat, collection, parent, x, y):
    bpy.ops.mesh.primitive_cylinder_add(radius=radius, depth=width,
                                        location=(x, y, radius), rotation=(0, math.radians(90), 0), vertices=28)
    o = bpy.context.active_object; o.name = name
    o.data.materials.append(mat)
    for c in list(o.users_collection): c.objects.unlink(o)
    collection.objects.link(o)
    o.parent = parent
    return o

def halo_curve(car, mat, collection, parent):
    L, W, H = car["length"], car["width"], car["height"]
    pts = [(0,L*0.16,H*0.92),(W*0.20,L*0.10,H*0.88),(W*0.22,-L*0.06,H*0.84),
           (W*0.10,-L*0.18,H*0.90),(0,-L*0.20,H*0.94),(-W*0.10,-L*0.18,H*0.90),
           (-W*0.22,-L*0.06,H*0.84),(-W*0.20,-L*0.10,H*0.88),(0,L*0.16,H*0.92)]
    cu = bpy.data.curves.new("halo", 'CURVE'); cu.dimensions = '3D'; cu.bevel_depth = 0.035; cu.bevel_resolution = 3
    sp = cu.splines.new('BEZIER'); sp.bezier_points.add(len(pts)-1)
    for bp, co in zip(sp.bezier_points, pts):
        bp.co = co; bp.handle_left_type = bp.handle_right_type = 'AUTO'
    o = bpy.data.objects.new("halo", cu); cu.materials.append(mat)
    link_obj(o, collection); o.parent = parent
    return o

def build_car(car):
    coll = bpy.data.collections.new(f"{car['cat']} · {car['team']} · {car['name']}")
    bpy.context.scene.collection.children.link(coll)
    paint = make_mat(f"{car['name']} paint", car["color"])
    accent = make_mat(f"{car['name']} accent", car["accent"], 0.4, 0.35)
    carbon = make_mat(f"{car['name']} carbon", "#15171a", 0.35, 0.5)
    tire_m = make_mat(f"{car['name']} tire", "#111111", 0.0, 0.95)
    root = bpy.data.objects.new(car["name"], None)
    link_obj(root, coll)
    body = build_body(car, paint, coll); body.parent = root
    L, W, H, WB = car["length"], car["width"], car["height"], car["wheelbase"]
    cat = car["cat"]
    # assoalho + difusor
    add_box("floor", (W*0.92, L*0.86, 0.035), (0, 0, 0.055), carbon, coll).parent = root
    # asa dianteira
    if cat in ("F1", "INDY"):
        add_box("front_wing", (car["wingF"], 0.42, 0.04), (0, L*0.52, 0.07), carbon, coll).parent = root
        add_box("nose", (W*0.10, L*0.18, 0.07), (0, L*0.47, H*0.30), paint, coll).parent = root
    else:
        add_box("splitter", (W*0.98, L*0.12, 0.03), (0, L*0.52, 0.07), carbon, coll).parent = root
    # asa traseira (com flap)
    wing_y = H*(0.92 if cat=="F1" else 1.12 if cat=="GT" else 0.98)
    add_box("rear_wing_main", (car["wingR"], 0.30, 0.035), (0, -L*0.50, wing_y), carbon, coll).parent = root
    add_box("rear_wing_flap", (car["wingR"]*0.96, 0.16, 0.03), (0, -L*0.545, wing_y+0.05), accent, coll,
            rot=(math.radians(-30), 0, 0)).parent = root
    add_box("rear_pillar", (0.05, 0.10, H*0.42), (0, -L*0.47, H*0.66), carbon, coll).parent = root
    # halo / cabine
    if cat == "F1":
        halo_curve(car, carbon, coll, root)
    elif cat in ("GT", "RUA"):
        add_box("cabin_glass", (W*0.62, L*0.42, H*0.30), (0, -L*0.03, H*0.82),
                make_mat(f"{car['name']} glass", "#0e1a24", 0.1, 0.05), coll).parent = root
    # rodas nas 4 posições (distância entre eixos real do carro)
    r_wheel = 0.36 if cat == "F1" else 0.35 if cat == "INDY" else 0.34
    tire_w = 0.405 if cat == "F1" else 0.34
    for sx in (-1, 1):
        build_wheel("wheel_F", r_wheel, tire_w, tire_m, coll, root, sx*(W/2-tire_w/2), WB/2)
        build_wheel("wheel_R", r_wheel, tire_w, tire_m, coll, root, sx*(W/2-tire_w/2), -WB/2)
    # nós BeamNG (coleção filha com empties nas seções, para o soft-body)
    nodes_coll = bpy.data.collections.new("BeamNG nodes")
    coll.children.link(nodes_coll)
    for (zf, hwf, tf) in car["profile"]:
        bpy.ops.object.empty_add(type='PLAIN_AXES', location=(0, -zf*L, tf*H))
        n = bpy.context.active_object; n.name = "node"; n.empty_display_size = 0.08
        for c in list(n.users_collection): c.objects.unlink(n)
        nodes_coll.objects.link(n); n.parent = root
    root.select_set(True)
    bpy.context.view_layer.objects.active = root
    return coll

def main():
    # limpa a cena
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete(use_global=False)
    for coll in list(bpy.data.collections):
        if coll.name != "Collection":
            bpy.data.collections.remove(coll)
    cars = parse_cars(find_data_js())
    print(f"[F1 3GHz] {len(cars)} carros modelados à mão a partir de js/data.js")
    here = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
    outdir = os.path.join(here, "exportados")
    os.makedirs(outdir, exist_ok=True)
    for car in cars:
        coll = build_car(car)
        # seleciona só as peças deste carro e exporta o .glb
        bpy.ops.object.select_all(action='DESELECT')
        for o in coll.objects:
            o.select_set(True)
        fname = os.path.join(outdir, f"{car['cat']}_{car['name'].replace(' ','_').replace('/','-')}.glb")
        bpy.ops.export_scene.gltf(filepath=fname, export_format='GLB', use_selection=True)
        print("exportado:", fname)
    bpy.ops.object.select_all(action='DESELECT')
    print("[F1 3GHz] pronto — .glb em blender/exportados/ (Unreal, MOD do jogo, FreeCAD/CFD).")

main()
