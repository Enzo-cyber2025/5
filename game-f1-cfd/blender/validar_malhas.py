#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Valida as malhas geradas no GitHub Actions (GLB dos carros + OBJ das pistas).

Uso:
    python3 validar_malhas.py <dir_glb> [<dir_obj>] [--report relatorio.json]

Para cada .glb: confere magic/versão, lê o chunk JSON, conta meshes,
primitivas, vértices e triângulos estimados e verifica via min/max dos
accessors POSITION que não há NaN/infinito. Para cada .obj: conta v/vt/f e
confere coordenadas finitas. Sai com código 1 se algo estiver inválido.
"""
import json
import math
import os
import struct
import sys


def validar_glb(path):
    data = open(path, "rb").read()
    if len(data) < 20 or data[:4] != b"glTF":
        raise ValueError("magic glTF inválido")
    version, length = struct.unpack_from("<II", data, 4)
    if version != 2:
        raise ValueError(f"versão GLB inesperada: {version}")
    off = 12
    js = None
    while off + 8 <= len(data):
        clen, ctype = struct.unpack_from("<II", data, off)
        chunk = data[off + 8:off + 8 + clen]
        if ctype == 0x4E4F534A:  # JSON
            js = json.loads(chunk.decode("utf-8"))
        off += 8 + clen
    if js is None:
        raise ValueError("chunk JSON não encontrado")
    meshes = js.get("meshes", [])
    accessors = js.get("accessors", [])
    verts = tris = 0
    for mesh in meshes:
        for prim in mesh.get("primitives", []):
            pos = accessors[prim["attributes"]["POSITION"]]
            verts += pos.get("count", 0)
            for key in ("min", "max"):
                vals = pos.get(key, [])
                if any((not math.isfinite(v)) for v in vals):
                    raise ValueError(f"POSITION {key} com valor não-finito")
            if "indices" in prim:
                tris += accessors[prim["indices"]].get("count", 0) // 3
            else:
                tris += pos.get("count", 0) // 3
    if verts == 0 or tris == 0:
        raise ValueError("malha vazia (0 vértices/triângulos)")
    return dict(arquivo=os.path.basename(path), bytes=len(data), meshes=len(meshes),
                vertices=verts, triangulos=tris, materiais=len(js.get("materials", [])),
                nos=len(js.get("nodes", [])))


def validar_obj(path):
    verts = uvs = faces = 0
    for line in open(path, encoding="utf-8", errors="ignore"):
        if line.startswith("v "):
            parts = line.split()
            if len(parts) < 4 or any(not math.isfinite(float(x)) for x in parts[1:4]):
                raise ValueError(f"vértice inválido: {line.strip()}")
            verts += 1
        elif line.startswith("vt "):
            uvs += 1
        elif line.startswith("f "):
            faces += 1
    if verts == 0 or faces == 0:
        raise ValueError("OBJ vazio")
    return dict(arquivo=os.path.basename(path), bytes=os.path.getsize(path),
                vertices=verts, uvs=uvs, faces=faces)


def main():
    args = [a for a in sys.argv[1:]]
    obj_only = "--obj-only" in args
    if obj_only:
        args = [a for a in args if a != "--obj-only"]
    report_path = None
    if "--report" in args:
        i = args.index("--report")
        report_path = args[i + 1]
        args = args[:i] + args[i + 2:]
    if not args:
        print("uso: validar_malhas.py <dir_glb> [<dir_obj>] [--report arq.json]")
        return 2
    relatorio = {"glb": [], "obj": [], "erros": []}
    glb_dir = args[0]
    for name in sorted(os.listdir(glb_dir)) if os.path.isdir(glb_dir) else []:
        if name.lower().endswith(".glb"):
            try:
                info = validar_glb(os.path.join(glb_dir, name))
                relatorio["glb"].append(info)
                print(f"GLB OK  {info['arquivo']}: {info['vertices']} verts, {info['triangulos']} tris, {info['bytes']//1024} KiB")
            except Exception as exc:
                relatorio["erros"].append(f"{name}: {exc}")
                print(f"GLB ERRO {name}: {exc}")
    if len(args) > 1 and os.path.isdir(args[1]):
        for name in sorted(os.listdir(args[1])):
            if name.lower().endswith(".obj"):
                try:
                    info = validar_obj(os.path.join(args[1], name))
                    relatorio["obj"].append(info)
                except Exception as exc:
                    relatorio["erros"].append(f"{name}: {exc}")
                    print(f"OBJ ERRO {name}: {exc}")
    relatorio["totais"] = dict(
        glb=len(relatorio["glb"]),
        vertices_glb=sum(x["vertices"] for x in relatorio["glb"]),
        triangulos_glb=sum(x["triangulos"] for x in relatorio["glb"]),
        obj=len(relatorio["obj"]),
        vertices_obj=sum(x["vertices"] for x in relatorio["obj"]),
        faces_obj=sum(x["faces"] for x in relatorio["obj"]),
        erros=len(relatorio["erros"]))
    print("TOTAIS:", json.dumps(relatorio["totais"], ensure_ascii=False))
    if report_path:
        with open(report_path, "w", encoding="utf-8") as fh:
            json.dump(relatorio, fh, indent=1, ensure_ascii=False)
    sem_glb = not relatorio["glb"] and not obj_only
    sem_obj = obj_only and not relatorio["obj"]
    if sem_glb or sem_obj or relatorio["erros"]:
        print("VALIDAÇÃO FALHOU")
        return 1
    print("VALIDAÇÃO OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
