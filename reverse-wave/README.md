# Onda Reversa — Android

App Android separado do GGUF-Chat existente neste repositório. Ele captura o
microfone, inverte a polaridade de cada amostra PCM e reproduz o resultado em
tempo real. A operação é **x → -x**: pico vira vale e vale vira pico; a ordem
do tempo não é invertida.

## Funcionalidades

- Seletor em formato de caixinha com microfone e seta para escolher:
  - microfone interno;
  - fones cabeados, USB/BLE e Bluetooth com entrada de microfone conectado.
- Captura PCM16 mono em blocos de aproximadamente 20 ms e saída PCM16 estéreo.
- **Vulkan compute shader** para inverter os samples na GPU quando disponível.
  O loader é dinâmico (`dlopen`), e falha de inicialização ou de processamento
  faz fallback automático para a CPU, sem encerrar a captura.
- Fallback CPU idêntico em Java/nativo, inclusive saturação de `-32768` para
  `32767` (PCM16 não tem `+32768`).
- Botão **Escolher mídia** usa `ACTION_OPEN_DOCUMENT` para áudio. A mídia é
  reproduzida em loop e o Android mistura sua saída com o `AudioTrack` invertido.
  **Sem mídia** deixa apenas o microfone invertido.
- Permissão de microfone, foco de áudio, troca de rota durante a execução e
  desligamento seguro dos recursos.
- Visualização das formas de onda original e invertida.

> **Atenção:** use fone de ouvido. Sem fone, o microfone pode capturar a saída e
> produzir realimentação (eco/chiado). O app não tenta esconder esse efeito
> físico. A captura de fone usa o preset `VOICE_COMMUNICATION` e
> `AudioRecord.setPreferredDevice` (API 23+) para selecionar a fonte. Em API
> 31+, o app também abre o modo de comunicação e seleciona um dispositivo de
> saída (`sink`) compatível entre os disponíveis; em versões anteriores usa
> modo de comunicação e SCO quando aplicável. A escolha exata ainda pode
> depender das restrições do roteamento do sistema e precisa ser testada no
> aparelho e no fone.

## Compilação

Requisitos: JDK 17, Android SDK Platform 35, Android NDK com CMake 3.22.1 e
Gradle 8.7 (o wrapper está incluído).

```bash
cd reverse-wave
export ANDROID_HOME=/caminho/do/android-sdk
./gradlew assembleDebug
```

O APK debug será gerado em `app/build/outputs/apk/debug/app-debug.apk`. Para um
APK de release assinado, configure a assinatura local conforme o Android Studio;
nenhuma chave privada é incluída no repositório.

O shader fonte está em `app/src/main/jni/invert.comp` e o binário SPIR-V já está
em `app/src/main/assets/invert.comp.spv`. Para regerar o binário com
`glslangValidator`:

```bash
glslangValidator -V --target-env vulkan1.0 \
  app/src/main/jni/invert.comp -o app/src/main/assets/invert.comp.spv
```

## Testes no host

Não é necessário Android SDK nem GPU para os testes básicos:

```bash
python3 reverse-wave/host_tests/run_host_tests.py
```

Eles executam o código CPU nativo para todos os 65.536 valores PCM16, validam o
cabeçalho SPIR-V e fazem parse de todos os XMLs do app. O comportamento em um
aparelho físico ainda precisa ser validado com microfone, fone e mídia reais;
Vulkan por software em emulador não comprova desempenho em GPU física.

## APK e evidência do GitHub Actions

O workflow `Onda Reversa APK` gerou a entrega em `../.delivery/Onda-Reversa.apk`
(com cópia local em `../entrega/Onda-Reversa.apk`), para as três ABIs do projeto.
O run, o hash SHA-256, os offsets, a verificação de estrutura e o resultado do
`apksigner` estão documentados em `BUILD_EVIDENCE.md`. O APK não foi instalado
ou lançado porque este ambiente não possui ADB/dispositivo.
