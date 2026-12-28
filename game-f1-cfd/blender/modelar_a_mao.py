# -*- coding: utf-8 -*-
"""
Modelagem À MÃO no Blender — F1 3GHz · CFD
================================================
Execute dentro do Blender (aba "Scripting" → abra este arquivo → Run Script),
ou por linha de comando (é assim que o GitHub Actions roda, em lote):
    blender --background --factory-startup --python modelar_a_mao.py -- \
        --categories F1,GT --quality ultra --output-dir /caminho/saida
Sem argumentos: todos os carros, qualidade ultra, saída em blender/exportados/.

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
def make_mat(name, hexcolor, metallic=0.55, roughness=0.32, emissive=None, emissive_strength=2.0):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes["Principled BSDF"]
    c = tuple(int(hexcolor[i:i+2], 16)/255.0 for i in (1, 3, 5))
    bsdf.inputs["Base Color"].default_value = (*c, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if emissive is not None:
        ec = tuple(int(emissive[i:i+2], 16)/255.0 for i in (1, 3, 5))
        for key in ("Emission Color", "Emission"):
            if key in bsdf.inputs:
                bsdf.inputs[key].default_value = (*ec, 1.0)
                break
        if "Emission Strength" in bsdf.inputs:
            bsdf.inputs["Emission Strength"].default_value = emissive_strength
    if "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = 1.0
    if "Clearcoat" in bsdf.inputs:  # Blender < 4.0
        bsdf.inputs["Clearcoat"].default_value = 1.0
    return mat

# ---- qualidade da malha (CLI --quality) ----
QUALITY = "ultra"
SECTION_SUBDIV = 5      # interpolações entre seções à mão (ultra)
BEVEL_SEGMENTS = 3

def add_bevel(obj, width, segments=None):
    if width is None or width <= 0:
        return obj
    mod = obj.modifiers.new("BevelRealista", 'BEVEL')
    mod.width = width
    mod.segments = BEVEL_SEGMENTS if segments is None else segments
    mod.limit_method = 'ANGLE'
    try:
        mod.angle_limit = math.radians(35)
    except Exception:
        pass
    return obj

def smooth_mesh(obj, subsurf_levels=0):
    if obj is not None and obj.type == 'MESH':
        for poly in obj.data.polygons:
            poly.use_smooth = True
        if subsurf_levels > 0:
            mod = obj.modifiers.new("SubdivRealista", 'SUBSURF')
            mod.levels = subsurf_levels
            mod.render_levels = subsurf_levels
    return obj

def link_obj(obj, collection):
    collection.objects.link(obj)
    return obj

def add_box(name, dims, loc, mat, collection, rot=(0,0,0), bevel=True):
    bpy.ops.mesh.primitive_cube_add(location=loc, rotation=rot)
    o = bpy.context.active_object; o.name = name; o.dimensions = dims
    bpy.ops.object.transform_apply(scale=True)
    if mat: o.data.materials.append(mat)
    for c in list(o.users_collection): c.objects.unlink(o)
    collection.objects.link(o)
    if bevel:
        add_bevel(o, min(0.024, min(dims) * 0.30))
    return o

def add_cylinder(name, radius, depth, loc, mat, collection, rot=(0,0,0), vertices=None):
    bpy.ops.mesh.primitive_cylinder_add(radius=radius, depth=depth, location=loc, rotation=rot,
                                        vertices=vertices or (48 if QUALITY == "ultra" else 24))
    o = bpy.context.active_object; o.name = name
    if mat: o.data.materials.append(mat)
    for c in list(o.users_collection): c.objects.unlink(o)
    collection.objects.link(o)
    smooth_mesh(o)
    add_bevel(o, min(0.018, min(radius, depth) * 0.35), segments=2)
    return o

# --------------------------------------------------------------------------
# loft da carroceria pelas seções desenhadas à mão
# As seções à mão são INTERPOLADAS (Catmull-Rom) entre si e o anel transversal
# ganha pontos à mão mais finos na qualidade ultra -> malha suave e detalhada,
# sem inventar forma nova: a silhueta continua sendo o perfil escrito à mão.
# --------------------------------------------------------------------------
RING_PREVIEW = [(-0.92,0.00),(-1.00,0.32),(-0.90,0.78),(-0.60,1.00),(0,1.06),
        (0.60,1.00),(0.90,0.78),(1.00,0.32),(0.92,0.00)]
# anel fechado (16 pontos): sai do centro da barriga, sobe o lado, cruza o topo
# e volta pelo centro — a última aresta fecha o assoalho da seção.
RING_ULTRA = [(0,0.00),(-0.62,0.00),(-0.90,0.07),(-1.00,0.28),(-0.97,0.52),
        (-0.89,0.75),(-0.70,0.92),(-0.40,1.02),(0,1.07),(0.40,1.02),
        (0.70,0.92),(0.89,0.75),(0.97,0.52),(1.00,0.28),(0.90,0.07),(0.62,0.00)]

def _cr(p0, p1, p2, p3, tt):
    t2 = tt * tt; t3 = t2 * tt
    return 0.5 * ((2 * p1) + (-p0 + p2) * tt
                  + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2
                  + (-p0 + 3 * p1 - 3 * p2 + p3) * t3)

def interpolated_profile(profile, subdiv):
    if subdiv <= 1 or len(profile) < 3:
        return list(profile)
    ext = [profile[0]] + list(profile) + [profile[-1]]
    out = []
    for i in range(len(profile) - 1):
        for s in range(subdiv):
            tt = s / subdiv
            out.append([_cr(ext[i][k], ext[i+1][k], ext[i+2][k], ext[i+3][k], tt) for k in range(3)])
    out.append(list(profile[-1]))
    return out

def ring_template():
    return RING_ULTRA if QUALITY == "ultra" else RING_PREVIEW

def build_body(car, mat, collection):
    L, W, H = car["length"], car["width"], car["height"]
    y_bot = 0.055 if car["cat"] == "F1" else 0.09
    ring = ring_template()
    profile = interpolated_profile(car["profile"], SECTION_SUBDIV)
    verts, faces = [], []
    for (zf, hwf, tf) in profile:
        z, hw, top = zf * L, hwf * W, tf * H
        for (xf, yf) in ring:
            verts.append((xf * hw, -z, y_bot + (top - y_bot) * yf))  # Blender: +Y=frente (exporta p/ -Z no glTF), Z=up
    R = len(ring)
    for s in range(len(profile) - 1):
        for r in range(R):
            r2 = (r + 1) % R
            a, b = s * R + r, (s + 1) * R + r
            a2, b2 = s * R + r2, (s + 1) * R + r2
            faces.append((a, b, b2, a2))
    def cap(section_idx, flip):
        idxs = [section_idx * R + r for r in range(R)]
        cx = sum(verts[i][0] for i in idxs) / R
        cy = sum(verts[i][1] for i in idxs) / R
        cz = sum(verts[i][2] for i in idxs) / R
        ci = len(verts); verts.append((cx, cy, cz))
        for r in range(R):
            a_, b_ = idxs[r], idxs[(r + 1) % R]
            faces.append((ci, b_, a_) if flip else (ci, a_, b_))
    cap(0, False); cap(len(profile) - 1, True)
    mesh = bpy.data.meshes.new(car["name"] + "_body")
    mesh.from_pydata(verts, [], faces); mesh.update()
    obj = bpy.data.objects.new(car["name"] + " body", mesh)
    if mat: mesh.materials.append(mat)
    link_obj(obj, collection)
    smooth_mesh(obj, subsurf_levels=(1 if QUALITY == "ultra" else 0))
    return obj

def add_prism(name, points_yz, thickness, mat, collection, parent):
    """Prisma fino no plano (Y,Z) — barbatana de tubarão e placas de asa desenhadas à mão."""
    h = thickness / 2
    verts = [(-h, y, z) for (y, z) in points_yz] + [(h, y, z) for (y, z) in points_yz]
    n = len(points_yz)
    faces = [tuple(range(n - 1, -1, -1)), tuple(range(n, 2 * n))]
    for i in range(n):
        j = (i + 1) % n
        faces.append((i, j, j + n, i + n))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces); mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    if mat: mesh.materials.append(mat)
    link_obj(obj, collection)
    obj.parent = parent
    add_bevel(obj, min(0.008, thickness * 0.3), segments=2)
    return obj

def build_wheel(name, radius, width, mats, collection, parent, x, y, side_sign):
    """Roda detalhada à mão: pneu + aro + disco de freio + 5 raios + cubo."""
    cz = radius
    tire = add_cylinder(name + "_tire", radius, width, (x, y, cz), mats["tire"], collection,
                        rot=(0, math.radians(90), 0))
    rim = add_cylinder(name + "_rim", radius * 0.58, width * 1.04, (x, y, cz), mats["rim"], collection,
                       rot=(0, math.radians(90), 0))
    disc = add_cylinder(name + "_brake", radius * 0.40, width * 0.30, (x, y, cz), mats["carbon"], collection,
                        rot=(0, math.radians(90), 0))
    hub = add_cylinder(name + "_hub", radius * 0.16, width * 1.16, (x, y, cz), mats["carbon"], collection,
                       rot=(0, math.radians(90), 0))
    # raios na face externa (dimensões: X=largura, Y/Z=plano da roda)
    face_x = x + side_sign * (width * 0.53)
    for i in range(5):
        spoke = add_box(name + f"_spoke{i}", (0.022, radius * 1.04, radius * 0.15),
                        (face_x, y, cz), mats["rim"], collection,
                        rot=(math.radians(i * 36), 0, 0), bevel=False)
        spoke.parent = parent
    for part in (tire, rim, disc, hub):
        part.parent = parent
    return tire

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
    rim_m = make_mat(f"{car['name']} rim", "#b8bcc2", 0.9, 0.25)
    glass_m = make_mat(f"{car['name']} glass", "#0e1a24", 0.1, 0.05)
    dark_m = make_mat(f"{car['name']} dark", "#0a0a0c", 0.1, 0.85)
    head_m = make_mat(f"{car['name']} headlight", "#222222", 0.2, 0.3, emissive="#fff2cc", emissive_strength=2.5)
    tail_m = make_mat(f"{car['name']} taillight", "#220000", 0.2, 0.4, emissive="#ff2020", emissive_strength=2.0)
    wheel_mats = {"tire": tire_m, "rim": rim_m, "carbon": carbon}
    root = bpy.data.objects.new(car["name"], None)
    link_obj(root, coll)
    body = build_body(car, paint, coll); body.parent = root
    L, W, H, WB = car["length"], car["width"], car["height"], car["wheelbase"]
    cat = car["cat"]
    is_f1 = cat == "F1"; is_indy = cat == "INDY"; is_gt = cat == "GT"
    # Blender: +Y = frente, -Y = trás, X = lateral, Z = cima.
    # assoalho + difusor com escoras
    add_box("floor", (W*0.92, L*0.86, 0.035), (0, 0, 0.055), carbon, coll).parent = root
    add_box("diffuser", (W*0.62, L*0.16, 0.02), (0, -L*0.44, 0.16), dark_m, coll,
            rot=(math.radians(24), 0, 0)).parent = root
    for i in range(-2, 3):
        add_box("diffuser_strake", (0.02, L*0.15, 0.13), (i*W*0.11, -L*0.45, 0.15), dark_m, coll,
                rot=(math.radians(24), 0, 0)).parent = root
    # ---- asa dianteira / splitter ----
    if cat in ("F1", "INDY"):
        add_box("front_wing", (car["wingF"], 0.42, 0.04), (0, L*0.52, 0.07), carbon, coll).parent = root
        add_box("front_wing_flap", (car["wingF"]*0.94, 0.20, 0.025), (0, L*0.565, 0.12), paint, coll,
                rot=(math.radians(-12), 0, 0)).parent = root
        for sx in (-1, 1):
            add_box("front_endplate", (0.025, 0.55, 0.18), (sx*car["wingF"]/2, L*0.52, 0.12), accent, coll).parent = root
        add_box("nose", (W*0.10, L*0.18, 0.07), (0, L*0.47, H*0.30), paint, coll).parent = root
    elif is_gt:
        add_box("splitter", (W*0.98, L*0.12, 0.03), (0, L*0.52, 0.07), carbon, coll).parent = root
        for sx in (-1, 1):
            add_box("canard", (0.28, 0.34, 0.02), (sx*W*0.52, L*0.42, H*0.30), carbon, coll,
                    rot=(0, 0, sx * -0.35)).parent = root
    else:  # RUA
        add_box("splitter", (W*0.95, L*0.10, 0.03), (0, L*0.52, 0.08), carbon, coll).parent = root
    # ---- asa traseira: plano + 3 segmentos de flap + endplates + suportes ----
    wing_z = H * (0.92 if is_f1 else 1.12 if is_gt else 0.98)
    add_box("rear_wing_main", (car["wingR"], 0.30, 0.035), (0, -L*0.50, wing_z), carbon, coll).parent = root
    for i in (-1, 0, 1):
        add_box("rear_wing_flap", (car["wingR"]*0.30, 0.17, 0.025),
                (i * car["wingR"] * 0.33, -L*0.555, wing_z + 0.05),
                accent if cat in ("GT", "RUA") else paint, coll,
                rot=(math.radians(-28), 0, 0)).parent = root
    for sx in (-1, 1):
        add_box("rear_endplate", (0.025, 0.48, 0.22), (sx*car["wingR"]/2, -L*0.52, wing_z), accent, coll).parent = root
    if is_gt:
        for sx in (-1, 1):  # pescoço de cisne
            add_box("swan_neck", (0.045, 0.09, H*0.34), (sx*W*0.18, -L*0.44, H*0.92), carbon, coll,
                    rot=(math.radians(20), 0, 0)).parent = root
    elif cat == "RUA":
        for sx in (-1, 1):
            add_box("rear_pillar", (0.04, 0.08, H*0.20), (sx*W*0.20, -L*0.46, H*0.86), carbon, coll).parent = root
    else:
        add_box("rear_pillar", (0.05, 0.10, H*0.42), (0, -L*0.47, H*0.66), carbon, coll).parent = root
    # ---- cockpit / cabine por categoria ----
    if is_f1 or is_indy:
        add_box("cockpit_tub", (W*0.36, L*0.30, H*0.20), (0, -L*0.02, H*0.62), dark_m, coll).parent = root
        bpy.ops.mesh.primitive_uv_sphere_add(segments=32, ring_count=16, radius=0.145,
                                             location=(0, -L*0.02, H*0.80))
        helmet = bpy.context.active_object; helmet.name = "helmet"
        helmet.data.materials.append(accent)
        for c in list(helmet.users_collection): c.objects.unlink(helmet)
        coll.objects.link(helmet); smooth_mesh(helmet); helmet.parent = root
        if is_f1:
            halo_curve(car, carbon, coll, root)
            add_prism("shark_fin", [(-L*0.08, H*0.80), (-L*0.30, H*1.02), (-L*0.47, H*0.96), (-L*0.49, H*0.66)],
                      0.025, paint, coll, root)
            add_box("t_cam", (0.16, 0.05, 0.03), (0, -L*0.02, H*1.0), accent, coll).parent = root
            add_box("rain_light", (0.10, 0.03, 0.14), (0, -L*0.515, H*0.62), tail_m, coll).parent = root
        else:
            add_box("aeroscreen", (W*0.34, 0.03, H*0.30), (0, L*0.13, H*0.92), glass_m, coll,
                    rot=(math.radians(28), 0, 0)).parent = root
            add_prism("shark_fin", [(-L*0.10, H*0.78), (-L*0.34, H*0.98), (-L*0.48, H*0.90), (-L*0.48, H*0.64)],
                      0.025, paint, coll, root)
        for sx in (-1, 1):  # sidepods + bocas + espelhos
            pod_w = W*0.20 if is_f1 else W*0.18
            add_box("sidepod", (pod_w, L*0.34, H*0.34 if is_f1 else H*0.26),
                    (sx*W*0.42, -L*0.10, H*0.34 if is_f1 else H*0.32), paint, coll).parent = root
            if is_f1:
                add_box("sidepod_inlet", (W*0.16, 0.03, H*0.20), (sx*W*0.435, L*0.075, H*0.36), dark_m, coll).parent = root
            add_box("mirror_stalk", (0.03, 0.12, 0.03), (sx*W*0.26, L*0.14, H*0.86), carbon, coll).parent = root
            add_box("mirror", (0.05, 0.12, 0.07), (sx*W*0.27, L*0.14, H*0.88), carbon, coll).parent = root
    elif cat in ("GT", "RUA"):
        add_box("cabin_glass", (W*0.62, L*0.42, H*0.30), (0, -L*0.03, H*0.82), glass_m, coll).parent = root
        add_cylinder("antenna", 0.008, 0.18, (W*0.15, -L*0.05, H*1.02), carbon, coll).parent = root
        add_cylinder("exhaust", 0.045, 0.18, (0, -L*0.505, H*0.45), rim_m, coll,
                     rot=(math.radians(90), 0, 0)).parent = root
        for sx in (-1, 1):
            add_box("headlight", (W*0.20, 0.03, 0.07), (sx*W*0.30, L*0.495, H*0.52), head_m, coll).parent = root
        add_box("taillight", (W*0.78, 0.03, 0.06), (0, -L*0.50, H*0.62), tail_m, coll).parent = root
        if is_gt:
            add_box("gt_headlight_low", (W*0.30, 0.03, 0.05), (0, L*0.505, H*0.34), head_m, coll).parent = root
            for sx in (-1, 1):
                add_box("rear_fender", (W*0.16, L*0.30, H*0.36), (sx*W*0.44, -L*0.08, H*0.38), paint, coll).parent = root
    # ---- rodas detalhadas nas 4 posições (entre-eixos real do carro) ----
    r_wheel = 0.36 if is_f1 else 0.35 if is_indy else 0.34
    tire_w = 0.405 if is_f1 else 0.34
    outset = 0.03 if is_f1 else 0.0
    for sx in (-1, 1):
        x = sx * (W/2 - tire_w/2 + outset)
        build_wheel("wheel_F", r_wheel, tire_w, wheel_mats, coll, root, x, WB/2, sx)
        build_wheel("wheel_R", r_wheel, tire_w, wheel_mats, coll, root, x, -WB/2, sx)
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

def parse_cli_args():
    argv = sys.argv
    raw = argv[argv.index("--") + 1:] if "--" in argv else []
    opts = {"categories": None, "quality": "ultra", "output_dir": None}
    i = 0
    while i < len(raw):
        a = raw[i]
        if a == "--categories" and i + 1 < len(raw):
            opts["categories"] = {c.strip().upper() for c in raw[i + 1].split(",") if c.strip()}
            i += 2
        elif a == "--quality" and i + 1 < len(raw):
            opts["quality"] = raw[i + 1].strip().lower()
            i += 2
        elif a == "--output-dir" and i + 1 < len(raw):
            opts["output_dir"] = raw[i + 1]
            i += 2
        else:
            i += 1
    return opts

def main():
    global QUALITY, SECTION_SUBDIV, BEVEL_SEGMENTS
    opts = parse_cli_args()
    QUALITY = "preview" if opts["quality"] == "preview" else "ultra"
    SECTION_SUBDIV = 2 if QUALITY == "preview" else 5
    BEVEL_SEGMENTS = 1 if QUALITY == "preview" else 3
    # limpa a cena
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete(use_global=False)
    for coll in list(bpy.data.collections):
        if coll.name != "Collection":
            bpy.data.collections.remove(coll)
    cars = parse_cars(find_data_js())
    if opts["categories"]:
        cars = [c for c in cars if c["cat"].upper() in opts["categories"]]
    if not cars:
        raise RuntimeError(f"nenhum carro para as categorias {opts['categories']}")
    print(f"[F1 3GHz] {len(cars)} carros modelados à mão (qualidade {QUALITY})")
    here = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
    outdir = os.path.abspath(opts["output_dir"]) if opts["output_dir"] else os.path.join(here, "exportados")
    os.makedirs(outdir, exist_ok=True)
    for car in cars:
        coll = build_car(car)
        # seleciona só as peças deste carro e exporta o .glb (modificadores aplicados)
        bpy.ops.object.select_all(action='DESELECT')
        for o in coll.objects:
            o.select_set(True)
        fname = os.path.join(outdir, f"{car['cat']}_{car['name'].replace(' ','_').replace('/','-')}.glb")
        try:
            bpy.ops.export_scene.gltf(filepath=fname, export_format='GLB', use_selection=True, export_apply=True)
        except TypeError:
            bpy.ops.export_scene.gltf(filepath=fname, export_format='GLB', use_selection=True)
        print("exportado:", fname)
    bpy.ops.object.select_all(action='DESELECT')
    print(f"[F1 3GHz] pronto — .glb em {outdir} (Unreal, MOD do jogo, FreeCAD/CFD).")

if __name__ == "__main__":
    main()
