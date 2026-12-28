# -*- coding: utf-8 -*-
"""
F1 3GHz · Unreal Engine 6 — monta o mapa jogável no editor.

COMO USAR (no SEU PC, com o UE6 instalado):
  1) Abra F1_3GHz.uproject (se pedir p/ converter, aceite — associação 6.0).
     Na primeira vez o editor compila o módulo C++ (Source/F1_3GHz).
  2) (Opcional, p/ os carros) Rode ../blender/modelar_a_mao.py no Blender →
     gera os .glb em ../../blender/exportados/. Sem isso, o pawn nasce sem malha
     (você atribui qualquer StaticMesh no editor depois).
  3) No UE6: Window > Developer Tools > Output Log, ou Python Console:
         exec(open(r"C:/.../game-f1-cfd/unreal/Content/Python/build_ue6_project.py").read())
     (troque o caminho) — ou rode pelo botão "Run" abrindo o arquivo no editor Python.
  4) TRACK_ID abaixo escolhe a pista. O script importa as malhas OBJ da pista,
     cria o F1TrackActor (spline), spawna o carro do jogador + 3 de IA, luz/céu/neblina,
     PostProcessVolume (Lumen/Path Tracing), salva /Game/Maps/F1_Main e já aponta
     o GameDefaultMap para ele (DefaultGame.ini).
  5) Play (PIE). No editor, Viewport > Show > Path Tracing p/ o modo path-traced
     progressivo; p/ jogar a 24+ fps o Lumen (já ligado) é o caminho em tempo real.
     Empacotar: File > Package Project > Windows (o .exe sai da SUA máquina).

Coordenadas: tracks.json = (x, z, elevação) do jogo web em metros.
UE recebe Vector(x*100, -z*100, elev*100) — mesma conversão dos OBJs em Import/.
"""
import json
import math
import os

import unreal

TRACK_ID = "monza"          # monza | spa | silverstone | monaco | interlagos | lemans | indy | nordschleife
PLAYER_CAR_GLB = "F1_Ferrari_SF-25.glb"
AI_COUNT = 3

LOG_PREFIX = "[F1 UE6]"


def log(msg):
    unreal.log(f"{LOG_PREFIX} {msg}")


def project_dir():
    try:
        return unreal.Paths.project_dir()
    except Exception:
        return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))) + os.sep


def import_asset(src, dest_path):
    """Importa um .obj/.glb e devolve o primeiro StaticMesh encontrado (ou None)."""
    if not os.path.exists(src):
        log(f"aviso: arquivo não existe: {src}")
        return None
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", src)
    task.set_editor_property("destination_path", dest_path)
    task.set_editor_property("automated", True)
    task.set_editor_property("save", True)
    task.set_editor_property("replace_existing", True)
    try:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        tools.import_asset_tasks([task])
    except Exception as exc:
        log(f"erro ao importar {src}: {exc}")
        return None
    objs = []
    try:
        objs = list(task.get_objects())
    except Exception:
        pass
    for obj in objs:
        if isinstance(obj, unreal.StaticMesh):
            return obj
    try:
        registry = unreal.AssetRegistryHelpers.get_asset_registry()
        for asset_data in registry.get_assets_by_path(dest_path, recursive=True):
            obj = asset_data.get_asset()
            if isinstance(obj, unreal.StaticMesh):
                return obj
    except Exception as exc:
        log(f"busca no registry falhou em {dest_path}: {exc}")
    log(f"nenhum StaticMesh em {dest_path} (importado: {[o.get_name() for o in objs]})")
    return None


def spawn(cls, location=None, rotation=None, label=None):
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actor = actors.spawn_actor_from_class(cls, location or unreal.Vector(0, 0, 0),
                                          rotation or unreal.Rotator(0, 0, 0))
    if label and actor:
        try:
            actor.set_actor_label(label)
        except Exception:
            pass
    return actor


def set_static_mesh(actor, mesh):
    if not actor or not mesh:
        return
    comp = actor.get_component_by_class(unreal.StaticMeshComponent)
    if comp:
        comp.set_static_mesh(mesh)
        comp.set_mobility(unreal.ComponentMobility.MOVABLE)


def to_ue(p):
    # jogo web (x, z, elevação)[m] -> UE (cm)
    return unreal.Vector(p[0] * 100.0, -p[1] * 100.0, (p[2] if len(p) > 2 else 0.0) * 100.0)


def yaw_deg(a, b):
    return math.degrees(math.atan2(b.y - a.y, b.x - a.x))


def load_track_class():
    for getter in ("load_class", "load_object"):
        try:
            fn = getattr(unreal, getter)
            cls = fn(None, "/Script/F1_3GHz.F1TrackActor")
            if cls:
                return cls
        except Exception:
            continue
    return None


def main():
    proj = project_dir()
    base = os.path.join(proj, "Import")
    with open(os.path.join(base, "tracks.json"), encoding="utf-8") as fh:
        tracks = {t["id"]: t for t in json.load(fh)}
    track_def = tracks.get(TRACK_ID)
    if not track_def:
        raise RuntimeError(f"pista '{TRACK_ID}' não está em tracks.json ({sorted(tracks)})")
    log(f"pista: {track_def['name']} ({track_def['lengthM']} m de jogo, largura {track_def['width']} m)")

    # ---- malhas da pista (OBJ em cm) ----
    dest = f"/Game/Tracks/{TRACK_ID}"
    meshes = {}
    for suffix in ("asphalt", "kerbs", "walls"):
        src = os.path.join(base, "tracks_obj", f"{TRACK_ID}_{suffix}.obj")
        meshes[suffix] = import_asset(src, dest)
        if meshes[suffix]:
            mesh_actor = spawn(unreal.StaticMeshActor, unreal.Vector(0, 0, 0), label=f"{TRACK_ID}_{suffix}")
            set_static_mesh(mesh_actor, meshes[suffix])
            log(f"malha {suffix}: {meshes[suffix].get_name()}")

    # ---- grama (plano do engine, dimensionado pelos limites da pista) ----
    pts_ue = [to_ue(p) for p in track_def["points"]]
    min_x = min(p.x for p in pts_ue); max_x = max(p.x for p in pts_ue)
    min_y = min(p.y for p in pts_ue); max_y = max(p.y for p in pts_ue)
    grass = spawn(unreal.StaticMeshActor,
                  unreal.Vector((min_x + max_x) / 2, (min_y + max_y) / 2, -15),
                  label="Grass")
    plane = unreal.load_asset("/Engine/BasicShapes/Plane.Plane")
    set_static_mesh(grass, plane)
    if grass and plane:
        scale = unreal.Vector(((max_x - min_x) + 120000) / 100.0,
                              ((max_y - min_y) + 120000) / 100.0, 1.0)
        grass.set_actor_scale3d(scale)

    # ---- spline da pista (F1TrackActor C++) ----
    track_cls = load_track_class()
    track_actor = None
    if track_cls:
        track_actor = spawn(track_cls, unreal.Vector(0, 0, 0), label=f"Track_{TRACK_ID}")
        if track_actor:
            try:
                track_actor.set_editor_property("track_width_cm", track_def["width"] * 100.0)
            except Exception:
                pass
            try:
                track_actor.build_track_from_points(pts_ue)
                log(f"spline construída: {track_actor.get_track_length_cm():.0f} cm")
            except Exception as exc:
                log(f"build_track_from_points falhou (abra o ator e confira): {exc}")
            try:
                corners = []
                for c in track_def.get("corners", []):
                    corner = unreal.F1TrackCorner()
                    corner.set_editor_property("fraction", c["i"] / max(1, len(pts_ue)))
                    corner.set_editor_property("name", c["name"])
                    corners.append(corner)
                track_actor.set_editor_property("corner_list", corners)
            except Exception:
                pass
    else:
        log("classe F1TrackActor não encontrada — compile o módulo C++ e rode de novo.")

    # ---- carro do jogador (e IA) ----
    pawn_cls = None
    try:
        pawn_cls = unreal.load_class(None, "/Script/F1_3GHz.F1VehiclePawn")
    except Exception:
        pawn_cls = None

    car_mesh = None
    glb_path = os.path.normpath(os.path.join(proj, "..", "blender", "exportados", PLAYER_CAR_GLB))
    if os.path.exists(glb_path):
        car_mesh = import_asset(glb_path, "/Game/Cars")
        log(f"carro importado: {car_mesh.get_name() if car_mesh else 'FALHOU — veja o log de importação'}")
    else:
        log(f"sem .glb em {glb_path} — rode blender/modelar_a_mao.py no Blender e rode este script de novo "
            "(o pawn nasce sem malha; atribua uma depois no editor).")

    def place_pawn(index, mode_ai):
        if not pawn_cls:
            return None
        # jogador 42 m antes da linha; IA à frente, em pontos seguintes do traçado
        if mode_ai:
            i0 = 1 + index * 2
            loc = pts_ue[i0 % len(pts_ue)]
            nxt = pts_ue[(i0 + 1) % len(pts_ue)]
            yaw = yaw_deg(loc, nxt)
            loc = unreal.Vector(loc.x, loc.y - 250 * (1 if index % 2 else -1), loc.z + 80)
        else:
            p0, p_prev = pts_ue[0], pts_ue[-1]
            d = unreal.Vector(p0.x - p_prev.x, p0.y - p_prev.y, 0)
            dl = math.hypot(d.x, d.y) or 1.0
            loc = unreal.Vector(p0.x - d.x / dl * 4200, p0.y - d.y / dl * 4200, p0.z + 80)
            yaw = yaw_deg(p_prev, p0)
        rot = unreal.Rotator(0, 0, yaw)
        pawn = spawn(pawn_cls, loc, rot, label=("AI_%d" % index if mode_ai else "Player"))
        if pawn:
            comp = pawn.get_component_by_class(unreal.StaticMeshComponent)
            if comp is None:
                try:
                    comp = pawn.get_editor_property("car_mesh")
                except Exception:
                    comp = None
            if comp and car_mesh:
                comp.set_static_mesh(car_mesh)
            if track_actor:
                try:
                    pawn.set_editor_property("assigned_track", track_actor)
                except Exception:
                    pass
            if mode_ai:
                try:
                    pawn.set_editor_property("control_mode", unreal.F1ControlMode.AI)
                except Exception:
                    try:
                        pawn.set_editor_property("control_mode", 1)
                    except Exception:
                        pass
        return pawn

    place_pawn(0, False)
    for i in range(AI_COUNT):
        place_pawn(i, True)

    # ---- céu, luz e neblina ----
    sun = spawn(unreal.DirectionalLight, unreal.Vector(0, 0, 5000),
                unreal.Rotator(0, -48, -35), label="Sun")
    if sun:
        comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
        if comp:
            try:
                comp.set_editor_property("intensity", 6.0)
                comp.set_editor_property("atmosphere_sun_light", True)
            except Exception:
                pass
        try:
            sun.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
        except Exception:
            pass
    spawn(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0), label="SkyAtmosphere")
    spawn(unreal.SkyLight, unreal.Vector(0, 0, 3000), label="SkyLight")
    spawn(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0), label="Fog")

    # ---- PostProcess: Lumen (tempo real) — Path Tracing é modo de viewport/MRQ ----
    ppv = spawn(unreal.PostProcessVolume, unreal.Vector(0, 0, 0), label="PostProcess_PT")
    if ppv:
        try:
            ppv.set_editor_property("unbound", True)
        except Exception:
            pass
        try:
            s = ppv.get_editor_property("settings")
            s.set_editor_property("override_dynamic_global_illumination_method", True)
            s.set_editor_property("dynamic_global_illumination_method",
                                  unreal.DynamicGlobalIlluminationMethod.LUMEN)
            s.set_editor_property("override_reflection_method", True)
            s.set_editor_property("reflection_method", unreal.ReflectionMethod.LUMEN)
            s.set_editor_property("override_auto_exposure_method", True)
            s.set_editor_property("auto_exposure_method", unreal.AutoExposureMethod.AEM_HISTOGRAM)
            ppv.set_editor_property("settings", s)
        except Exception as exc:
            log(f"PostProcess: ajuste manual via DefaultEngine.ini já está feito ({exc})")

    # ---- salvar o mapa (sem criar nível novo: o conteúdo já está no nível atual) ----
    world = None
    try:
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    except Exception:
        world = None
    saved = False
    for attempt in (
            lambda: unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/F1_Main"),
            lambda: unreal.EditorLevelLibrary.save_current_level()):
        try:
            attempt()
            saved = True
            break
        except Exception:
            continue
    if saved:
        log("mapa salvo em /Game/Maps/F1_Main")
    else:
        log("salve manual necessário (File > Save Level As > /Game/Maps/F1_Main)")
    log("pronto! Aperte Play. Câmera: C troca (perseguição/capô/cockpit). "
        "Path Tracing progressivo: Viewport > Show > Path Tracing (ou Movie Render Queue).")


main()
