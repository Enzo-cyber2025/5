# Evidência de geração — Onda Reversa

## Artefato

- **Entrega:** `entrega/Onda-Reversa.apk`
- **Cópia do build:** `reverse-wave/build/outputs/apk/release/Onda-Reversa.apk`
- **Tamanho:** 1.279.190 bytes
- **SHA-256:** `f26ee3105ac476d8e955ce463cf8a0ccd6590fbf7ea8e7cd6a7390d3313e769c`
- **Pacote:** `com.enzo.reversewave`
- **Versão:** `versionCode=1`, `versionName=1.0`
- **SDK:** `minSdk=23`, `targetSdk=35`, `compileSdk=35`
- **Assinatura:** chave de debug local, RSA 2048; não é uma assinatura de release de loja.

O build foi manual, com `aapt2` para resources/manifest, ECJ para Java, D8 para
DEX, Clang Android para a biblioteca native e `apksigner` para assinatura. Não
foi executado um build Gradle completo. O artefato contém **arm64-v8a**; as
outras ABIs listadas no `build.gradle` não foram geradas neste build manual.

## Estrutura verificável

O APK tem 17 entries: 14 de conteúdo e 3 de assinatura V1 (`META-INF/`). O
teste de CRC do ZIP passou. Entries principais:

| Entry | Bytes | Compressão | Offset dos dados |
|---|---:|---|---:|
| `AndroidManifest.xml` | 3.204 | deflate | 49 |
| `resources.arsc` | 4.868 | stored | 5.344 |
| `classes.dex` | 35.000 | deflate | 10.241 |
| `assets/invert.comp.spv` | 1.668 | deflate | 27.422 |
| `lib/arm64-v8a/libwave_processor.so` | 216.216 | stored | 32.768 |
| `lib/arm64-v8a/libc++_shared.so` | 1.005.520 | stored | 262.144 |

`classes.dex` começa com `dex\n035\0`; o asset SPIR-V tem 1.668 bytes e magic
`03 02 23 07`. As duas bibliotecas são ELF64, little-endian, `e_machine=183`
(AArch64). `nm -D --defined-only` encontrou estes cinco exports JNI:

```text
Java_com_enzo_reversewave_WaveProcessor_nativeBackend
Java_com_enzo_reversewave_WaveProcessor_nativeCreate
Java_com_enzo_reversewave_WaveProcessor_nativeDestroy
Java_com_enzo_reversewave_WaveProcessor_nativeDetail
Java_com_enzo_reversewave_WaveProcessor_nativeProcess
```

O `aapt2 dump badging` confirma `MainActivity` como activity launcher,
`native-code: 'arm64-v8a'`, as permissões de microfone/Bluetooth e Vulkan como
feature não obrigatória.

## Assinatura

Foi usado o `apksigner` com V1, V2 e V3 habilitados (V4 desabilitado). A
verificação terminou com:

```text
Verifies
Verified using v1 scheme (JAR signing): true
Verified using v2 scheme (APK Signature Scheme v2): true
Verified using v3 scheme (APK Signature Scheme v3): true
Number of signers: 1
Signer #1 certificate SHA-256 digest: 559668d234f12df8adbf1ee788656d7d1bf9a72b4cdf13e09da4e4e6ef9f970e
Signer #1 key algorithm: RSA
Signer #1 key size (bits): 2048
```

O certificado de debug tem DN `CN=Onda Reversa Debug, OU=Local, O=Local,
L=Barbacena, ST=MG, C=BR`. A chave privada fica apenas no cache local de build;
nenhuma chave privada foi adicionada ao repositório.

## Alinhamento

O alinhamento foi aplicado com uma implementação Java de `zipalign` e conferido
independentemente lendo os headers locais do ZIP. Comandos de verificação:

```bash
python3 reverse-wave/host_tests/verify_apk.py \
  entrega/Onda-Reversa.apk
```

Resultado:

```text
STORED resources.arsc: data_offset=5344, mod4=0, mod16384=5344
STORED lib/arm64-v8a/libwave_processor.so: data_offset=32768, mod4=0, mod16384=0
STORED lib/arm64-v8a/libc++_shared.so: data_offset=262144, mod4=0, mod16384=0
APK structural verification: PASS
```

Todos os entries **stored** estão alinhados em 4 bytes; as bibliotecas native
estão alinhadas em 16 KiB. Entries comprimidos não estão sujeitos a esse requisito
de offset. Este verificador não substitui `apksigner verify` nem teste Android.

## Testes de host

```text
PCM16 inversion: 65,536 values and block test passed
SPIR-V asset: valid header, 1668 bytes
Android XML: all files parsed
Native fallback and compute dispatch: present
```

Comando:

```bash
python3 reverse-wave/host_tests/run_host_tests.py
```

## Funcionalidades preservadas no código

- O seletor de microfone interno/fone usa `ic_arrow_down` em
  `res/layout/activity_main.xml` e `MicrophoneSource` para as fontes.
- `AudioEngine` mantém captura/rotação de entrada e `ACTION_OPEN_DOCUMENT` para
  mídia; `Dsp.invertCpu` e o processador nativo implementam a inversão PCM16.
- `WaveProcessor` e `wave_processor.cpp` tentam Vulkan primeiro e mantêm o
  fallback CPU em falhas de inicialização ou processamento.

Essas são verificações estáticas e de host; o comportamento com hardware real
ainda depende do teste em Android descrito abaixo.

## Limitação de validação em dispositivo

Não há `adb`, dispositivo ou emulador identificado neste ambiente. Portanto o
APK **não foi instalado nem lançado**, e captura física, seletor de microfone
interno/fone em caixinha, roteamento de fone, reprodução com/sem mídia e o
comportamento real Vulkan/CPU ainda precisam ser testados em Android. Os testes
de host validam o algoritmo CPU e a estrutura, não o hardware nem o roteamento.
