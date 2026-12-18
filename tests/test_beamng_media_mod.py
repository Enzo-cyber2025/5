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


def test_avd_de_referencia_android_13_4gb():
    """O emulador de referência precisa ser Android 13 com 4 GB de RAM."""
    setup = (ROOT / "beamng-media" / "scripts" / "beamng_media_emulator_setup.sh")
    assert setup.exists()
    text = setup.read_text(encoding="utf-8")
    assert "android-33" in text, "API 33 = Android 13"
    assert "4096" in text, "4 GB de RAM (hw.ramSize=4096)"
