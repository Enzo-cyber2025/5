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
│   ├─ adb reverse tcp:8377 ──────────────┐              │
│   └─ Desktop Head Unit (Android Auto) ──┼──► DHU       │
└─────────────────────────────────────────┼──────────────┘
                                          │ túnel adb
                    ┌─────────────────────▼──────────────┐
                    │ Dispositivo emulado: Android 13,   │
                    │ 4 GB de RAM (AVD BeamNGMedia13)    │
                    │  app MediaDeck (APK)               │
                    │   ├─ player + MediaBrowserService  │
                    │   └─ Android Auto (app real) ◄─────┼── se conecta ao
                    └────────────────────────────────────┘   head unit do carro
```

## Peças

| Peça | Caminho | Papel |
|---|---|---|
| Mod do BeamNG | `beamng-mod/` | Ícone no canto → painel "celular" (player, faixas, botões) |
| Bridge (software de apoio) | `bridge/` | REST na porta 8377, fila de comandos, gerência do emulador e do DHU |
| App Android | `android/` | App "MediaDeck" do emulador: player + `MediaBrowserService` (o que o Android Auto consome) |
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

### 3. Suba o dispositivo emulado (Android 13, 4 GB)

Requer Android SDK + Java 17 no PC:

```bash
bash beamng-media/scripts/beamng_media_emulator_setup.sh dist/MediaDeck.apk
```

O script cria o AVD `BeamNGMedia13` (API 33, `hw.ramSize=4096`), inicia o
emulador, instala o APK, abre o app e monta o `adb reverse tcp:8377` — o app
no emulador passa a falar com o bridge como se fosse o próprio PC.

### 4. Conecte ao Android Auto real

O Android Auto funciona em dois papéis: o **app** (no telefone/emulador) e o
**head unit** (a tela do carro). O MediaDeck entrega os dois lados:

- o app publica um **`MediaBrowserService`** — é exatamente o mecanismo que o
  Android Auto usa para listar apps de mídia;
- o bridge baixa e executa o **Desktop Head Unit (DHU) oficial do Google**
  (requer Java 11+): com o DHU rodando, pare o Android Auto no emulador (ou
  no seu celular real) e conecte-o ao "carro" via USB/Wi-Fi. O MediaDeck
  aparece como fonte de mídia no head unit.

Por botão: toque em **Android Auto** no celular (no jogo ou na web) — o
bridge instala/inicia o DHU e abre o modo carro no emulador. Por linha de
comando:

```bash
curl -X POST http://127.0.0.1:8377/api/android-auto/start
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
| `/api/emulator[/start|stop|install]` | GET/POST | Gerencia o AVD Android 13 (4 GB) |
| `/api/android-auto[/install|start|stop]` | GET/POST | Desktop Head Unit do Android Auto |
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
