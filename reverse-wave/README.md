# Onda Reversa — Android

Versão de diagnóstico **1.2**. O app captura microfone PCM16 mono, inverte a
polaridade digital (`x → -x`) e implementa a verificação do resultado em blocos de
aproximadamente **0,5 ms de áudio** — exatamente **24 frames a 48 kHz**. A saída do microfone está
**MUTED**: esta versão não reproduz o microfone capturado. A mídia selecionada pelo
usuário continua sendo uma reprodução independente e poderá ser capturada.

## O que a verificação digital faz

Para cada bloco capturado, o código:

1. calcula o inverso em inteiro amplo (`int`), verificando `x + (-x) = 0`;
2. compara a saída PCM16 produzida pelo Vulkan ou pelo fallback CPU;
3. trata o caso assimétrico `-32768 → 32767` por saturação, sem overflow;
4. acumula contadores de blocos, amostras e saturações e apresenta o status na UI.

O intervalo de 0,5 ms descreve a quantidade de áudio de cada bloco. Não é uma
garantia de agendamento em tempo real na parede; o polling da UI a cada 500 ms
serve apenas para atualizar o texto e não é o intervalo do DSP.

> **Limites importantes:** este diagnóstico **não detecta nem comprova ondas a
> 2 GHz**. O microfone e o formato PCM16 usados neste app não medem essa faixa. Também não
> demonstra que uma nova onda sonora seja exatamente o contrário do ruído nem que
> haja cancelamento acústico. Inversão digital de polaridade não é ANC comprovado;
> isso exigiria referência no ouvido, calibração e teste físico controlado.

## Funcionalidades

- Seletor para microfone interno ou fone cabeado, USB/BLE e Bluetooth com entrada
  de microfone conectada.
- Captura PCM16 mono em blocos calculados por `DigitalWaveVerifier.framesForInterval`.
- **Vulkan compute shader** para inverter as amostras quando disponível, com fallback
  automático para a CPU. A verificação compara a saída efetivamente produzida.
- Fallback CPU com saturação de `-32768` para `32767`.
- Tentativa de captura `UNPROCESSED` somente quando o dispositivo declara suporte.
  Nos demais presets, AGC e redução de ruído são desligados quando os efeitos estão
  disponíveis; presets de comunicação podem habilitar AEC. O comportamento exato
  depende do aparelho.
- **Saída do microfone MUTED** e controles de ganho/atraso desativados neste diagnóstico.
- Botão **Escolher mídia** usa `ACTION_OPEN_DOCUMENT`; a mídia é reproduzida em loop
  separadamente e pode entrar na captura.
- **Serviço em primeiro plano** (`AudioService`) é o dono do `AudioEngine`. A Activity
  inicia o serviço enquanto está visível e se desvincula ao sair da tela.
- Status da verificação digital na UI, com contadores e indicação de falha.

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

Os testes executam o código CPU nativo para todos os **65.536 valores PCM16**, os
testes Java de ganho/atraso e `DigitalWaveVerifier` quando um JDK está disponível,
validam o cabeçalho SPIR-V e fazem parse de todos os XMLs do app. O workflow do
Actions configura JDK 17 e executa essa etapa antes da compilação.

Esses testes não comprovam latência, agendamento a 0,5 ms na parede, overflow do
buffer do microfone, roteamento, Vulkan físico, detecção de 2 GHz ou cancelamento
acústico. Esses pontos exigem validação específica; o teste acústico também exige
aparelho, fone, posição e referência de medição.

## APK e evidência do GitHub Actions

A entrega atual é o diagnóstico **1.2**, gerado pelo workflow `Onda Reversa APK`:

- Run: [`53065582247`](https://github.com/Enzo-cyber2025/5/actions/runs/53065582247)
- Commit compilado: `d9cad144d17f1763eab72616a7b4f2cad6bf7749`
- Commit do relay com o APK: `4dcf64b880beeaaa5e5bf4e7fa50247cc7c3d070`
- Artifact: `onda-reversa-apk` (ID `18372065096`)
- Arquivo local: `../.delivery/Onda-Reversa.apk`
- Download fixo: `https://raw.githubusercontent.com/Enzo-cyber2025/5/4dcf64b880beeaaa5e5bf4e7fa50247cc7c3d070/.delivery/Onda-Reversa.apk`
- Tamanho: **3.569.189 bytes**
- SHA-256: `9c6cdf36714fb18c7264e8ae9d0c2397053636d1f5dd93f03a2b445502a8aec7`
- Versão: `versionCode=3`, `versionName=1.2`

A assinatura é temporária de debug criada pelo CI (V1/V2/V3), não uma chave de
release de loja. O APK remoto e o arquivo local foram comparados e têm o mesmo
hash. Os detalhes completos estão em `BUILD_EVIDENCE.md`.

O APK **1.1** é histórico e foi rejeitado pelo usuário; não deve ser apresentado
como esta entrega.

## Validação em dispositivo pendente

Não há ADB, dispositivo ou emulador identificado neste ambiente; portanto o APK
1.2 **não foi instalado nem lançado localmente**. São necessários testes reais de:

1. instalação, permissão de microfone e início/parada do serviço;
2. captura e ausência de overflow com blocos de 24 frames a 48 kHz;
3. saída do microfone realmente mutada e mídia independente;
4. Vulkan e fallback CPU, incluindo o caso `-32768`;
5. cadência e latência reais — sem afirmar garantia de 0,5 ms na parede;
6. captura continuando com a tela bloqueada/outro app.

Nenhum desses testes físicos é afirmado como aprovado. A versão também não
comprova detecção a 2 GHz, oposição acústica exata ou cancelamento do ruído.
