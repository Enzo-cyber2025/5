#!/usr/bin/env python3
"""Converte um .exe Windows de console em GUI (sem janela de terminal).

O MediaDeckBridge.exe compilado pelo Bun nasce como subsystem console (2),
o que abre uma janela preta ao clicar. Este script altera o campo
`Subsystem` do cabeçalho PE para 3 (WINDOWS_GUI): o programa roda em
silêncio e a interface fica no navegador (aberto automaticamente).

Uso: python3 pe_gui.py caminho/do/executavel.exe
"""
from __future__ import annotations

import struct
import sys

IMAGE_SUBSYSTEM_WINDOWS_CUI = 2  # console (janela preta)
IMAGE_SUBSYSTEM_WINDOWS_GUI = 3  # janela gráfica / silencioso


def patch(path: str) -> int:
    with open(path, "rb") as f:
        data = bytearray(f.read())

    if data[:2] != b"MZ":
        raise SystemExit(f"{path}: não é um executável Windows (falta header MZ)")

    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise SystemExit(f"{path}: assinatura PE inválida")

    # OptionalHeader começa em e_lfanew + 24; Magic em +0, Subsystem em +68
    # (mesmo offset em PE32 e PE32+).
    magic = struct.unpack_from("<H", data, e_lfanew + 24)[0]
    if magic not in (0x10B, 0x20B):
        raise SystemExit(f"{path}: magic de OptionalHeader inesperado: {magic:#x}")

    subsystem_off = e_lfanew + 24 + 68
    current = struct.unpack_from("<H", data, subsystem_off)[0]
    if current == IMAGE_SUBSYSTEM_WINDOWS_GUI:
        print(f"{path}: já é GUI (subsystem 3) — nada a fazer")
        return 0

    struct.pack_into("<H", data, subsystem_off, IMAGE_SUBSYSTEM_WINDOWS_GUI)

    # Recalcula o checksum do PE (opcional, mas evita avisos do Windows).
    checksum_off = e_lfanew + 24 + 64
    struct.pack_into("<I", data, checksum_off, 0)

    with open(path, "wb") as f:
        f.write(data)

    print(f"{path}: subsystem {current} (console) → {IMAGE_SUBSYSTEM_WINDOWS_GUI} (GUI, sem terminal)")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    sys.exit(patch(sys.argv[1]))
