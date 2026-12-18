#!/usr/bin/env python3
"""MediaDeck — teste real do APK no emulador (Android 13, 4 GB).

Verifica, via adb, que:
  1. o APK instala;
  2. a activity principal sobe;
  3. o serviço de mídia (MediaBrowserService) registra — é ele que o
     Android Auto usa para listar o app como fonte de mídia;
  4. o app alcança o bridge (túnel adb reverse) e reporta estado.

Uso (emulador já ativo, como no workflow beamng-media-emulator.yml):
  python3 scripts/beamng_media_test_emulator.py --apk dist/MediaDeck.apk
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
import urllib.request

PKG = "br.com.beamngmedia.app"
BRIDGE_PORT = 8377
TIMEOUT_BOOT = 180


def adb(serial: str, *args: str, timeout: int = 60) -> subprocess.CompletedProcess:
    cmd = ["adb", "-s", serial, *args]
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)


def require(cond: bool, msg: str, detail: str = "") -> None:
    if not cond:
        print(f"FALHOU: {msg}\n{detail}", file=sys.stderr)
        sys.exit(1)
    print(f"ok: {msg}")


def wait_boot(serial: str) -> None:
    deadline = time.time() + TIMEOUT_BOOT
    while time.time() < deadline:
        r = adb(serial, "shell", "getprop", "sys.boot_completed")
        if r.stdout.strip() == "1":
            return
        time.sleep(2)
    require(False, "emulador não completou o boot")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--apk", required=True, help="caminho do MediaDeck.apk")
    ap.add_argument("--serial", default=None, help="serial do emulador")
    args = ap.parse_args()

    # Descobre o emulador
    serial = args.serial
    if not serial:
        r = subprocess.run(["adb", "devices"], capture_output=True, text=True, timeout=30)
        for line in r.stdout.splitlines()[1:]:
            parts = line.split()
            if len(parts) == 2 and parts[1] == "device" and parts[0].startswith("emulator-"):
                serial = parts[0]
                break
    require(serial is not None, "emulador ativo encontrado")
    print(f"emulador: {serial}")

    wait_boot(serial)

    # Hardware de referência: 4 GB de RAM
    mem = adb(serial, "shell", "cat", "/proc/meminfo")
    mem_kb = 0
    for line in mem.stdout.splitlines():
        if line.startswith("MemTotal:"):
            mem_kb = int(line.split()[1])
            break
    require(mem_kb >= 3_500_000, f"RAM do emulador >= ~4 GB (MemTotal={mem_kb} kB)")
    sdk = adb(serial, "shell", "getprop", "ro.build.version.sdk").stdout.strip()
    require(sdk == "33", f"Android 13 (API 33), obtido API {sdk}")

    # Instala o APK
    r = adb(serial, "install", "-r", args.apk)
    require(r.returncode == 0 and "Success" in (r.stdout + r.stderr),
            "APK instala", r.stdout + r.stderr)

    # Abre a activity principal
    adb(serial, "shell", "am", "force-stop", PKG)
    r = adb(serial, "shell", "am", "start", "-n", f"{PKG}/.MainActivity")
    require(r.returncode == 0 and "Error" not in r.stdout,
            "MainActivity inicia", r.stdout + r.stderr)
    time.sleep(4)

    # Processo vivo
    r = adb(serial, "shell", "pidof", PKG)
    require(bool(r.stdout.strip()), "processo do app está vivo", r.stdout + r.stderr)

    # Serviço de mídia registrado (é o que o Android Auto consome)
    r = adb(serial, "shell", "dumpsys", "activity", "services", PKG)
    svc_ok = "MediaDeckService" in r.stdout or "MediaBrowserService" in r.stdout
    require(svc_ok, "MediaDeckService (MediaBrowserService) registrado", r.stdout[-2000:])

    # Túnel adb reverse para o bridge
    adb(serial, "reverse", f"tcp:{BRIDGE_PORT}", f"tcp:{BRIDGE_PORT}")

    # O app reporta estado ao bridge em ~2 s (polling de1.2–2 s)
    try:
        with urllib.request.urlopen(
            f"http://127.0.0.1:{BRIDGE_PORT}/api/state", timeout=5
        ) as resp:
            state = json.loads(resp.read().decode())
        dev = state.get("device", {})
        require(dev.get("connected") is True,
                "bridge enxerga o dispositivo emulado", json.dumps(dev)[:400])
        tracks = state.get("tracks") or []
        require(len(tracks) > 0, f"faixas disponíveis no dispositivo ({len(tracks)})")
    except Exception as exc:  # noqa: BLE001
        require(False, "bridge acessível em 127.0.0.1:8377", str(exc))

    # Comanda o player pelo mesmo caminho do mod BeamNG
    req = urllib.request.Request(
        f"http://127.0.0.1:{BRIDGE_PORT}/api/command",
        data=json.dumps({"action": "play"}).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=5) as resp:
        body = json.loads(resp.read().decode())
    require(body.get("ok") is True, "comando 'play' aceito pelo bridge", str(body))

    # O estado passa a vir do dispositivo (source=device) em alguns segundos
    deadline = time.time() + 15
    source = "mock"
    while time.time() < deadline:
        with urllib.request.urlopen(
            f"http://127.0.0.1:{BRIDGE_PORT}/api/state", timeout=5
        ) as resp:
            state = json.loads(resp.read().decode())
        source = state.get("source", "mock")
        if source == "device":
            break
        time.sleep(1)
    require(source == "device",
            "player controlado pelo app no emulador (source=device)", f"source={source}")

    print("\nTODOS OS TESTES DO EMULADOR PASSARAM.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
