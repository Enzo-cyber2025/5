# MediaDeck — sistema multimídia para BeamNG.drive com Android Auto

Mod para **BeamNG.drive** que cria um sistema de multimídia nos carros: um
**ícone no canto da tela** abre o "celular" do veículo, ligado a um
**dispositivo emulado (Android 13, 4 GB de RAM)** que por sua vez se conecta
ao **Android Auto real** do carro. O **GitHub Actions** gera e testa todo o
software de apoio (APK, mod e ponte).

```
┌────────────────────────── PC ──────────────────────────┐
│  BeamNG.drive                                          │
│   └─ mod MediaDeck (ícone no canto → tela do celular)  │
│            │ REST http://127.0.0.1:8377                │
│            ▼                                           │
│  bridge (node beamng-media/bridge/server.js)           │
│   ├─ fila de comandos · espelho web · mock local       │
│   ├─ celular real (ADB USB/Wi-Fi) ◄── preferido        │
│   ├─ emulador Android 13 (4 GB) ◄──── fallback         │
│   └─ Desktop Head Unit (Android Auto) ──► DHU          │
└─────────────────────────┬──────────────────────────────┘
                          │ túnel adb reverse :8377
        ┌─────────────────▼──────────────┐  ┌────────────▼─────────────┐
        │ CELULAR REAL (preferido)       │  │ Emulador (fallback)      │
        │  Android Auto direto dele      │  │  AVD BeamNGMedia13       │
        │  app MediaDeck (APK)           │  │  Android 13 · 4 GB RAM   │
        │  USB ou Wi-Fi ip:5555          │  └──────────────────────────┘
        └────────────────────────────────┘
```

**Modo celular real:** conecte seu aparelho (USB com depuração, ou Wi-Fi com
`ip:5555`) pelo campo **Conectar celular** no painel — ele **substitui o
emulador** como dispositivo principal e o **Android Auto vem direto dele**
(o app abre no celular e o DHU no PC faz o papel do carro). Sem aparelho, o
emulador e o modo demo mantêm tudo funcionando.

## Velocidade no Android Auto + BeamNG Nav (o "Waze do BeamNG")

O mod lê a **velocidade real do veículo** (streams `electrics.wheelspeed` +
`bngApi.engineLua` com `getVelocity()`), envia ao bridge (`/api/vehicle`)
junto com **posição, heading, nome do mapa e trajeto** — e o app **BeamNG Nav**
desenha tudo no Android Auto:

- **NavigationTemplate** do Android Auto (categoria NAVIGATION) com o mapa
  desenhado na superfície: trajeto real do BeamNG, carro rotacionado e
  **HUD de velocidade**;
- o mesmo mapa roda em modo standalone no celular (`BeamNG Nav`);
- o painel do celular no jogo também mostra a velocidade enviada.

Fluxo: `mod (streams/engineLua) → POST /api/events {type:'vehicle'} →
GET /api/vehicle → VehicleClient → BeamNavRenderer (Android Auto)`.

## Pacote de entrega (.zip com o mod e o .exe)

O `.delivery/BeamNGMediaDeck-dist.zip` traz **só duas coisas**:

1. **`BeamNGMediaDeck.zip`** — o mod, para descompactar em `User folder/mods/`;
2. **`MediaDeckBridge.exe`** — o software de apoio compilado para Windows x64
   (Bun standalone, roda sem Node instalado) em `http://127.0.0.1:8377`.

**Sem terminal:** o `.exe` é um programa GUI (subsystem 3, garantido por
`tools/pe_gui.py`) — dois cliques e **não abre janela de prompt**; ele sobe
em silêncio e **abre o navegador já na interface** (conectar celular,
velocidade do BeamNG, Android Auto, player). Para desligar, feche o
serviço pelo gerenciador ou use `BEAMNG_MEDIA_NO_OPEN=1` para não abrir o
navegador automaticamente.

## Peças

| Peça | Caminho | Papel |
|---|---|---|
| Mod do BeamNG | `beamng-mod/` | Ícone no canto → painel "celular" (player, faixas, **velocidade**) |
| Bridge (software de apoio) | `bridge/` | REST na porta 8377, fila de comandos, **celular real (ADB)**, emulador, DHU e **estado do veículo** |
| App Android | `android/` | MediaDeck (player) + **BeamNG Nav** (o "Waze do BeamNG" no Android Auto) |
| Setup do emulador | `scripts/beamng_media_emulator_setup.sh` | Cria o AVD **Android 13 com 4 GB de RAM**, instala o APK, monta o túnel |
| Teste no emulador | `scripts/beamng_media_test_emulator.py` | Valida RAM/API, APK, serviço de mídia e ponte com o bridge |
| GitHub Actions | `.github/workflows/beamng-media-*.yml` | CI, build + release (APK assinado + mod zip) e teste real no emulador |

## Como usar

### 1. Suba o software de apoio (bridge)

```bash
node beamng-media/bridge/server.js
# → [MediaDeck] bridge em http://127.0.0.1:8377
```

Sem Android SDK ele roda mesmo assim, num **modo demo** (mock local com
faixas de demonstração) — o mod já funciona. Abra `http://127.0.0.1:8377/`
para ver o espelho do celular no navegador.

### 2. Instale o mod no BeamNG

Baixe `BeamNGMediaDeck.zip` na
[release `beamng-media-*`](../../releases) (gerada pelo Actions) e
descompacte em `User folder/mods/`. No jogo: **Apps → MediaDeck** — o ícone
aparece no canto; deixe-o ancorado no canto da tela. Clique para abrir o
celular: player, volume, lista de faixas e os botões **Emulador** e
**Android Auto**.

### 3. Conecte um celular real (opcional, substitui o emulador)

Abra o painel no jogo (ou `http://127.0.0.1:8377/`), digite o `ip:5555` do
seu celular (Depuração USB + Depuração sem fio ativas) e toque em
**Conectar celular**. O bridge faz `adb connect`, monta o túnel
`adb reverse tcp:8377` e o aparelho passa a ser o **dispositivo principal** —
o ícone no jogo muda para "celular" (verde). Também funciona via USB
(`adb devices` já o enxerga).

### 4. Emulador de fallback (Android 13, 4 GB)

Sem celular real, o emulador de referência mantém a demo completa. Requer
Android SDK + Java 17 no PC:

```bash
bash beamng-media/scripts/beamng_media_emulator_setup.sh dist/MediaDeck.apk
```

O script cria o AVD `BeamNGMedia13` (API 33, `hw.ramSize=4096`), inicia o
emulador, instala o APK, abre o app e monta o `adb reverse tcp:8377`.

### 5. Android Auto direto do aparelho

O Android Auto funciona em dois papéis: o **app** (no celular) e o
**head unit** (a tela do carro). O MediaDeck entrega os dois lados:

- o app publica um **`MediaBrowserService`** — é exatamente o mecanismo que o
  Android Auto usa para listar apps de mídia;
- o bridge baixa e executa o **Desktop Head Unit (DHU) oficial do Google**
  (requer Java 11+): com o DHU rodando, toque em **Android Auto** — o bridge
  **abre o app Android Auto direto no celular real** (ou no emulador, como
  fallback) e ele se conecta ao "carro" (DHU no PC) via USB/Wi-Fi. O
  MediaDeck aparece como fonte de mídia no head unit.

Por linha de comando:

```bash
curl -X POST http://127.0.0.1:8377/api/android-auto/start
curl -X POST http://127.0.0.1:8377/api/device/connect \
  -H 'Content-Type: application/json' -d '{"address":"192.168.0.10:5555"}'
curl http://127.0.0.1:8377/api/android-auto
```

Variáveis: `AA_DHU_DIR` (onde instalar), `AA_DHU_URL` (fonte do zip).

## API REST do bridge (resumo)

| Rota | Método | Uso |
|---|---|---|
| `/api/state` | GET | Estado agregado (player, dispositivo, Android Auto) |
| `/api/command` | POST | `play, pause, toggle, stop, next, previous, seek, select, volume` |
| `/api/commands?after=ID` | GET | Fila lida pelo app Android (túnel adb reverse) |
| `/api/events` | POST | App Android reporta player/dispositivo/tracks |
| `/api/device` | GET | Dispositivo ativo (`kind: real\|emulated\|none`) |
| `/api/device/connect` | POST | Conecta celular real: `{address:"ip:5555"}` (ADB Wi-Fi) |
| `/api/device/disconnect` | POST | Desconecta o celular real |
| `/api/device/app` | POST | Abre o app MediaDeck no aparelho ativo |
| `/api/emulator[/start|stop|install]` | GET/POST | AVD Android 13 (4 GB) — fallback |
| `/api/android-auto[/install|start|stop]` | GET/POST | DHU + app Android Auto **direto do aparelho** |
| `/` | GET | Espelho do celular no navegador |

Porta: `BEAMNG_MEDIA_PORT` (padrão `8377`).

## GitHub Actions (software de apoio)

| Workflow | Dispara em | O que faz |
|---|---|---|
| `beamng-media-ci.yml` | push/PR em `beamng-media/**` | Sintaxe do bridge/UI, estrutura do mod, **16 testes** (bridge + contratos) |
| `beamng-media-release.yml` | push em `beamng-media/**` | Compila o APK (Gradle 8.7 + AGP 8.5.2), assina, empacota o mod em zip e **publica a release** com sha256 |
| `beamng-media-emulator.yml` | push nos testes ou manual | Sobe o **emulador Android 13 com 4 GB de RAM** no runner, instala o APK e roda o teste real (`scripts/beamng_media_test_emulator.py`) |

Assinatura do APK: o CI gera um keystore efêmero; para assinatura estável
entre releases, crie o secret do repositório `BEAMNG_MEDIA_KEYSTORE_B64`
(base64 do `.keystore`).

## Testes locais

```bash
python3 -m pip install pytest
python3 -m pytest tests/test_beamng_media_bridge.py tests/test_beamng_media_mod.py -v
cd beamng-media/bridge && npm run check   # sintaxe Node
```

## Limites conhecidos

- O protocolo fechado do Android Auto exige o **DHU oficial** para a projeção;
  o MediaDeck não reimplementa o protocolo — ele se integra pelas APIs
  públicas (`MediaBrowserService`) e pelo DHU.
- O emulador de CI usa GPU por software (SwiftShader): serve para validar
  integração, não para jogar.
- O BeamNG não expõe áudio do veículo para mods; o som toca no dispositivo
  emulado (que é quem "serve" o Android Auto), e o jogo espelha o estado.
