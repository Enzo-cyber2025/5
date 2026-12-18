"""Validação estrutural do mod do BeamNG.drive (sem exigir o jogo).

Garante que o pacote do mod tem o que o BeamNG precisa para carregar o app
"MediaDeck" (ícone no canto → painel do celular) e o contrato REST do bridge.
"""
from __future__ import annotations

import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
MOD = ROOT / "beamng-media" / "beamng-mod"
APP = MOD / "ui" / "modules" / "apps" / "BeamNGMediaDeck"


def test_mod_info_valido():
    info = MOD / "mod_info.lua"
    assert info.exists(), "mod_info.lua ausente"
    text = info.read_text(encoding="utf-8")
    # Formato do BeamNG: tabela Lua retornada com name/version/description
    assert re.search(r"M\.name\s*=", text)
    assert re.search(r"M\.version\s*=", text)
    assert re.search(r"return\s+M", text)


def test_app_ui_completo():
    assert (APP / "app.js").exists(), "app.js ausente"
    assert (APP / "app.css").exists(), "app.css ausente"


def test_app_registra_diretiva_beamng():
    js = (APP / "app.js").read_text(encoding="utf-8")
    # Padrão dos apps do BeamNG: angular.module('beamng.apps').directive(...)
    assert "angular.module('beamng.apps')" in js
    assert "directive('appBeamngMediaDeck'" in js
    # O ícone no canto é o FAB; o painel é o "celular"
    assert "md-fab" in js and "md-panel" in js


def test_app_fala_com_o_bridge():
    js = (APP / "app.js").read_text(encoding="utf-8")
    assert "127.0.0.1:8377" in js, "endereço do bridge ausente"
    for path in ("/api/state", "/api/command", "/api/emulator/", "/api/android-auto/",
                 "/api/device/connect", "/api/device/app"):
        assert path in js, f"rota {path} não é chamada pelo app"
    # Comandos do player espelhados no contrato do bridge
    # (tolerante a escapes \'..\') usados no template AngularJS)
    for action in ("play", "pause", "next", "previous", "seek", "select", "volume"):
        assert re.search(rf"\\*['\"]{action}\\*['\"]", js), f"comando {action} ausente"


def test_css_posiciona_icone_no_canto():
    css = (APP / "app.css").read_text(encoding="utf-8")
    assert "position: absolute" in css or "position: fixed" in css
    assert re.search(r"\.md-fab\s*{[^}]*right:", css, re.S), "FAB precisa ancorar à direita"
    assert re.search(r"\.md-fab\s*{[^}]*bottom:", css, re.S), "FAB precisa ancorar embaixo"


def test_mod_informa_velocidade_ao_android_auto():
    """O mod lê a velocidade do veículo e envia ao bridge (→ Android Auto)."""
    js = (APP / "app.js").read_text(encoding="utf-8")
    css = (APP / "app.css").read_text(encoding="utf-8")
    # Leitura da velocidade: streams (electrics.wheelspeed) + engineLua
    assert "streamsUpdate" in js
    assert "wheelspeed" in js
    assert "engineLua" in js
    assert "getVelocity" in js and "3.6" in js, "m/s → km/h"
    # Envio ao bridge com tipo vehicle + mapa/trajeto
    assert "'vehicle'" in js or '"vehicle"' in js
    assert "speedKmh" in js
    assert "trail" in js and "mapName" in js
    # Exibição da velocidade no painel do celular
    assert "md-speed" in js and "md-speed" in css
    # Posição/heading para o mapa do app de navegação
    assert "getPosition" in js and "heading" in js


def test_app_waze_com_mapa_do_beamng():
    """App de navegação Android Auto com o mapa/velocidade do BeamNG."""
    base = ROOT / "beamng-media" / "android" / "app" / "src" / "main"
    manifest = (base / "AndroidManifest.xml").read_text(encoding="utf-8")
    # Categoria NAVIGATION do Android Auto + permissões de template/superfície
    assert "androidx.car.app.CarAppService" in manifest
    assert "androidx.car.app.category.NAVIGATION" in manifest
    assert "androidx.car.app.NAVIGATION_TEMPLATES" in manifest
    assert "androidx.car.app.ACCESS_SURFACE" in manifest
    assert ".BeamNavCarAppService" in manifest
    assert ".BeamNavActivity" in manifest
    # Gradle: dependência da Car App Library
    gradle = (ROOT / "beamng-media" / "android" / "app" / "build.gradle.kts").read_text(encoding="utf-8")
    assert "androidx.car.app:app-projected" in gradle
    # Fontes do app de navegação
    src = base / "java" / "br" / "com" / "beamngmedia" / "app"
    nav_service = (src / "BeamNavCarAppService.kt").read_text(encoding="utf-8")
    assert "NavigationTemplate" in nav_service
    assert "SurfaceCallback" in nav_service
    assert "BeamNavRenderer.draw" in nav_service
    renderer = (src / "BeamNavRenderer.kt").read_text(encoding="utf-8")
    assert "speedKmh" in renderer, "HUD de velocidade no mapa"
    assert "trail" in renderer, "trajeto do BeamNG no mapa"
    assert "mapName" in renderer
    client = (src / "VehicleClient.kt").read_text(encoding="utf-8")
    assert "/api/vehicle" in client


def test_app_tem_conexao_de_celular_real():
    """O modo celular real (ADB Wi-Fi) substitui o emulador como principal."""
    js = (APP / "app.js").read_text(encoding="utf-8")
    css = (APP / "app.css").read_text(encoding="utf-8")
    # Campo de endereço ip:5555 + botão de conexão do celular real
    assert "md-wifi" in js and "md-input" in js
    assert "Conectar celular" in js
    assert "ip:5555" in js
    # O Android Auto parte do aparelho ativo (celular real preferido)
    assert "androidAuto" in js
    # Status distingue celular real de emulador e de demo
    assert "'celular'" in js and "'emulador'" in js and "'demo'" in js
    # CSS do campo Wi-Fi e destaque do celular real
    assert ".md-wifi" in css and ".md-input" in css and ".md-pill.real" in css


def test_bridge_e_app_android_no_lugar():
    assert (ROOT / "beamng-media" / "bridge" / "server.js").exists()
    assert (ROOT / "beamng-media" / "bridge" / "lib" / "state.js").exists()
    manifest = (ROOT / "beamng-media" / "android" / "app" / "src" / "main" /
                "AndroidManifest.xml")
    assert manifest.exists()
    text = manifest.read_text(encoding="utf-8")
    # O Android Auto só enxerga o app por causa deste service
    assert "android.media.browse.MediaBrowserService" in text
    assert ".MediaDeckService" in text
    # Permissões mínimas do app de mídia
    for perm in ("android.permission.INTERNET", "android.permission.READ_MEDIA_AUDIO"):
        assert perm in text


def test_exe_sem_terminal_e_ui_facil():
    """O .exe do bridge roda sem janela de console e abre a UI no navegador."""
    bridge = ROOT / "beamng-media" / "bridge"
    # Patch PE: console (2) → GUI (3) — sem terminal no Windows
    pe = bridge / "tools" / "pe_gui.py"
    assert pe.exists(), "pe_gui.py ausente"
    # Servidor: auto-abre a navegador e tolera a ausência de stdout (GUI)
    server = (bridge / "server.js").read_text(encoding="utf-8")
    assert "BEAMNG_MEDIA_NO_OPEN" in server, "precisa poder desligar o auto-open"
    assert "openBrowser" in server and "start" in server
    assert "function log" in server, "logs tolerantes (GUI sem stdout)"
    # A UI web é o painel fácil do exe
    html = (bridge / "web" / "index.html").read_text(encoding="utf-8")
    assert "Conectar celular" in html
    assert "veh-speed" in html, "card de velocidade do BeamNG"
    assert "btn-aa" in html and "btn-connect" in html


def test_pe_gui_converte_console_em_gui():
    """pe_gui.py troca subsystem 2 (console) → 3 (GUI) num PE válido."""
    import struct
    import subprocess
    import sys
    import tempfile

    # Monta um PE mínimo de teste (MZ + PE32+ + subsystem console)
    data = bytearray(512)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<H", data, 0x80 + 24, 0x20B)
    struct.pack_into("<H", data, 0x80 + 24 + 68, 2)

    pe_script = ROOT / "beamng-media" / "bridge" / "tools" / "pe_gui.py"
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test.exe"
        exe.write_bytes(bytes(data))
        r = subprocess.run([sys.executable, str(pe_script), str(exe)],
                           capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, r.stdout + r.stderr
        assert "GUI" in r.stdout
        patched = exe.read_bytes()
        subsystem = struct.unpack_from("<H", patched, 0x80 + 24 + 68)[0]
        assert subsystem == 3, f"subsystem deveria ser 3 (GUI), veio {subsystem}"
        # Idempotente: rodar de novo não quebra
        r2 = subprocess.run([sys.executable, str(pe_script), str(exe)],
                            capture_output=True, text=True, timeout=30)
        assert r2.returncode == 0


def test_avd_de_referencia_android_13_4gb():
    """O emulador de referência precisa ser Android 13 com 4 GB de RAM."""
    setup = (ROOT / "beamng-media" / "scripts" / "beamng_media_emulator_setup.sh")
    assert setup.exists()
    text = setup.read_text(encoding="utf-8")
    assert "android-33" in text, "API 33 = Android 13"
    assert "4096" in text, "4 GB de RAM (hw.ramSize=4096)"
