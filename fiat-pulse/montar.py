#!/usr/bin/env python3
"""Monta o mod do Fiat Pulse para o BeamNG.drive.

A pasta `base/` guarda o carro gerado pelo *Template Car Generator* oficial
(BeamNGpy, licenca MIT - ver LICENSE-beamngpy.txt).  Este script pega essa base
e transforma no Pulse: motor 1.0 turbo flex, cambio, cores brasileiras, nome,
creditos, e empacota no zip com a estrutura de mods do jogo.

    PYTHONDONTWRITEBYTECODE=1 python3 montar.py

Somente biblioteca padrao.  Reexecucao gera zip identico.
"""

import json
import os
import re
import shutil
import zipfile

AQUI = os.path.dirname(os.path.abspath(__file__))
BASE = os.path.join(AQUI, "base", "vehicles", "fiat_pulse")
MOD = os.path.join(AQUI, "mod")
DEST = os.path.join(MOD, "vehicles", "fiat_pulse")
ZIP = os.path.join(AQUI, "fiat_pulse.zip")

VEICULO = "fiat_pulse"
NOME = "Fiat Pulse"
AUTOR = "BeamNG template (MIT) + adaptacao"

# --- Fiat Pulse 1.0 Turbo 200 Flex (medidas de fabrica) ---------------------
COMPRIMENTO = 4.10
LARGURA = 1.78
ALTURA = 1.63
ENTRE_EIXOS = 2.53
PESO = 1180  # kg, ordem de marcha

# Curva de torque do 1.0 T200 flex: 200 Nm de 1750 a 3500 rpm,
# 130 cv (95,6 kW) a 5750 rpm -> 159 Nm nesse ponto.
CURVA = """        "torque":[
            ["rpm", "torque"],
            [0, 0],
            [500, 55],
            [800, 95],
            [1000, 125],
            [1250, 160],
            [1500, 190],
            [1750, 200],
            [2000, 200],
            [2500, 200],
            [3000, 200],
            [3500, 200],
            [4000, 197],
            [4500, 190],
            [5000, 181],
            [5500, 169],
            [5750, 159],
            [6000, 152],
            [6250, 145],
            [6500, 138],
            [7000, 118],
            [7500, 92],
        ],"""

# Cores de fabrica no Brasil (nome : [r, g, b, a], metalico, rugosidade)
CORES = [
    ("Vermelho Montecarlo", [0.620, 0.045, 0.055, 1.40], 0.35, 0.34),
    ("Branco Banchisa", [0.950, 0.950, 0.930, 1.40], 0.05, 0.42),
    ("Prata Bossa Nova", [0.620, 0.630, 0.650, 1.40], 0.80, 0.30),
    ("Cinza Sao Paulo", [0.300, 0.310, 0.320, 1.40], 0.60, 0.34),
    ("Preto Vulcano", [0.030, 0.030, 0.035, 1.40], 0.45, 0.30),
    ("Azul Amalfi", [0.045, 0.130, 0.360, 1.40], 0.60, 0.30),
]
COR_PADRAO = "Vermelho Montecarlo"

CREDITOS = """Fiat Pulse para BeamNG.drive
============================

Modelo de fisica, carroceria, suspensao e direcao: Template Car Generator
do BeamNGpy (BeamNG GmbH), licenca MIT - texto completo em
BEAMNG_TEMPLATE_LICENSE.txt.

Ajustes desta versao (motor 1.0 turbo, cambio, cores, massa, nome):
adaptacao do mod.

Medidas usadas: 4,10 x 1,78 x 1,63 m, entre-eixos 2,53 m, ~1180 kg.
Suspensao: MacPherson na frente, eixo de torcao atras (como no carro real).
"""


def le(caminho):
    with open(caminho, encoding="utf-8") as f:
        return f.read()


def troca(texto, velho, novo, n=1):
    """Troca exatamente n ocorrencias; explode se o arquivo nao for o esperado."""
    achou = texto.count(velho)
    if achou != n:
        raise SystemExit(f"esperava {n} ocorrencia(s), achei {achou}: {velho[:60]!r}")
    return texto.replace(velho, novo)


def main_jbeam():
    t = le(os.path.join(BASE, "template_car.jbeam"))
    t = troca(t, '[], "template_car_electricMotor", "Engine"]',
                 '[], "template_car_engine", "Engine"]')
    t = troca(t, '"authors":"BeamNG"', f'"authors":"{AUTOR}"')
    return t


def config():
    t = le(os.path.join(BASE, "default.pc"))
    t = troca(
        t,
        '    "template_car_differential_electric_R":"template_car_differential_R_electric",\n',
        '    "template_car_differential":"template_car_differential_F",\n',
    )
    t = troca(t, '"template_car_engine":"template_car_electricMotor"',
                 '"template_car_engine":"template_car_engine"')
    t = troca(t, '    "template_car_hub_F":',
                 '    "template_car_transmission":"template_car_transmission_5M",\n'
                 '    "template_car_hub_F":')
    return t


def motor():
    t = le(os.path.join(BASE, "template_car_engine.jbeam"))
    # o motor a combustao e a primeira parte do arquivo; os eletricos vem depois
    corte = '"template_car_electricMotor": {'
    cabeca, resto = t.split(corte, 1)
    velho = re.search(r'        "torque":\[.*?\n        \],', cabeca, re.S)
    if not velho:
        raise SystemExit("nao achei a curva de torque do motor")
    cabeca = cabeca[:velho.start()] + CURVA + cabeca[velho.end():]
    cabeca = troca(cabeca, '"idleRPM":1000,', '"idleRPM":800,')
    cabeca = troca(cabeca, '"maxRPM":6900,', '"maxRPM":6500,')
    cabeca = troca(cabeca, '"name":"1.5L DOHC I4 Engine"', '"name":"1.0 Turbo 200 12v Flex"')
    cabeca = troca(cabeca, '"highShiftUpRPM":6600,', '"highShiftUpRPM":6200,')
    cabeca = troca(cabeca, '"authors":"BeamNG"', f'"authors":"{AUTOR}"')
    t = cabeca + corte + resto
    # cambio: o template tem 5 marchas + re; so renomeia
    t = troca(t, '"uiName":"Gearbox"', '"uiName":"Cambio 5 marchas"')
    t = troca(t, '"name":"5-Speed Manual Transmission"', '"name":"Cambio 5 marchas"')
    return t


def fichas():
    info = {
        "Name": NOME,
        "Author": AUTOR,
        "Type": "Car",
        "Value": 95000,
        "default_pc": "default",
        "defaultPaintName1": COR_PADRAO,
        "paints": {},
    }
    for nome, cor, metalico, rugosidade in CORES:
        info["paints"][nome] = {
            "baseColor": cor,
            "metallic": metalico,
            "roughness": rugosidade,
            "clearcoat": 0.6,
            "clearcoatRoughness": 0.08,
        }
    padrao = {
        "Configuration": "Default",
        "Description": "1.0 Turbo 200 Flex",
        "Config Type": "Factory",
        "defaultPaintName1": COR_PADRAO,
    }
    return (json.dumps(info, indent=4, ensure_ascii=False) + "\n",
            json.dumps(padrao, indent=4, ensure_ascii=False) + "\n")


def massa_total():
    """Soma os pesos dos nos de todos os jbeam (massa do carro no jogo)."""
    total = 0.0
    for nome in sorted(os.listdir(DEST)):
        if not nome.endswith(".jbeam"):
            continue
        peso = None
        for linha in le(os.path.join(DEST, nome)).splitlines():
            achado = re.search(r'"nodeWeight":\s*([0-9.]+)', linha)
            if achado:
                peso = float(achado.group(1))
            if re.match(r'\s*\["[^"]+",\s*-?[0-9.]', linha) and peso is not None:
                total += peso
    return total


def main():
    if os.path.exists(MOD):
        shutil.rmtree(MOD)
    os.makedirs(DEST)
    for nome in sorted(os.listdir(BASE)):
        if nome not in ("info.json", "info_default.json", "template_car.jbeam",
                        "default.pc", "template_car_engine.jbeam"):
            shutil.copy(os.path.join(BASE, nome), os.path.join(DEST, nome))
    escritos = {
        "template_car.jbeam": main_jbeam(),
        "default.pc": config(),
        "template_car_engine.jbeam": motor(),
    }
    escritos["info.json"], escritos["info_default.json"] = fichas()
    for nome, conteudo in escritos.items():
        with open(os.path.join(DEST, nome), "w", encoding="utf-8") as f:
            f.write(conteudo)
    for nome, conteudo in (
        ("BEAMNG_TEMPLATE_LICENSE.txt", le(os.path.join(AQUI, "LICENSE-beamngpy.txt"))),
        ("CREDITOS.txt", CREDITOS),
    ):
        with open(os.path.join(DEST, nome), "w", encoding="utf-8") as f:
            f.write(conteudo)

    if os.path.exists(ZIP):
        os.remove(ZIP)
    arquivos = []
    for raiz, _, nomes in os.walk(MOD):
        for nome in nomes:
            caminho = os.path.join(raiz, nome)
            arquivos.append((caminho, os.path.relpath(caminho, MOD).replace(os.sep, "/")))
    with zipfile.ZipFile(ZIP, "w", zipfile.ZIP_DEFLATED) as z:
        for caminho, interno in sorted(arquivos, key=lambda x: x[1]):
            info = zipfile.ZipInfo(interno, date_time=(2026, 12, 22, 12, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(caminho, "rb") as f:
                z.writestr(info, f.read())

    print(f"{os.path.basename(ZIP)}: {len(arquivos)} arquivos, "
          f"{os.path.getsize(ZIP) // 1024} KB")
    print(f"massa somada dos nos: {massa_total():.0f} kg")


if __name__ == "__main__":
    main()
