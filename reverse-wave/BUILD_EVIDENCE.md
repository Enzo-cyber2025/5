# Evidência do build — Onda Reversa 1.2 (diagnóstico digital)

## Entrega atual

- **Workflow:** `Onda Reversa APK` (`.github/workflows/reverse-wave.yml`)
- **Run concluído com sucesso:** [`53065582247`](https://github.com/Enzo-cyber2025/5/actions/runs/53065582247)
- **Job:** `build-apk` (ID `164320699561`)
- **Commit compilado:** `d9cad144d17f1763eab72616a7b4f2cad6bf7749`
- **Commit do relay com o APK:** `4dcf64b880beeaaa5e5bf4e7fa50247cc7c3d070`
- **Artifact:** `onda-reversa-apk` (ID `18372065096`, não expirado)
- **Arquivo:** `.delivery/Onda-Reversa.apk`
- **Download fixo deste build:** `https://raw.githubusercontent.com/Enzo-cyber2025/5/4dcf64b880beeaaa5e5bf4e7fa50247cc7c3d070/.delivery/Onda-Reversa.apk`
- **Tamanho:** 3.569.189 bytes
- **SHA-256:** `9c6cdf36714fb18c7264e8ae9d0c2397053636d1f5dd93f03a2b445502a8aec7`
- **Pacote:** `com.enzo.reversewave`
- **Versão:** `versionCode=3`, `versionName=1.2`
- **SDK:** `minSdk=23`, `targetSdk=35`, `compileSdk=35`
- **ABIs:** `arm64-v8a`, `armeabi-v7a` e `x86_64`
- **Assinatura:** chave temporária de debug criada pelo CI; não é uma chave de release de loja.

O download feito pelo GitHub API no commit do relay e o arquivo local foram
comparados byte a byte; os hashes são idênticos.

## Verificações executadas no Actions

O job `build-apk` concluiu com `success` e executou:

1. etapa `Host DSP and structure tests`, com JDK 17 configurado pelo workflow;
2. `bash ./gradlew :app:assembleRelease` para gerar o APK sem assinatura;
3. `zipalign -P 16 4` para alinhar entries stored e bibliotecas nativas;
4. assinatura temporária com `apksigner` (V1, V2 e V3);
5. verificação de assinatura, estrutura e `aapt2 dump badging`;
6. upload do artifact e relay do APK para `.delivery/Onda-Reversa.apk`.

A verificação local do APK publicado também passou:

```text
ZIP entries: 23; CRC test: PASS
DEX magic: b'dex\n035\x00'; SPIR-V bytes: 1668
AArch64 ELF libraries: 2; JNI export names present: 5
APK structural verification: PASS
```

O `apksigner` confirmou V1, V2 e V3 como `true`. O `aapt2` confirmou a versão
`3 (1.2)` e as permissões `FOREGROUND_SERVICE`,
`FOREGROUND_SERVICE_MICROPHONE` e `POST_NOTIFICATIONS`.

## Mudanças incluídas neste build

- Nova classe `DigitalWaveVerifier`, que calcula blocos de aproximadamente 0,5 ms
  de áudio (24 frames a 48 kHz), verifica o inverso em inteiro amplo e compara a
  saída PCM16, incluindo a saturação de `-32768` para `32767`;
- `AudioEngine` chama a verificação após cada inversão Vulkan/CPU e completa
  leituras parciais antes de processar o bloco;
- saída do microfone **MUTED**, sem abertura de `AudioTrack` para o microfone;
  mídia selecionada permanece independente;
- status e contadores da verificação digital na Activity, com atualização de UI
  a cada 500 ms (esse polling não é o intervalo do DSP);
- controles de ganho/atraso desativados neste diagnóstico;
- versão `1.2` (`versionCode=3`).

## Limitação de validação em dispositivo

Não há ADB, dispositivo ou emulador identificado neste ambiente. Portanto o APK
1.2 **não foi instalado nem lançado localmente**. O build e os testes de host não
comprovam captura raw no hardware, ausência de overflow, cadência real de 0,5 ms,
roteamento de fone, reprodução com/sem mídia, Vulkan físico ou operação em segundo
plano.

Este diagnóstico **não detecta nem comprova ondas a 2 GHz** e **não demonstra**
que uma nova onda sonora seja exatamente o contrário do ruído ou que haja
cancelamento acústico. Inversão digital `x → -x` comprova apenas a transformação
PCM verificada; para `-32768`, a saída PCM16 é saturada para `32767`. O resultado
acústico exige referência no ouvido, calibração e teste físico controlado.

## Histórico

O APK **1.1** histórico tinha SHA-256
`7a7a022c88a61403c221cdd1eab351cb4edea0ec3f55542c67d680d2e5eb9e8a` e foi
rejeitado pelo usuário. Ele não deve ser apresentado como esta entrega.
O APK ainda mais antigo tinha SHA-256
`8b492030fcf53df0bc59298500ccf3da3002c446d1627fe418d6a322dfb59226`.
