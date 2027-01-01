# Onda Reversa — Android

App Android separado do GGUF-Chat existente neste repositório. Ele captura o
microfone, inverte a polaridade de cada amostra PCM e reproduz o resultado em
tempo real. A operação de inversão é **x → -x**; a ordem do tempo não é
invertida.

## Funcionalidades

- Seletor para microfone interno ou fone cabeado, USB/BLE e Bluetooth com
  entrada de microfone conectado.
- Captura PCM16 mono em blocos de aproximadamente 5 ms e saída PCM16 mono.
  A saída mono reduz a soma acústica do mesmo sinal nos dois canais.
- **Vulkan compute shader** para inverter os samples na GPU quando disponível.
  O loader é dinâmico (`dlopen`), e falha de inicialização ou de processamento
  faz fallback automático para a CPU.
- Fallback CPU com saturação de `-32768` para `32767`.
- Tentativa de captura `UNPROCESSED` somente quando o dispositivo declara
  suporte. Nos demais presets, AGC e redução de ruído são desligados quando
  os efeitos estão disponíveis; presets de comunicação podem habilitar AEC.
  O suporte exato depende do aparelho e precisa ser verificado no hardware.
- Botão **Escolher mídia** usa `ACTION_OPEN_DOCUMENT`. A mídia é reproduzida em
  loop e o Android mistura sua saída com o `AudioTrack` processado. **Sem
  mídia** deixa apenas o fluxo do microfone.
- **Serviço em primeiro plano** (`AudioService`) é o dono do `AudioEngine`.
  A Activity inicia o serviço pelo botão enquanto está visível e depois apenas
  se desvincula ao sair da tela; `onStop()` e `onDestroy()` não param a captura.
  O manifesto declara o tipo `microphone` e as permissões correspondentes.
- Controles de **ganho (0–100%, padrão 50%)** e **atraso (0–100 ms)**, aplicados
  depois da inversão. O ganho nunca é maior que 1 e a saída é limitada ao PCM16.
- Visualização da forma de onda de saída.

> **Limites importantes:** inverter um microfone não é, por si só, cancelamento
> acústico. Um app com um microfone não recebe um sinal de referência na
> orelha e não pode medir se o cancelamento melhorou no ouvido. Os controles de
> atraso e ganho permitem calibração manual, mas **não garantem cancelamento**.
> Use fone; sem fone o microfone pode realimentar a saída e produzir eco,
> chiado ou amplificação. O resultado físico depende do aparelho, fone, posição
> e latência e deve ser testado no dispositivo.

O roteamento de fone usa `AudioRecord.setPreferredDevice` (API 23+). Em Bluetooth,
o app pode abrir o modo de comunicação e selecionar um dispositivo de saída
compatível; a escolha exata ainda depende das restrições do sistema.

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

```bash
python3 reverse-wave/host_tests/run_host_tests.py
```

Os testes executam o código CPU nativo para todos os 65.536 valores PCM16, os
testes Java de ganho/atraso quando um JDK está disponível, validam o cabeçalho
SPIR-V e fazem parse de todos os XMLs do app. Eles não comprovam latência,
roteamento, Vulkan físico ou cancelamento acústico. Esses pontos exigem teste
em aparelho com microfone, fone e mídia reais.

## APK e evidência do GitHub Actions

O workflow `Onda Reversa APK` gera e assina o APK no GitHub Actions e publica a
entrega em `../.delivery/Onda-Reversa.apk`. O run, hash e verificações são
registrados em `BUILD_EVIDENCE.md`.

**APK 1.1 deste build:** `https://raw.githubusercontent.com/Enzo-cyber2025/5/d8bd151/.delivery/Onda-Reversa.apk`

SHA-256: `7a7a022c88a61403c221cdd1eab351cb4edea0ec3f55542c67d680d2e5eb9e8a`.

> O APK anterior **não contém** o serviço em primeiro plano nem as correções de
> captura/saída descritas acima. Use o link fixo acima para este build. Para
> afirmar que o som ou o cancelamento foi corrigido, ainda é necessário o teste
> físico no aparelho.

## Validação em dispositivo pendente

Não há ADB, dispositivo ou emulador identificado neste ambiente; portanto o
APK não foi instalado nem lançado localmente. São necessários testes reais de:

1. captura raw ou preset disponível e ausência de AGC;
2. seletor interno/fone e roteamento de entrada/saída;
3. reprodução com e sem mídia;
4. Vulkan e fallback CPU;
5. captura continuando com a tela bloqueada/outro app e parada pelo serviço;
6. calibração de ganho/atraso e eventual redução do ruído na orelha.

Nenhum desses testes físicos é afirmado como aprovado neste repositório.
