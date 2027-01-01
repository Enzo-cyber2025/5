# Evidência histórica de geração — Onda Reversa (GitHub Actions)

> **Este documento descreve o APK anterior, não a correção atual.** Ele não
> contém o serviço em primeiro plano, a captura revisada ou os controles de
> calibração. Não use estes bytes como evidência da versão nova.

## Artefato histórico

- **Entrega do Actions:** `.delivery/Onda-Reversa.apk`
- **Cópia local:** `entrega/Onda-Reversa.apk`
- **Cópia do build local:** `reverse-wave/build/outputs/apk/release/Onda-Reversa.apk`
- **Tamanho:** 3.565.093 bytes
- **SHA-256:** `8b492030fcf53df0bc59298500ccf3da3002c446d1627fe418d6a322dfb59226`
- **Pacote:** `com.enzo.reversewave`
- **Versão:** `versionCode=1`, `versionName=1.0`
- **SDK:** `minSdk=23`, `targetSdk=35`, `compileSdk=35`
- **ABIs:** `arm64-v8a`, `armeabi-v7a` e `x86_64`
- **Assinatura:** chave de debug temporária criada pelo CI; não é uma chave de release de loja.

## Execução no GitHub Actions

- **Workflow:** `Onda Reversa APK`
- **Run:** [`52635091513`](https://github.com/Enzo-cyber2025/5/actions/runs/52635091513)
- **Artifact:** `onda-reversa-apk` (ID `18191184215`)
- **Commit do build:** `484f86c`
- **Commit do relay com o APK:** `d71579f`

O job usou JDK 17, SDK Android do runner, platform 35, build-tools 35.0.0,
NDK `28.2.13676358` e CMake `3.22.1`. O pipeline executou:

1. testes de DSP/estrutura no host;
2. `bash ./gradlew :app:assembleRelease` para gerar o APK sem assinatura;
3. `zipalign -P 16 4` para alinhar os entries stored e os `.so` em 16 KiB;
4. assinatura temporária com `apksigner` (V1, V2 e V3);
5. verificação de assinatura, estrutura e `aapt2 dump badging`;
6. upload do artifact e relay do APK para `.delivery/Onda-Reversa.apk`.

O relay usa `[skip ci]` para não iniciar outro build. O download raw pela API de
contents do GitHub também foi testado com HTTP 200 e produziu o mesmo hash.

## Estrutura verificável

O APK tem **23 entries** e o teste de CRC do ZIP passou. Entre os resultados:

```text
ZIP entries: 23; CRC test: PASS
DEX magic: b'dex\n035\x00'; SPIR-V bytes: 1668
AArch64 ELF libraries: 2; JNI export names present: 5
APK structural verification: PASS
```

Offsets dos entries stored:

| Entry | Offset dos dados | Alinhamento |
|---|---:|---|
| `lib/arm64-v8a/libc++_shared.so` | 32.768 | 16 KiB |
| `lib/arm64-v8a/libwave_processor.so` | 1.294.336 | 16 KiB |
| `lib/armeabi-v7a/libc++_shared.so` | 1.359.872 | 16 KiB |
| `lib/armeabi-v7a/libwave_processor.so` | 2.211.840 | 16 KiB |
| `lib/x86_64/libc++_shared.so` | 2.244.608 | 16 KiB |
| `lib/x86_64/libwave_processor.so` | 3.489.792 | 16 KiB |
| `resources.arsc` | 3.549.944 | 4 bytes |

O `aapt2 dump badging` confirma `MainActivity` como activity launcher,
`native-code: 'arm64-v8a' 'armeabi-v7a' 'x86_64'`, as permissões de microfone e
Bluetooth e Vulkan como feature não obrigatória. Os cinco exports JNI são
`nativeCreate`, `nativeProcess`, `nativeDestroy`, `nativeBackend` e
`nativeDetail` de `WaveProcessor`.

## Assinatura

A verificação do CI terminou com:

```text
Verifies
Verified using v1 scheme (JAR signing): true
Verified using v2 scheme (APK Signature Scheme v2): true
Verified using v3 scheme (APK Signature Scheme v3): true
Number of signers: 1
Signer #1 certificate DN: CN=Onda Reversa Actions Debug, O=CI only
Signer #1 certificate SHA-256 digest: 4338616e399de11c225c58709bd9364e916892723f8a99e4cc5ed3f2bf22f591
Signer #1 key algorithm: RSA
Signer #1 key size (bits): 2048
```

O `apksigner` também informa dois avisos não fatais sobre entries de metadata
`META-INF/com/android/build/gradle/app-metadata.properties` e
`META-INF/version-control-info.textproto` não terem assinatura V1 individual.
A verificação V2/V3 do APK passou; esses avisos não invalidam o artifact.

## Verificação local

```bash
python3 reverse-wave/host_tests/run_host_tests.py
python3 reverse-wave/host_tests/verify_apk.py .delivery/Onda-Reversa.apk
sha256sum .delivery/Onda-Reversa.apk
```

Resultado dos testes de host:

```text
PCM16 inversion: 65,536 values and block test passed
SPIR-V asset: valid header, 1668 bytes
Android XML: all files parsed
Native fallback and compute dispatch: present
```

## Funcionalidades preservadas no código

- O seletor de microfone interno/fone usa `ic_arrow_down` e `MicrophoneSource`.
- `AudioEngine` mantém captura/roteamento de entrada e `ACTION_OPEN_DOCUMENT`
  para reprodução com ou sem mídia.
- `Dsp.invertCpu` e o processador nativo implementam a inversão PCM16.
- `WaveProcessor` e `wave_processor.cpp` tentam Vulkan primeiro e mantêm o
  fallback CPU em falhas de inicialização ou processamento.

## Limitação de validação em dispositivo

Não há `adb`, dispositivo ou emulador identificado neste ambiente. Portanto o
APK **não foi instalado nem lançado**, e captura física, seletor de microfone
interno/fone, roteamento de fone, reprodução com/sem mídia e o comportamento
real Vulkan/CPU ainda precisam ser testados em Android. Os testes de host
validam o algoritmo CPU e a estrutura, não o hardware nem o roteamento.
