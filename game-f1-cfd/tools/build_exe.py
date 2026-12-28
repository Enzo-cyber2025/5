#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Gera o executável Windows do jogo (F1-3GHz-CFD.exe) com tudo embutido.

Uso:
    python3 tools/build_exe.py                 # compila o .exe (precisa de `zig`)
    python3 tools/build_exe.py --linux-test    # compila um teste Linux em /tmp
O compilador zig pode ser indicado pela variável de ambiente ZIG
(caminho para o binário `zig`); sem ela, procura `zig` no PATH.
Baixar o zig (opção npm, sem mexer no sistema):
    npm pack @oven/zig-linux-x64   # extraia e ponha ZIG=/caminho/para/zig
"""
import os, sys, shutil, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # game-f1-cfd/
TOOLS = os.path.join(ROOT, "tools")

FILES = [
    "index.html", "style.css",
    "js/data.js", "js/carModel.js", "js/trackBuilder.js",
    "js/beamng.js", "js/cfd.js", "js/main.js",
    "vendor/three.module.min.js",
    "vendor/addons/loaders/GLTFLoader.js",
    "vendor/addons/loaders/OBJLoader.js",
    "vendor/addons/utils/BufferGeometryUtils.js",
    "vendor/addons/environments/RoomEnvironment.js",
]
MIME = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
        ".js": "text/javascript; charset=utf-8", ".json": "application/json"}

def generate_header():
    out = [os.path.join(TOOLS, "embedded.h")]
    lines = ["/* GERADO por tools/build_exe.py — não editar à mão. */"]
    entries = []
    for i, rel in enumerate(FILES):
        path = os.path.join(ROOT, rel)
        data = open(path, "rb").read()
        name = f"file_{i}"
        lines.append(f"static const unsigned char {name}[] = {{")
        for off in range(0, len(data), 20):
            chunk = ",".join(str(b) for b in data[off:off+20])
            lines.append("  " + chunk + ",")
        lines.append("};")
        ext = os.path.splitext(rel)[1].lower()
        entries.append((rel, name, len(data), MIME.get(ext, "application/octet-stream")))
    lines.append("static const FileEntry FILES[] = {")
    for rel, name, ln, mime in entries:
        lines.append(f'    {{ "/{rel}", {name}, {ln}, "{mime}" }},')
    lines.append("};")
    lines.append(f"static const size_t FILE_COUNT = {len(entries)};")
    hdr = out[0]
    with open(hdr, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")
    return hdr

def find_zig():
    z = os.environ.get("ZIG")
    if z and os.path.exists(z): return z
    w = shutil.which("zig")
    if w: return w
    for cand in ("/tmp/oven/package/zig", os.path.expanduser("~/.local/bin/zig")):
        if os.path.exists(cand): return cand
    return None

def main():
    linux_test = "--linux-test" in sys.argv
    hdr = generate_header()
    print("embedded.h gerado:", hdr, os.path.getsize(hdr), "bytes")
    src = os.path.join(TOOLS, "launcher.c")
    zig = find_zig()
    if linux_test:
        out = "/tmp/f1-3ghz-launcher-test"
        cc = os.environ.get("CC", "gcc")
        cmd = [cc, "-O2", "-o", out, src]
        print("+", " ".join(cmd)); subprocess.run(cmd, check=True)
        print("teste Linux:", out); return
    if not zig:
        print("ERRO: `zig` não encontrado. Defina ZIG=/caminho/para/zig "
              "(npm pack @oven/zig-linux-x64) e rode de novo.")
        sys.exit(1)
    out = os.path.join(ROOT, "F1-3GHz-CFD.exe")
    cmd = [zig, "cc", "-O2", "-target", "x86_64-windows-gnu",
           "-o", out, src, "-lws2_32", "-lshell32"]
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)
    print("EXE gerado:", out, os.path.getsize(out), "bytes")

if __name__ == "__main__":
    main()
