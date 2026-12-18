"""Testes do MediaDeck Bridge (software de apoio) — rodam em qualquer host,
sem Android SDK: o mock mantém o mod BeamNG funcional para demonstração."""
from __future__ import annotations

import json
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
BRIDGE_DIR = ROOT / "beamng-media" / "bridge"


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


@pytest.fixture(scope="module")
def bridge():
    port = _free_port()
    proc = subprocess.Popen(
        ["node", str(BRIDGE_DIR / "server.js")],
        env={
            **__import__("os").environ,
            "BEAMNG_MEDIA_PORT": str(port),
            # sem abrir navegador nos testes
            "BEAMNG_MEDIA_NO_OPEN": "1",
        },
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    base = f"http://127.0.0.1:{port}"
    deadline = time.time() + 15
    while time.time() < deadline:
        try:
            with urllib.request.urlopen(base + "/api/health", timeout=1) as r:
                if r.status == 200:
                    break
        except Exception:
            if proc.poll() is not None:
                out = proc.stdout.read() if proc.stdout else ""
                pytest.fail(f"bridge morreu ao subir:\n{out}")
            time.sleep(0.3)
    else:
        proc.kill()
        pytest.fail("bridge não respondeu em 15 s")

    yield base

    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()


def get(base: str, path: str):
    with urllib.request.urlopen(base + path, timeout=5) as r:
        return r.status, json.loads(r.read().decode())


def post(base: str, path: str, payload: dict):
    req = urllib.request.Request(
        base + path,
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=5) as r:
        return r.status, json.loads(r.read().decode())


def test_health(bridge):
    status, body = get(bridge, "/api/health")
    assert status == 200
    assert body["ok"] is True
    assert body["version"]


def test_state_inicial_com_mock(bridge):
    status, state = get(bridge, "/api/state")
    assert status == 200
    assert state["source"] == "mock"
    assert len(state["tracks"]) >= 3
    assert state["player"]["title"]
    assert state["device"]["connected"] is False
    # Sem aparelho o bridge fica no modo demo (mock local)
    assert state["device"]["kind"] == "none"


def test_device_sem_aparelho(bridge):
    status, dev = get(bridge, "/api/device")
    assert status == 200
    assert dev["kind"] == "none"
    assert dev["connected"] is False


def test_conectar_celular_real_valida_endereco(bridge):
    # Endereço inválido é rejeitado com motivo claro (sem chamar o adb).
    _, body = post(bridge, "/api/device/connect", {"address": "xyz"})
    assert body["ok"] is False
    assert "ip:porta" in body["error"]
    # Endereço válido: sem adb no host, o erro é explícito (não genérico).
    _, body = post(bridge, "/api/device/connect", {"address": "192.168.0.10:5555"})
    assert body["ok"] is False
    assert "adb" in body["error"].lower()


def test_disconnect_sem_celular(bridge):
    _, body = post(bridge, "/api/device/disconnect", {})
    assert body["ok"] is False
    assert "celular" in body["error"]


def test_comando_play_ative_o_mock(bridge):
    status, body = post(bridge, "/api/command", {"action": "play"})
    assert status == 200 and body["ok"] is True
    time.sleep(1.3)
    _, state = get(bridge, "/api/state")
    assert state["player"]["playing"] is True
    assert state["player"]["positionMs"] > 0


def test_comando_select_troca_faixa(bridge):
    post(bridge, "/api/command", {"action": "pause"})
    _, tracks = get(bridge, "/api/tracks")
    target = tracks["tracks"][-1]
    post(bridge, "/api/command", {"action": "select", "args": {"trackId": target["id"]}})
    _, state = get(bridge, "/api/state")
    assert state["player"]["trackId"] == target["id"]
    assert state["player"]["title"] == target["title"]


def test_comando_toggle(bridge):
    _, before = get(bridge, "/api/state")
    post(bridge, "/api/command", {"action": "toggle"})
    time.sleep(0.7)
    _, after = get(bridge, "/api/state")
    assert after["player"]["playing"] != before["player"]["playing"]


def test_comando_desconhecido_rejeitado(bridge):
    req = urllib.request.Request(
        bridge + "/api/command",
        data=json.dumps({"action": "explode"}).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with pytest.raises(urllib.error.HTTPError) as exc:
        urllib.request.urlopen(req, timeout=5)
    assert exc.value.code == 400


def test_fila_de_comandos_para_o_app_android(bridge):
    _, body = post(bridge, "/api/command", {"action": "next"})
    cmd_id = body["queued"]["id"]
    _, queue = get(bridge, f"/api/commands?after={cmd_id - 1}")
    ids = [c["id"] for c in queue["commands"]]
    assert cmd_id in ids


def test_evento_do_dispositivo_assume_o_estado(bridge):
    payload = {
        "type": "player",
        "player": {
            "playing": True,
            "title": "Faixa do Celular Real",
            "artist": "MediaDeck",
            "trackId": "ms-7",
            "positionMs": 1234,
            "durationMs": 9000,
            "volume": 55,
        },
    }
    post(bridge, "/api/events", payload)
    _, state = get(bridge, "/api/state")
    assert state["source"] == "device"
    assert state["player"]["title"] == "Faixa do Celular Real"
    assert state["player"]["volume"] == 55


def test_evento_de_dispositivo_real_vira_kind_real(bridge):
    # O app no celular real reporta kind=real — ele substitui o emulador.
    post(bridge, "/api/events", {
        "type": "device",
        "device": {"kind": "real", "model": "Moto G", "apiLevel": 33},
    })
    # /api/state (snapshot) reflete o evento; /api/device falaria com o adb.
    _, state = get(bridge, "/api/state")
    dev = state["device"]
    assert dev["kind"] == "real"
    assert dev["connected"] is True
    assert "Moto G" in dev["name"]
    assert "Celular real" in dev["name"]


def test_evento_vehicle_alimenta_android_auto(bridge):
    # O mod BeamNG envia velocidade/posição; o app de navegação lê daqui.
    _, before = get(bridge, "/api/vehicle")
    assert before["speedKmh"] == 0
    post(bridge, "/api/events", {
        "type": "vehicle",
        "vehicle": {
            "speedKmh": 126.5,
            "x": 120.0, "y": -45.0, "z": 3.2,
            "heading": 90.0,
            "mapName": "West Coast USA",
            "trail": [[100, -40], [110, -42], [120, -45]],
        },
    })
    _, v = get(bridge, "/api/vehicle")
    assert v["speedKmh"] == 126.5
    assert v["mapName"] == "West Coast USA"
    assert v["heading"] == 90.0
    assert len(v["trail"]) == 3
    assert v["updatedAt"] > 0
    # O estado agregado (o que o mod e a web leem) carrega o veículo junto.
    _, state = get(bridge, "/api/state")
    assert state["vehicle"]["speedKmh"] == 126.5


def test_vehicle_trail_limitado(bridge):
    trail = [[i, i] for i in range(200)]
    post(bridge, "/api/events", {"type": "vehicle", "vehicle": {"trail": trail}})
    _, v = get(bridge, "/api/vehicle")
    assert len(v["trail"]) <= 80


def test_rota_desconhecida_404(bridge):
    req = urllib.request.Request(bridge + "/api/nao-existe")
    with pytest.raises(urllib.error.HTTPError) as exc:
        urllib.request.urlopen(req, timeout=5)
    assert exc.value.code == 404


def test_web_espelho_do_celular(bridge):
    with urllib.request.urlopen(bridge + "/", timeout=5) as r:
        html = r.read().decode()
    assert r.status == 200
    assert "MediaDeck" in html
