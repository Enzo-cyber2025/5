# MediaDeck — multimídia nos carros do BeamNG com Android Auto

Documento técnico do sistema descrito em [`beamng-media/README.md`](../beamng-media/README.md).

## Objetivo

Criar, dentro do BeamNG.drive, um sistema de multimídia nos carros com:

1. um **ícone no canto** da tela que abre o "celular" do veículo;
2. um **dispositivo emulado de referência: Android 13 (API 33) e 4 GB de RAM**;
3. conexão do dispositivo ao **Android Auto real** (head unit do carro);
4. **GitHub Actions** como fábrica do software de apoio (APK, mod, testes).

## Arquitetura

```
BeamNG (UI app AngularJS) ──REST :8377──► bridge Node.js ◄──REST── app Android (emulador)
                                               │                      ▲
                                               ├── adb reverse :8377 ──┘
                                               ├── gerencia AVD (API 33, 4096 MB)
                                               └── Desktop Head Unit (Android Auto real)
```

### 1. Mod do BeamNG (`beamng-media/beamng-mod/`)

* `mod_info.lua` — metadados no formato do BeamNG (`M.name`, `M.version`, `return M`).
* `ui/modules/apps/BeamNGMediaDeck/app.js` — diretiva
  `angular.module('beamng.apps').directive('appBeamngMediaDeck', ...)`,
  padrão dos apps do jogo. O template tem:
  * `.md-fab` — **ícone no canto** (ancorado `right/bottom`, `pointer-events`
    só no botão, para não bloquear o jogo);
  * `.md-panel` — o "celular": status do bridge/emulador/Android Auto,
    player (play/pause/próxima/anterior, seek, volume), lista de faixas e os
    botões **Emulador** e **Android Auto**.
* `app.css` — visual dark consistente com o jogo.

Comunicação: `fetch('http://127.0.0.1:8377/api/...')` a cada 1,5 s. O mesmo
contrato REST é usado pela web do bridge e pelo app Android — três clientes,
um servidor.

### 2. Bridge (`beamng-media/bridge/`) — software de apoio

Node.js **sem dependências externas** (`node server.js`).

* `server.js` — HTTP + CORS + arquivos estáticos (`web/`).
* `lib/state.js` — estado agregado, **mock do player** (demo sem aparelho),
  fila de comandos (`pushCommand`/`commandsAfter`) e log de eventos.
* `lib/adb.js` — detecção de `adb`/`emulator`/`avdmanager` e execução com
  timeout (nunca trava o event loop).
* `lib/device.js` — **dispositivo ativo**: classifica aparelhos do `adb
  devices` em `real` (celular físico, USB ou Wi-Fi `ip:5555`) e `emulated`
  (AVD), com preferência pelo **real**; faz `adb reverse`, conecta/desconecta
  o celular pela rede, abre o app e o Android Auto no aparelho ativo. Um
  evento `device` recente (< 15 s) não é apagado pelo refresh sem adb.
* `lib/emulator.js` — cria/ajusta o AVD **BeamNGMedia13**
  (`hw.ramSize=4096`, system image `android-33;google_apis;x86_64`) — o
  fallback de demo quando não há celular real.
* `lib/androidauto.js` — baixa o **Desktop Head Unit oficial do Google**,
  executa (Java 11+) e **abre o Android Auto direto no aparelho ativo**.
* `web/` — espelho do celular no navegador (mesmo contrato REST).

Contrato REST (porta `BEAMNG_MEDIA_PORT`, padrão 8377):

| Rota | Método | Payload/retorno |
|---|---|---|
| `/api/health` | GET | `{ok, version, uptimeMs}` |
| `/api/state` | GET | `{bridge, source: mock\|device, player, tracks, device, androidAuto, emulator}` |
| `/api/tracks` | GET | `{tracks:[{id,title,artist,durationMs}]}` |
| `/api/command` | POST | `{action, args}` → enfileira; sem aparelho, executa no mock |
| `/api/commands?after=N` | GET | fila consumida pelo app Android |
| `/api/events` | POST | `{type: player\|device\|tracks\|androidAuto, ...}` |
| `/api/device` | GET | dispositivo ativo: `{kind: real\|emulated\|none, serial, model, ...}` |
| `/api/device/connect` | POST | `{address:"ip:5555"}` → `adb connect` (celular real) |
| `/api/device/disconnect` | POST | `adb disconnect` do celular real |
| `/api/device/app` | POST | abre o app MediaDeck no aparelho ativo |
| `/api/emulator`, `/start\|stop\|install` | GET/POST | AVD Android 13 (4 GB) — fallback |
| `/api/android-auto`, `/install\|start\|stop` | GET/POST | DHU + Android Auto no aparelho ativo |

Fluxo de um toque no jogo até o áudio no emulador:

1. UI do mod → `POST /api/command {action:"play"}` → fila + mock (se houver);
2. app Android, via `adb reverse`, faz `GET /api/commands?after=lastId`;
3. aplica no `PlayerEngine` e reporta `POST /api/events {type:"player"}`;
4. o próximo `GET /api/state` (mod/web) mostra `source:"device"`.

### 3. App Android (`beamng-media/android/`) — APK do emulador

Kotlin, **zero dependências externas** (só framework Android):

* `PlayerEngine.kt` — motor único de reprodução (`MediaPlayer`), lista de
  faixas do `MediaStore` e **faixas demo em WAV** geradas no cache quando o
  emulador não tem músicas (5 tons com envelope, 9 s cada).
* `TrackRepository.kt` — `MediaStore.Audio` + fallback demo.
* `BridgeClient.kt` — REST puro (`HttpURLConnection`), timeouts de 1,5–2,5 s.
* `MediaDeckService.kt` — `MediaBrowserService` + `MediaSession` +
  notificação de mídia + polling da fila de comandos. **Este service é o
  ponto de integração do Android Auto**: o app do Google lista serviços com
  o intent `android.media.browse.MediaBrowserService` e publica as faixas
  como `MediaBrowser.MediaItem` navegáveis no head unit.
* `MainActivity.kt` — espelho do celular: player, faixas, permissão de áudio
  (`READ_MEDIA_AUDIO` no Android 13) e botões para acionar emulador/DHU via
  bridge.

`minSdk 26`, `targetSdk 33`, `compileSdk 34`; Gradle 8.7 + AGP 8.5.2 +
Kotlin 1.9.24 (pinados nos workflows).

### 4. Android Auto real

O Android Auto tem app + head unit. O MediaDeck cobre os dois lados pela via
pública:

* **lado app**: `MediaBrowserService` do APK — mesmo mecanismo de qualquer
  app de música compatível com Android Auto;
* **lado head unit**: Desktop Head Unit (DHU) do Google, baixado/executado
  pelo bridge (`curl` + `unzip` + Java). Com o DHU no ar, o Android Auto do
  emulador (ou de um celular físico, via USB/Wi-Fi) se conecta ao "carro" e
  vê o MediaDeck como fonte de mídia.

O protocolo proprietário de projeção do Android Auto **não** é
reimplementado — é exatamente o que o DHU oficial entrega.

## GitHub Actions

| Workflow | Gatilho | Jobs |
|---|---|---|
| `beamng-media-ci.yml` | push/PR nos caminhos do projeto | sintaxe Node/JS, estrutura Lua/XML, **pytest** (`tests/test_beamng_media_bridge.py`, `tests/test_beamng_media_mod.py`) |
| `beamng-media-release.yml` | push nos caminhos do projeto | `apk` (licenças SDK do runner → `gradle assembleRelease` → keystore → `apksigner`) · `mod` (zip + conferência do conteúdo) · `release` (`gh release create/upload` com sha256) |
| `beamng-media-emulator.yml` | push nos testes / `workflow_dispatch` | compila debug, `sudo chmod a+rw /dev/kvm`, `reactivecircus/android-emulator-runner@v2` com **api-level 33, ram-size 4096M**, sobe o bridge e roda `scripts/beamng_media_test_emulator.py` |

Assinatura: secret opcional `BEAMNG_MEDIA_KEYSTORE_B64` (keystore em base64);
sem ele, o CI gera um keystore efêmero por execução e emite `::notice::`.

## Testes

* `tests/test_beamng_media_bridge.py` (9 testes): health, estado inicial do
  mock, play/select/next, validação de ação desconhecida (400), fila de
  comandos, evento `player` assumindo `source=device`, 404 e a web espelho.
* `tests/test_beamng_media_mod.py` (7 testes): `mod_info.lua`, diretiva
  `appBeamngMediaDeck`, rotas do bridge chamadas pela UI, âncora do FAB no
  canto, presença do `MediaBrowserService` no Manifest e AVD de referência
  (API 33 + 4096).
* `scripts/beamng_media_test_emulator.py` (emulador real): RAM ≥ ~4 GB,
  API 33, instalação do APK, `MainActivity`, `MediaDeckService` registrado,
  túnel `adb reverse`, estado `source=device` após comando e aceitação do
  `play`.

## Operação típica

```bash
# 1. bridge
node beamng-media/bridge/server.js

# 2. emulador (Android 13, 4 GB) + APK
bash beamng-media/scripts/beamng_media_emulator_setup.sh dist/MediaDeck.apk

# 3. Android Auto (Desktop Head Unit)
curl -X POST http://127.0.0.1:8377/api/android-auto/start

# 4. jogo: instale BeamNGMediaDeck.zip em User folder/mods/ e abra o app MediaDeck
```

## Limites e notas

* O DHU exige Java 11+ e download de `dl.google.com`; sem rede/Java o bridge
  responde `ok:false` com o motivo, sem derrubar o resto do sistema.
* Emulador de CI usa SwiftShader (GPU por software): integração, não jogabilidade.
* O BeamNG não fornece hook de áudio do veículo ao mod; o som nasce no
  dispositivo emulado e o jogo apenas espelha/comanda o estado.
