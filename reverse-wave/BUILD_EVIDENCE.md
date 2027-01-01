# Evidência do build atual — Onda Reversa 1.1 (GitHub Actions)

## Entrega atual

- **Workflow:** `Onda Reversa APK` (`.github/workflows/reverse-wave.yml`)
- **Run concluído com sucesso:** [`53063082110`](https://github.com/Enzo-cyber2025/5/actions/runs/53063082110)
- **Commit compilado:** `acd41ef32c8fef1e1bee26a3dbb6b9f19f674797`
- **Commit do relay com o APK:** `d8bd151`
- **Artifact:** `onda-reversa-apk` (ID `18369648320`)
- **Arquivo:** `.delivery/Onda-Reversa.apk`
- **Download fixo deste build:** `https://raw.githubusercontent.com/Enzo-cyber2025/5/d8bd151/.delivery/Onda-Reversa.apk`
- **Tamanho:** 3.569.189 bytes
- **SHA-256:** `7a7a022c88a61403c221cdd1eab351cb4edea0ec3f55542c67d680d2e5eb9e8a`
- **Pacote:** `com.enzo.reversewave`
- **Versão:** `versionCode=2`, `versionName=1.1`
- **SDK:** `minSdk=23`, `targetSdk=35`, `compileSdk=35`
- **ABIs:** `arm64-v8a`, `armeabi-v7a` e `x86_64`
- **Assinatura:** chave temporária de debug criada pelo CI; não é uma chave de release de loja.

## Verificações executadas no Actions

O job `build-apk` concluiu com `success` e executou:

1. testes de DSP/estrutura no host, incluindo PCM16, ganho/atraso Java, SPIR-V e XML;
2. `bash ./gradlew :app:assembleRelease` para gerar o APK sem assinatura;
3. `zipalign -P 16 4` para alinhar entries stored e bibliotecas nativas;
4. assinatura temporária com `apksigner` (V1, V2 e V3);
5. verificação de assinatura, estrutura e `aapt2 dump badging`;
6. upload do artifact e relay do APK para `.delivery/Onda-Reversa.apk`.

O relay usou `[skip ci]` para não iniciar outro build. A verificação local do
APK publicado também passou:

```text
ZIP entries: 23; CRC test: PASS
DEX magic: b'dex\n035\x00'; SPIR-V bytes: 1668
AArch64 ELF libraries: 2; JNI export names present: 5
APK structural verification: PASS
```

O `apksigner` confirmou V1, V2 e V3 como `true`. O `aapt2` confirmou a versão
`2 (1.1)` e as permissões `FOREGROUND_SERVICE`,
`FOREGROUND_SERVICE_MICROPHONE` e `POST_NOTIFICATIONS`. O DEX contém
`AudioService` e `DelayLine`.

## Mudanças incluídas neste build

- `AudioService` dono do `AudioEngine` e captura em primeiro plano do tipo
  `microphone`;
- Activity que apenas se desvincula ao sair da tela, sem parar o engine;
- saída mono, blocos de aproximadamente 5 ms e ganho limitado a 1;
- controles de ganho e atraso para calibração manual;
- tentativa de captura `UNPROCESSED`, AGC/NS desligados quando suportados e AEC
  no preset de comunicação quando disponível;
- Vulkan compute preferencial com fallback CPU preservado.

## Limitação de validação em dispositivo

Não há ADB, dispositivo ou emulador identificado neste ambiente. Portanto o
APK **não foi instalado nem lançado localmente**. O build e os testes de host
não comprovam captura raw no hardware, roteamento de fone, reprodução com/sem
mídia, Vulkan físico, captura com a tela bloqueada ou cancelamento acústico.

Inversão, atraso e ganho **não garantam cancelamento** sem um sinal de
referência na orelha. O resultado físico precisa ser testado no aparelho; este
documento não afirma que o som foi corrigido ou que o cancelamento funcionou.

## Histórico

O APK anterior tinha SHA-256
`8b492030fcf53df0bc59298500ccf3da3002c446d1627fe418d6a322dfb59226` e não
continha estas correções. Ele não deve ser apresentado como esta entrega.
