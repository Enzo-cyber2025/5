# recomp — recompilador estático de Windows x86-64 para C

Pesquisa. Traduz o código de máquina de um `.exe` de Windows (x86-64) para C, que depois é
compilado para qualquer CPU (ARM64 Linux, ARM64 Android, x86-64). Nada é emulado em tempo
de execução: cada função x86 vira uma função C.

**Estado (16/11/2026): a demo oficial do Euro Truck Simulator 2 (1.40.4.8) recompilada roda em
Linux ARM64 e em Android ARM64** no GitHub Actions: menus, criação de perfil, carregamento do mapa,
cabine e direção do caminhão. No Android o desenho passa por Vulkan e os controles são de toque.
Ainda **não** foi testada em um celular de verdade, não há som, e no Vulkan por software do CI o
mundo 3D fica em 2 a 3 quadros por segundo. Os relatórios ficam em `ci-results/recomp/`.

## ETS2 demo

| Item | Medido |
|---|---|
| Executável | `eurotrucks2.exe` 26,2 MB, 91.794 funções, 4.245.096 instruções |
| Instruções sem tradução | cerca de 940, quase todas AVX/FMA em caminhos que o jogo não usa (o `cpuid` informado não anuncia AVX) |
| Tradução + compilação | 103 s + 440 s (`-O1`), binário ARM64 de 149 MB |
| Funções do Windows | 718 importadas, 407 fornecidas; a única chamada que falta de fato é a criação do FMOD (som) |
| Linux ARM64, Mesa llvmpipe (sem Vulkan) | menus 15 a 25 quadros por segundo; mundo 3D 5,5 a 8,5 |
| Linux ARM64, Mesa zink sobre Vulkan lavapipe | menus 26 a 28; mundo 3D 6,2 a 6,3 |
| Android 14 ARM64 (redroid), zink sobre Vulkan SwiftShader | menus 7; mundo 3D 2 a 3 |

Todos os números acima são de máquinas **sem placa de vídeo** (runner `ubuntu-24.04-arm`, 4 núcleos):
o Vulkan é calculado pela CPU. Não há medição em aparelho com GPU.

Capturas reais do jogo recompilado em `ci-results/recomp/demo-shots/`. As de número 14 a 19 são do
Android: ativação, teclado do app, perfil, vista da cidade, cabine e o caminhão andando com o botão
ACEL de toque.

### Vulkan

O executável da demo **não tem renderizador Vulkan**: importa `opengl32.dll` e `d3d11.dll`, e
`-rdevice` só aceita `gl`, `dx11` e `null` (`ci-results/recomp/demo/exe-x64.txt`). Por isso o Vulkan
é usado por baixo: o OpenGL 3.3 do jogo é entregue ao Mesa (driver `zink`), que o converte em
chamadas Vulkan do aparelho.

- `runtime/gl_host.c`: as funções WGL/OpenGL do jogo sobre o Mesa (OSMesa no Android, EGL no Linux).
  No primeiro contexto roda um auto-teste de desenho e registra `[gl] self-test:`.
- `runtime/vk_pass.c`: biblioteca entre o Mesa e o Vulkan do aparelho. Registra o que o Mesa pede e
  corrige problemas de driver. Para o SwiftShader esconde `VK_EXT_extended_dynamic_state` (com ela
  nenhum desenho aparecia, tela preta) e troca o formato de pixel 57 pelo 43 (quadrados pretos
  atrás de imagens com transparência). `RECOMP_VK_HIDE`, `RECOMP_VK_FORMAT` e `RECOMP_VK_SAFE=1`
  mudam essas regras.
- Se o auto-teste falhar no aparelho, o app mostra um aviso e, na abertura seguinte, liga o modo
  seguro (`RECOMP_VK_SAFE=1`, que esconde mais extensões).

### App Android (`android/game/`, pacote `dev.recomp.ets2`)

NativeActivity em C, sem Java, Android 10 ou mais novo, só ARM64. O APK não traz dados do jogo: quem
usa copia a pasta da própria instalação da demo (a que contém `base.scs`) para
`Android/data/dev.recomp.ets2/files/game` ou para `/sdcard/ETS2Demo`.

- Modo MENU: tocar move o ponteiro e clica. Botões Esc, Enter, ABC (teclado desenhado pelo app) e X.
- Modo DIRIGIR: `<` `>` volante, ACEL, FREIO, E motor, P freio de mão, T engate, L faróis,
  1/2 câmeras, M mapa, F pisca-alerta. Controle Bluetooth/USB e teclado físico também funcionam.
- Registro em `Android/data/dev.recomp.ets2/files/recomp.log`; variáveis extras em `env.txt` na
  mesma pasta.

O APK é montado no CI (`ci-results/recomp/demo-apk/apk-build.log`), mas só é publicado como artefato
cifrado se o repositório tiver o segredo `RECOMP_APK_PASSWORD`. Sem o segredo ele fica só no cache
privado do Actions.

O que falta para ser jogável de verdade: teste em celular com GPU (Adreno/Mali podem pedir outras
regras em `vk_pass.c`), som (FMOD Studio não é fornecido), XInput, e desempenho. Os dados do jogo
nunca são publicados.

## Partes

| pasta | o que é |
|---|---|
| `lifter/` | `lift.py`: lê o PE32+, descobre funções (tabela de unwind, chamadas, endereços tomados, relocações), recupera tabelas de `switch` e gera C. `pe.py`: leitor de PE. |
| `runtime/` | `rt.c`/`rt.h`: mapeia a imagem, pilha/TEB/TLS por thread, chamadas indiretas, ordem de memória do x86 (TSO) em ARM. `win32.c`: camada Win32 (kernel32, user32, arquivos). `vk_bridge.c`: `vulkan-1.dll` do programa → Vulkan do aparelho. |
| `tests/` | 10 programas de console × 6 variantes de compilador, e um programa gráfico em Vulkan (`gfx/`). `native_runner.c` executa o código x86 **original** direto na CPU. |
| `android/` | APK sem Java (NativeActivity em C) que roda o programa de teste recompilado na superfície do app; `android/game/` é o app do ETS2. |
| `ci/` | scripts dos workflows. |

## Como a comparação é feita

1. O `.exe` original é executado de duas formas independentes: o código de máquina x86 direto
   na CPU do runner (`native_runner`) e dentro do Wine.
2. O mesmo `.exe` é recompilado para C, compilado para x86-64 e para ARM64, e executado.
3. A saída do console e os quadros salvos em `.bmp` são comparados **byte a byte**.

No Android o APK traz a saída do original gravada no build e compara a cada execução.
O APK é testado em dois lugares: no emulador Android x86_64 e em Android ARM64 de verdade
(`android/redroid_test.sh`: o sistema Android roda direto numa máquina ARM64, sem emulação
de CPU, e o que executa é a biblioteca `arm64-v8a` do APK).

As telas também são conferidas (`tests/gfx/screens.py`): o print da tela do original (Wine)
e os prints do Android são comparados, pixel a pixel, com o quadro que o original salva.

## Gráficos do programa de teste

O programa de teste (não é o ETS2) importa `vulkan-1.dll`. As chamadas vão direto para o driver Vulkan do
aparelho, sem tradução de API: as estruturas do Vulkan têm o mesmo layout em Win64 e em
Linux/Android de 64 bits. Só duas chamadas são adaptadas: a criação da instância (troca a
extensão de superfície do Windows pela do sistema) e a criação da superfície (`HWND` →
`ANativeWindow`).

## Uso

```sh
pip install capstone==5.0.6 ziglang==0.13.0
python3 recomp/tests/run_tests.py build  --work /tmp/tw                      # precisa de host x86-64
python3 recomp/tests/run_tests.py recomp --work /tmp/tw --tag linux-x86_64
python3 recomp/lifter/lift.py programa.exe --out saida --stats-only           # só o relatório
```

## Limites conhecidos

- x87: só cargas, armazenamentos, pilha e `fprem` (sem aritmética). Sem AVX/FMA (as instruções
  aparecem no relatório como não traduzidas).
- Código gerado em tempo de execução ou auto-modificável não é suportado.
- Saltos indiretos que não são tabela de `switch` viram chamada por tabela de funções.
- A camada Win32 pequena cobre o que os programas de teste usam (44 funções + 63 do Vulkan); a
  camada grande (`win32_ext*.c`) cobre 407 das 718 funções que a demo do ETS2 importa. O resto
  devolve zero e é registrado como `[missing]` quando chamado.
- Nenhum arquivo de jogo é commitado. O executável da demo oficial fica só no runner e no
  cache privado do Actions; daqui saem apenas relatórios em texto.
