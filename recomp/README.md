# recomp — recompilador estático de Windows x86-64 para C

Pesquisa. Traduz o código de máquina de um `.exe` de Windows (x86-64) para C, que depois é
compilado para qualquer CPU (ARM64 Linux, ARM64 Android, x86-64). Nada é emulado em tempo
de execução: cada função x86 vira uma função C.

**Não é um jogo jogável.** O que existe hoje está descrito abaixo, com os números medidos
no GitHub Actions. Os relatórios ficam em `ci-results/recomp/`.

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

- Sem x87 e sem AVX/FMA (as instruções aparecem no relatório como não traduzidas).
- Código gerado em tempo de execução ou auto-modificável não é suportado.
- Saltos indiretos que não são tabela de `switch` viram chamada por tabela de funções.
- A camada Win32 cobre só o que os programas de teste usam (44 funções + 63 do Vulkan).
  Um jogo comercial importa centenas de funções de dezenas de DLLs.
- Nenhum arquivo de jogo é commitado. O executável da demo oficial fica só no runner e no
  cache privado do Actions; daqui saem apenas relatórios em texto.
