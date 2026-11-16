# recomp — recompilador estático de Windows x86-64 para C

Pesquisa. Traduz o código de máquina de um `.exe` de Windows (x86-64) para C, que depois é
compilado para qualquer CPU (ARM64 Linux, ARM64 Android, x86-64). Nada é emulado em tempo
de execução: cada função x86 vira uma função C.

**Estado (15/11/2026): a demo oficial do Euro Truck Simulator 2 (1.40.4.8) recompilada roda em
Linux ARM64** no GitHub Actions: menus, criação de perfil, carregamento do mapa, cabine e direção do
caminhão por teclado. Ainda **não** é um jogo jogável em celular: não há som, o desenho é feito por
software (sem placa de vídeo) e não existe build Android do jogo. Detalhes em "ETS2 demo" abaixo.
Os relatórios ficam em `ci-results/recomp/`.

## ETS2 demo (Linux ARM64, runner `ubuntu-24.04-arm`, 4 núcleos, sem GPU)

| Item | Medido |
|---|---|
| Executável | `eurotrucks2.exe` 26,2 MB, 91.794 funções, 4.245.096 instruções |
| Instruções sem tradução | cerca de 940, quase todas AVX/FMA em caminhos que o jogo não usa (o `cpuid` informado não anuncia AVX) |
| Tradução + compilação | 103 s + 440 s (`-O1`), binário ARM64 de 149 MB |
| Funções do Windows | 718 importadas, 407 fornecidas; a única chamada que falta de fato é a criação do FMOD (som) |
| Vídeo | OpenGL 3.3 do jogo sobre Mesa llvmpipe (software), 1280x720, cena 3D a 50% |
| Quadros por segundo | menus 15 a 25; mundo 3D 5,5 a 8,5 |
| Entrada | ponteiro e teclado por roteiro (`ci-results/recomp/demo-live/input.txt`) |

Capturas reais do jogo recompilado em `ci-results/recomp/demo-shots/` (cabine, câmera externa,
menu principal, caminhão a 11 km/h e de ré a 16 km/h).

O que falta para ser jogável: som (FMOD Studio não é fornecido), controle/toque, empacotar para
Android (o jogo pede OpenGL 3.3 de desktop; Android oferece OpenGL ES/Vulkan, então precisa de uma
camada de tradução) e desempenho com GPU de verdade. Os dados do jogo nunca são publicados: quem
usa precisa ter a própria cópia.

## Partes

| pasta | o que é |
|---|---|
| `lifter/` | `lift.py`: lê o PE32+, descobre funções (tabela de unwind, chamadas, endereços tomados, relocações), recupera tabelas de `switch` e gera C. `pe.py`: leitor de PE. |
| `runtime/` | `rt.c`/`rt.h`: mapeia a imagem, pilha/TEB/TLS por thread, chamadas indiretas, ordem de memória do x86 (TSO) em ARM. `win32.c`: camada Win32 (kernel32, user32, arquivos). `vk_bridge.c`: `vulkan-1.dll` do programa → Vulkan do aparelho. |
| `tests/` | 10 programas de console × 6 variantes de compilador, e um programa gráfico em Vulkan (`gfx/`). `native_runner.c` executa o código x86 **original** direto na CPU. |
| `android/` | APK sem Java (NativeActivity em C) que roda o programa recompilado na superfície do app. |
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

## Gráficos

O programa de teste importa `vulkan-1.dll`. As chamadas vão direto para o driver Vulkan do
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
