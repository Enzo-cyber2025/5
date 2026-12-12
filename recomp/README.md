# recomp — recompilador estático de Windows x86-64 para C

Pesquisa. Traduz o código de máquina de um `.exe` de Windows (x86-64) para C, que depois é
compilado para qualquer CPU (ARM64 Linux, ARM64 Android, x86-64). Nada é emulado em tempo
de execução: cada função x86 vira uma função C.

**Estado (17/11/2026): a demo oficial do Euro Truck Simulator 2 (1.40.4.8) recompilada roda em
Linux ARM64 e em Android ARM64** no GitHub Actions: menus, criação de perfil, carregamento do mapa,
cabine e direção do caminhão, **com som**. As duas DLLs de som do jogo (`fmod.dll`, `fmodstudio.dll`)
também são recompiladas e ligadas no mesmo binário. No Android o desenho passa pelo Vulkan do próprio
aparelho e os controles são de toque ou de controle (XInput reescrito nativo). O CI usa Vulkan por
software (1 a 3 quadros por segundo no mundo 3D), não uma GPU física. O usuário reportou um comparativo
real em Samsung/Xclipse: defeitos no Vulkan nativo, sem defeitos no Mesa nem no OpenGL ES. A nova
escolha automática de Mesa ainda não foi validada num APK atualizado; modelo e versão do Android não
foram informados. Ninguém ouviu o som (ele foi medido). Relatórios em `ci-results/recomp/`.

## ETS2 demo

### Estado em 10/12/2026 (depois da suspensão da conta)

A conta do GitHub ficou suspensa de 21/11 a 09/12/2026; o GitHub apontou o uso do Actions como causa. O que mudou aqui:

- Só um workflow deste projeto ainda inicia sozinho: `recomp-lean.yml`, e só quando `recomp/ci/lean.trigger` muda.
  Os outros sete (`recomp-demo`, `-tests`, `-gfx`, `-data`, `-release`, `-diff`, `-shaders`) continuam no repositório,
  mas não iniciam mais em push nem em pull request.
- A rodada curta tem dois trabalhos: compila e empacota (5 a 18 min) e instala num Android 14 em contêiner por 10 minutos
  (11 min ao todo). Nada é publicado enquanto o Android roda; cada trabalho publica um relatório no fim
  (`ci-results/recomp/lean-build/`, `ci-results/recomp/lean-check/`).
- O instalador oficial não é mais baixado inteiro nem guardado no cache: `ci/lean_installer.py` pede ao servidor da SCS,
  por posição, o programa de instalação e os primeiros 17 MB da fatia 1, onde ficam os executáveis (62 s na rodada
  48635883548; os três arquivos saíram com o mesmo SHA-256 das compilações anteriores).
- O pacote é o pequeno (70 MB, sem dados do jogo dentro), como artefato comum de 7 dias. O app baixa os 6,2 GB de dados
  na primeira abertura, do release `ets2-demo-data-1.40.4.8` deste repositório.
- A chave de assinatura antiga se perdeu com o cache: este APK não instala por cima do anterior, é preciso desinstalar antes.

Rodada 48642060780 (commit `f896deec`), **só em Vulkan por software (SwiftShader), nunca num celular**:

| O quê | Resultado |
|---|---|
| Pacote | `ets2-demo.apk`, 70.355.393 bytes, sha256 `20c38bc0e9b5f7d066e86ae696a3f78286ca3aa6d4203aa83cc0c57079141a80` |
| Instalação e dados | Android aceitou; 11 de 11 pedaços e 6 de 6 arquivos iguais aos do instalador |
| Jogo em 10 min | 2501 quadros em Vulkan nativo, 0 paradas, 0 coisas pedidas e não feitas, 0 shaders faltando; chegou à vista 3D de abertura ("Welcome to Euro Truck Simulator 2!") |
| App | painel CONFIG, teclado de PC e os dois modos de mouse responderam (`keep-config-after.jpg`, `keep-keyboard.jpg`, linhas `RECOMP_SETTINGS` e `RECOMP_MOUSE` em `android.log`) |
| Teste do renderizador (programa de teste, não é o ETS2) | 74 verificações, 0 erradas; camada de validação 0 mensagens; sincronização 0 mensagens |

A rodada anterior (48635883548) achou um erro no código novo de `9d2eac4e`: a limpeza de uma imagem nova era seguida de
um envio para a mesma imagem sem barreira entre os dois (mensagem de sincronização da camada de validação). Corrigido em
`f896deec`. O comparativo reportado no Samsung/Xclipse confirma que esses defeitos (triângulos e letras soltas nas telas 2D,
chão sumindo, pixels no retrovisor) aparecem no Vulkan nativo e não no Mesa nem no OpenGL ES. Não aparecem no CI;
a causa no renderer nativo continua desconhecida. A mudança do padrão para Mesa ainda precisa de validação num APK atualizado.

| Item | Medido |
|---|---|
| Executável | `eurotrucks2.exe` 26,2 MB, 91.794 funções, 4.245.096 instruções |
| Instruções sem tradução | 0 (tabela em "Quanto do código está traduzido") |
| Tradução + compilação (19/11/2026) | 152 s + 331 s (`-O1`), `libets2.so` ARM64 de 136.816.232 bytes (era 156.786.808 em 18/11); 89.335 das 91.794 funções com os registradores em variáveis locais |
| Funções do Windows | 718 importadas pelo jogo: 181 são das DLLs do FMOD (recompiladas), 408 reescritas nativas |
| `fmod.dll` | 1,8 MB, 4.272 funções, 305.146 instruções, 0 sem tradução |
| `fmodstudio.dll` | 1,4 MB, 4.999 funções, 293.257 instruções, 0 sem tradução |
| Dados do jogo | 13 arquivos, 6.205.230.949 bytes, dentro do APK (6.258.644.521 bytes; só o app são 57.541.642), lidos no lugar; **13 de 13 idênticos byte a byte** aos do instalador em quatro pontos (tabela em "Byte a byte"); 153.329 entradas dos `.scs` conferidas uma a uma; instalado e jogado no Android 14 do CI (sessão 40) |
| Som no Android (sessão 21) | FMOD abriu a saída em 48.000 Hz estéreo; 920 s de som entregues ao AAudio, 0,3 s de falhas, pico 0,47 da escala |
| Controle (sessões 23 a 25, Android) | o jogo usa `XInput 1.4`, reconhece `xinput.xinput_gamepad_1`, o assistente configura "Joy X Axis / Joy RT / Joy LT"; com o gatilho direito em 255 e nenhuma tecla o caminhão foi a 13 km/h, e o analógico virou o volante |
| Som com o mundo 3D a menos de 1,5 quadro por segundo (sessão 25) | falhas de cerca de 1 s a cada 10 s enquanto o caminhão anda (17,5 s em 1.122 s); nos menus, 0 |
| Linux ARM64, Mesa llvmpipe (sem Vulkan) | menus 15 a 25 quadros por segundo; mundo 3D 5,5 a 8,5 |
| Linux ARM64, Mesa zink sobre Vulkan lavapipe | menus 26 a 28; mundo 3D 6,2 a 6,3 |
| Android 14 ARM64 (redroid), zink sobre Vulkan SwiftShader | menus 6,7 a 6,9; mundo 3D na cabine 1,8 a 1,9 (sessão 34, 19/11/2026; era 1,5 a 1,6 na sessão 32); caminhão a 39 km/h |
| Android 14 ARM64 (redroid), **OpenGL ES do aparelho** (ANGLE sobre Vulkan SwiftShader), sem Mesa | menus 7,0 a 7,4; mundo 3D na cabine 1,7 a 1,9 (sessão 37, 19/11/2026); 0 shaders recusados, 1.800 s de som sem falhas |
| Android 14 ARM64 (redroid), **modo automático usado na sessão 45: Vulkan 1.3 nativo** (`runtime/vkr.c`, sem Mesa e sem OpenGL; imagem entregue à tela por `VkSwapchain`; Vulkan SwiftShader 1.3.0, sem placa de vídeo) | menus 5,0 a 5,6; mundo 3D na cabine 1,5 a 1,8 (sessão 45, 20/11/2026, o app escolhendo sozinho); 3.500 de 3.501 quadros entregues à tela sem passar pelo processador; 518 texturas e buffers em 31 blocos de memória; 0 shaders faltando, 0 operações não feitas, 0 paradas; 1.200 s de som, 0,1 s de falhas; sob a camada de validação da Khronos (sessões 46 e 47): 0 mensagens |
| Android 14 ARM64 (redroid), Vulkan 1.3 pelo Mesa (zink sobre Vulkan SwiftShader 1.3.0; era o padrão das sessões 40 a 44) | menus 6,5 a 6,9; mundo 3D na cabine 0,7 a 1,0 (sessão 40, 20/11/2026, com o registro `RECOMP_GL_MAP` ligado); 0 chamadas Vulkan com erro, 0 paradas |
| Android 14 ARM64 (redroid), **renderizador próprio em Vulkan 1.3** (`runtime/vkr.c`, sem Mesa e sem biblioteca OpenGL; Vulkan SwiftShader 1.3.0) | menus 4,8 a 6,0; mundo 3D na cabine 1,6 a 1,9 (sessão 43, 20/11/2026); 1.284.887 desenhos em 3.501 quadros, 0 shaders faltando, 0 operações não feitas, 0 paradas; na sessão 42: menus 6,6 a 6,7, 3D 1,8 |
| Renderizador do próprio jogo | 64 funções do jogo chamam OpenGL (69.328 bytes de código x86-64), usando 95 funções OpenGL; desde a sessão 42 essas chamadas podem cair direto no renderizador Vulkan escrito à mão (seção "Renderizador próprio em Vulkan") |

Todos os números acima são de máquinas **sem placa de vídeo** (runner `ubuntu-24.04-arm`, 4 núcleos):
o Vulkan é calculado pela CPU. Não há medição em aparelho com GPU.

Capturas reais do jogo recompilado em `ci-results/recomp/demo-shots/`. As de número 14 a 19 são do
Android: ativação, teclado do app, perfil, vista da cidade, cabine e o caminhão andando com o botão
ACEL de toque. As 20 e 21 são do APK com as DLLs recompiladas, sem os bytes de instrução originais e
com som. A 27 é da sessão feita depois da correção da parada (cabine, 12 km/h).

### Verificação de que não há tradução de código durante o jogo (19/11/2026)

Duas verificações automáticas, feitas no pacote de verdade e no processo de verdade:

1. **No pacote, antes de instalar** (`ci/nojit_static.py`, relatório `ci-results/recomp/demo-apk/nojit-static.txt`;
   se falhar, o APK é apagado). O pacote tem 13 arquivos, três bibliotecas ARM64 e nenhum arquivo do
   Windows. De cada original (`eurotrucks2.exe`, `fmod.dll`, `fmodstudio.dll`) são tiradas 400 janelas de
   32 bytes de instruções x86: **0 de 400 aparecem em qualquer arquivo do pacote** (controle: 400 de 400
   aparecem nos originais). A parte executável de `libets2.so` (92.701.168 bytes) vem do arquivo e nunca
   é gravável; a pilha não é executável.
2. **No processo, durante a sessão** (`ci/nojit_maps.py`, relatório `ci-results/recomp/demo-android/nojit-runtime.txt`).
   `libets2.so` é ligada com `--wrap=mmap,mmap64,mprotect`: todo pedido de memória executável feito por
   ela é recusado e contado. Nas sessões 33 e 34 (30 minutos cada, caminhão andando): **0 pedidos**. O
   mapa de memória do processo foi lido 29 vezes em cada uma (sessão 34: segundos 5 a 1.791): memória
   executável que não vem de arquivo: 0 bytes; memória gravável e executável ao mesmo tempo: 0 pedaços.

O que essas verificações **não** cobrem, para não dizer mais do que foi medido:

- O bloqueio de `mmap`/`mprotect` vale para `libets2.so` (jogo + FMOD + funções do Windows). As
  bibliotecas gráficas (`libOSMesa.so`, `libvkpass.so`) ficam fora dele.
- No CI não há GPU: o Vulkan do sistema é o SwiftShader, que monta em tempo de execução as rotinas dos
  *shaders* (aparece como `[anon:swiftshader_jit]`, 2,7 MB). É o driver de vídeo por software do
  Android do CI compilando *shaders* gráficos, não código x86 do jogo. Num aparelho real esse papel é do
  driver da GPU.
- Todo app Android tem a memória de JIT da máquina Java do sistema (`dalvik-jit-code-cache`). O app só
  tem uma `NativeActivity`; o jogo não passa por ela.
- A conversão OpenGL → Vulkan (Mesa zink) continua sendo feita enquanto o jogo roda (ver abaixo).
- Arquivos de mais de 2 GiB dentro do APK (dados do jogo) não são varridos pela verificação 1.

### Velocidade do código recompilado (19/11/2026)

Programa de teste `tests/bench/` (**não é o ETS2**): nove cargas, compilado para Windows x86-64,
recompilado, e o resultado de cada carga conferido com o do código original. Tabelas completas em
`ci-results/recomp/tests/bench-arm64.log` e `bench-x86_64.log`. Tempo total das nove cargas no ARM64 do
CI (clang 18 `-O1`, melhor de 3):

| Variante | ms | |
|---|---|---|
| `structure` (recompilador de 18/11: registradores na estrutura, todo acesso à memória ordenado) | 3.760,5 | |
| `all-ordered` (registradores em variáveis locais) | 2.566,1 | 1,47x mais rápido |
| `local` (o que o jogo usa: mais pilha, ponto flutuante, vetores e `REP MOVS/STOS` sem ordenação) | 2.052,6 | 1,83x mais rápido |
| `no-ordering` (sem ordenação nenhuma; **não é seguro** com threads, só mostra o custo) | 1.812,1 | |

Em x86-64 (mesmo processador do original): original 1.128,9 ms, `structure` 1.664,2, `local` 1.472,3,
ou seja, o código recompilado leva 1,30x o tempo do original nessas cargas.

O que mudou no tradutor: cada função guarda os registradores x86 que usa em variáveis locais de C
(o compilador os põe em registradores ARM) e só grava na estrutura `CPU` antes de chamadas e na saída;
as chamadas indiretas têm cache por ponto de chamada; os testes de NaN do ponto flutuante saíram do
caminho comum. No ARM, o x86 garante uma ordem entre threads que o ARM não garante: os acessos de
registradores gerais continuam ordenados (`ldar`/`stlr`); os de pilha (`push`/`pop`/`call`), os que vão
para registradores XMM e as cópias `REP MOVS/STOS` (com uma barreira no fim) são acessos simples. Essa
segunda escolha é uma troca: um programa que passasse ponto flutuante entre threads sem trava poderia
vê-los fora de ordem. `-DRT_VECTOR_ORDERED` e `-DRT_STRING_ORDERED` desfazem.

No ETS2 no CI isso **não** aumenta muito os quadros por segundo, e a medição mostra o porquê
(`RECOMP_PROFILE=1`, sessão 34, cabine): a cada 100 quadros (55 s), 88% do tempo da thread que desenha
é dentro da chamada que apresenta o quadro, e desses 48 s são espera pelo Vulkan por software terminar
o desenho; a thread usa 6% de um processador; o código traduzido do jogo ocupa 12%. Nos menus (6,8
quadros por segundo) o jogo quase não calcula nada e o limite é o mesmo. Sem GPU não há como medir o
ganho real em jogo.

### É recompilação, não emulação: o que está e o que não está no APK

- Todo o código x86-64 do jogo e das duas DLLs é convertido **antes**, no build, em C (uma função C
  por função original) e compilado pelo clang do NDK para ARM64. Dentro do app não existe emulador,
  interpretador nem JIT de x86: `lib/arm64-v8a/libets2.so` só contém código ARM64.
- As funções do Windows que o jogo chama (arquivos, threads, janelas, teclado, áudio) não são
  DLLs da Microsoft: são funções escritas aqui em C (`runtime/win32*.c`). O áudio, por exemplo, é a
  interface Core Audio (WASAPI) reescrita sobre o AAudio do Android (`runtime/win32_ext6.c`).
- A imagem original (`.exe`/`.dll`) ainda vai dentro do binário, porque o código recompilado lê dela
  os **dados**: textos, constantes, tabelas, recursos. O passo `lifter/pe_tool.py strip` zera os bytes
  de instrução: no build de 16/11/2026, 17.811.603 de 18.589.572 bytes das seções de código do
  `eurotrucks2.exe`, 1.258.910 de 1.299.174 do `fmod.dll` e 1.066.499 de 1.104.156 do
  `fmodstudio.dll`. Dos 762.920 bytes não nulos que sobram no `eurotrucks2.exe`, 692.181 são o byte de
  preenchimento 0xCC que o compilador põe entre funções e 70.739 são outros: 1.094 tabelas de `switch`
  no meio do código (64.878 bytes) e bytes que nenhuma função alcança como instrução. No `fmod.dll`
  sobram 28.218 de preenchimento + 9.900; no `fmodstudio.dll`, 34.944 + 1.820. A verificação acima
  confirma que nenhuma sequência de instruções do original está no pacote.
- **O que continua sendo tradução:** os gráficos. O jogo desenha em OpenGL (o executável não tem
  Vulkan) e o Mesa `zink` converte essas chamadas OpenGL em chamadas Vulkan enquanto o jogo roda. Isso
  é tradução de API, não de código de máquina, mas é tradução.
- DLLs: as duas que o jogo carrega sempre (`fmod.dll`, `fmodstudio.dll`) estão recompiladas no APK.
  `tobii_gameintegration_x64.dll` (rastreador de olhos, só carregada sob pedido e dependente de um
  serviço do Windows) ficou de fora. As DLLs do sistema (kernel32, user32, ole32...) não são
  distribuídas: suas funções são as reescritas acima.
- Cada biblioteca é movida para um endereço próprio (`pe_tool.py rebase`), traduzida com
  `lift.py --module`, e as chamadas do jogo para ela viram chamadas diretas de função C. O registro
  mostra `[recomp] library fmod: recompiled, 4272 functions` e
  `calls into recompiled libraries: 181 functions bound, 0 not found`.

### Quanto do código está traduzido (18/11/2026)

Contagem feita pelo `lifter/lift.py` no build (`ci-results/recomp/demo/lift-x64.log`,
`lift-fmod.log`, `lift-fmodstudio.log`):

| arquivo | funções | instruções x86-64 | traduzidas | sem tradução |
|---|---|---|---|---|
| `eurotrucks2.exe` | 91.794 | 4.245.096 | 4.245.096 (100%) | 0 |
| `fmod.dll` | 4.272 | 305.146 | 305.146 (100%) | 0 |
| `fmodstudio.dll` | 4.999 | 293.257 | 293.257 (100%) | 0 |

As últimas a entrar foram as instruções vetoriais largas (AVX, AVX2, FMA, AVX-512 com registradores
de máscara, BMI2): 932 no jogo, 454 no `fmodstudio.dll` e 3.024 no `fmod.dll`. São caminhos que os
programas escolhem quando o processador anuncia essas extensões. O `cpuid` deste runtime não as
anuncia, então esses caminhos normalmente não são executados; agora, se forem, existe código ARM
para eles em vez de uma parada.

"Traduzida" quer dizer que existe código C para a instrução. Que esse código faz o mesmo que o
original é o que os testes medem: `t13_avx`, `t14_avx2` e `t15_avx512` (2.033 casos, cada um com
48 ou 68 entradas, incluindo NaN, infinitos e denormais) executam cada forma no processador e
comparam com o recompilado. Esses três são programas de teste, não o jogo. Como poucas máquinas têm
AVX-512, a saída do processador fica gravada em `tests/ref/` e é usada quando a máquina não tem as
instruções. Um ponto fica fora da comparação: quando um produto escalar (`dpps`) recebe mais de um
NaN, qual deles aparece no resultado depende do processador; os testes tiram os NaN dessas entradas.

Resultados de 18/11/2026 com esse código:

- Programas de teste (não o jogo): 90 de 90 com saída idêntica à do original, em x86-64 e em ARM64
  (`ci-results/recomp/tests/SUMMARY.md`); função por função em ARM64, 301.823 chamadas idênticas e 0
  diferentes.
- Jogo, função por função em ARM64 (`ci-results/recomp/diff/game/compare-strict.txt`): 347.222
  chamadas idênticas e 15 diferentes. As 15 são os bits de estado do MXCSR (pendência conhecida);
  as 11 que antes paravam em instrução sem tradução sumiram.
- APK desse build no Android 14 ARM64 do CI (sessão 30, 16 minutos, Vulkan por software): 0 paradas,
  cabine em Erfurt, caminhão andando, som pelo AAudio, 1,7 quadro por segundo.
- O mesmo código com os dados dentro do APK (sessão 32, 24 minutos): 0 paradas, caminhão a 29 km/h,
  1,5 a 1,6 quadro por segundo na cabine.

### Download no celular: um `.apk` normal de 70 MB, link que não expira (21/11/2026)

**<https://github.com/Enzo-cyber2025/5/releases/download/ets2-demo-app/ets2-demo.apk>**

Um arquivo só, `ets2-demo.apk`, 70.336.809 bytes, sem login, sem validade, sem partes, sem `.zip` nem
`.rar`. Página da release: <https://github.com/Enzo-cyber2025/5/releases/tag/ets2-demo-app>.
SHA-256 `f01adb7a76711400f779fb6795946b1791d15ed1254cc8a4fb517f13c01f1c78`.

**Os 6,2 GB de dados do jogo não vão dentro deste APK.** O GitHub aceita no máximo 2 GiB por arquivo
de release e o APK com os dados tem 5,84 GiB, então um APK único com os dados e link sem validade
não cabe lá. Em vez disso:

1. Baixe e instale o `ets2-demo.apk` (o Android pede para permitir instalar apps desta fonte).
2. Abra o app. Ele mostra uma tela dizendo que precisa baixar 6,2 GB; toque nela.
3. O app baixa os dados sozinho (`android/game/fetch_files.c`), de outra release deste repositório
   (`ets2-demo-data-1.40.4.8`: os `.scs` da demo como o instalador da SCS os traz; `base.scs` em 6
   trechos de até 1 GiB, que o app junta). Cada trecho é conferido pelo SHA-256 antes do seguinte;
   um trecho que chega errado é baixado de novo.
4. Quando termina, o jogo começa. Daí em diante o app não usa mais a rede.

Se a rede cair ou o app for fechado no meio, ao abrir de novo ele continua sozinho de onde parou (o
que já foi conferido não é baixado outra vez). Precisa de uns 7 GB livres; use Wi-Fi. Os dados ficam
na pasta interna do app e saem junto com ele na desinstalação. O app agora pede uma permissão, a de
internet, só para isso.

![Tela inicial do APK pequeno](../ci-results/recomp/demo-shots/49-apk-pequeno-tela-inicial.jpg)
![O app baixando os dados](../ci-results/recomp/demo-shots/48-app-baixando-os-dados.jpg)
![Cabine em Erfurt com os dados baixados pelo app](../ci-results/recomp/demo-shots/49-apk-pequeno-cabine-erfurt.jpg)

O que o CI mediu (sessão 49, execução `44845510153`, Android 14 ARM64 em contêiner, sem nenhum dado
do jogo no aparelho; `ci-results/recomp/demo-small/`):

- O Android aceitou o APK (`adb install`) e o arquivo instalado é byte a byte o que foi montado.
  Dentro dele: 15 entradas, nenhum `.scs`.
- Um toque na tela começou o download. Aos 2.278.217.008 bytes o app foi morto de propósito
  (`am force-stop`) e aberto de novo: continuou sozinho, sem toque, e terminou. 6.203.253.253 bytes,
  62 a 70 MB/s na rede do CI, 0 falhas de conexão, cerca de 2 minutos ao todo.
- Lidos de volta no aparelho: **11 de 11 trechos e 6 de 6 arquivos com o SHA-256 dos arquivos do
  instalador** (`fetch-proof.txt`), nenhum `.part` sobrando.
- O jogo começou sozinho depois do download e desenhou 2501 quadros pelo renderizador Vulkan
  (Vulkan por software), 0 paradas, 0 shaders faltando; a sessão terminou na cabine em Erfurt.
- O `.apk` foi para a release só depois disso, e foi baixado de volta pelo link público sem login:
  byte a byte o que foi instalado e jogado (`small-release.txt`).
- O mesmo código de download, com o Java do PC no lugar do Android, buscou os 11 trechos pelos links
  públicos com duas interrupções e deu 6 de 6 arquivos byte a byte (execução `44838086766`,
  `ci-results/recomp/release-data/data-release.txt`). Programa de teste, não é o ETS2: o mesmo código
  com arquivos inventados passa em 12 verificações (`tests/fetch/run.sh`: paradas em 11 lugares, byte
  trocado, anotação perdida, trecho errado no servidor).

O que **não** foi medido: nada disto em um celular de verdade, nem em rede móvel ou Wi-Fi fraco (a
rede do CI não caiu nenhuma vez; a queda de rede só foi exercitada no programa de teste), nem com o
aparelho bloqueando a tela ou tirando o app da memória durante o download. A sessão 48 (execução
`44839739585`) fez o mesmo download até o fim, mas a conferência dela não conseguiu ler a pasta do
app e por isso nada foi publicado a partir dela. A linha `RESULT read on Android: 0 of 6` do
`android.log` é da conferência antiga, que só vale para dados dentro do APK; a que vale aqui é a do
`fetch-proof.txt`. Defeito conhecido: a primeira tela mostra "Precisa de 6.5 GB livres" sem dizer
quanto há livre (o espaço só é medido, e a falta dele avisada, depois do toque).

### O APK grande, com os dados dentro (20/11/2026)

Para quem não quer depender do download dentro do app: tudo vai dentro do APK, que não abre conexão
nenhuma. Há três jeitos de baixá-lo: em um arquivo só fora do GitHub (pode sumir), em um arquivo só
no GitHub (pede login, tem validade) e em partes (sem login, sem validade).

**Versão de 21/11/2026 (sessão 51), em um arquivo só, fora do GitHub, sem login (Gofile; o site apaga
o arquivo se ninguém baixar por alguns dias):** <https://gofile.io/d/63fCOUvM>

O que muda nela, depois do primeiro relato vindo de um celular de verdade ("a câmera no caminhão gira
de menos"; "geometria esticada em menus e telas 2D durante animações"):

- **Câmera ao dirigir.** No modo DIRIGIR, todo dedo fora dos botões gira a vista, também enquanto outro
  dedo segura ACEL ou FREIO. O caminho do dedo é multiplicado: 4x de início; o botão novo **CAM** troca
  entre 2x, 3x, 4x, 6x e 9x e a escolha fica guardada. A primeira versão mandava 1 passo de mouse por
  pixel. Medido no CI (execução `44865143137`): 190 pixels viraram 760 passos em 4x, 182 viraram 1092
  em 6x, e um segundo dedo girou a vista com ACEL apertado. **Não medido:** quanto a vista gira na
  cabine com isso (os gestos da sessão caíram na cena de abertura, antes da cabine), nem nada em celular.
- **Geometria esticada: NÃO corrigida.** A causa não foi achada. O que foi testado e descartado: o jogo
  escrever por cima de dados que o processador gráfico ainda ia ler. O renderizador ganhou um modo de
  teste (`RECOMP_VKR_LATE=n`) que trata o aparelho como n quadros atrasado, como um celular fica e o
  Vulkan por software do CI nunca fica; com 3 quadros de atraso, nas sessões 50 e 51, 21.715 trechos de
  buffers lidos por desenhos foram comparados e nenhum tinha sido alterado antes da hora, e as telas
  olhadas saíram certas. O defeito só apareceu no celular; falta saber se ele continua com o botão GFX
  em "Vulkan pelo Mesa" e em "OpenGL ES".

Pacote: 6.275.782.348 bytes, SHA-256 `ca814139485fc2d7f72046363de764c7ebabfc888d95adbfef86bbdefe282fb5`,
MD5 `2ca284a3c03fa04fc6bf4481d2a03de7`; o tamanho e o MD5 que o site calculou são esses (execução
`44867817449`). Instalado no Android 14 do CI, 13 de 13 arquivos do jogo iguais aos do instalador, 0
paradas em 903 s. O download em si não foi conferido, como na primeira versão.

**Primeira versão (20/11/2026, sessão 47), mesmo site:** <https://gofile.io/d/wDlbEDeJ>

Pedido pelo dono do repositório em 21/11/2026, depois de o download do artefato do GitHub parar para
ele em 2,6 GB. O envio foi feito pelo CI sem conta no site (execução `44855275449`,
`ci-results/recomp/release-host/`). O que foi conferido: o tamanho e o MD5 que o próprio site calculou
para o que recebeu são os do `ets2-demo-full.apk` da sessão 47 (6.275.782.348 bytes, MD5
`7bc8e990a2a4642f4c31c4ec8cb21e8a`), e a página, aberta de fora sem conta, mostra o arquivo de 6,3 GB
com o botão de download. **Não conferido:** o download em si. O site só entrega o arquivo pelo botão
da página, e o CI não o aperta; então não se sabe a que velocidade ele vem nem se continua depois de
uma queda. Depois de baixar, confira o SHA-256 da tabela abaixo se puder. Ninguém ficou com a chave
da conta de visitante usada no envio: o arquivo não pode ser renovado nem apagado por este projeto, e
some sozinho quando o site decidir (arquivos de visitantes sem download por cerca de 10 dias). A
primeira tentativa de envio falhou (resposta 502 do site com HTTP/2); com HTTP/1.1 foi em 138 s.

**Link que não expira e não pede login (release, em 6 partes de até 1000 MiB):**
<https://github.com/Enzo-cyber2025/5/releases/tag/ets2-demo-apk-s47>

O GitHub aceita no máximo 2 GiB por arquivo de release, então o APK vai como um arquivo 7z sem
compressão e sem senha, cortado em partes: `ets2-demo-apk-1gb.7z.001` até `.006`. Baixe as 6 para a
mesma pasta, uma de cada vez; abra a `.001` com o ZArchiver (Android) ou o 7-Zip (PC) e extraia: sai
o `ets2-demo-full.apk` da tabela abaixo. Se uma parte parar no meio, é só ela que se baixa de novo.
Espaço: 5,84 GiB das partes mais 5,84 GiB do APK extraído ao mesmo tempo; depois de apagar as
partes, a instalação ocupa outros 5,84 GiB.

Conferido pelo CI (execução `44835448591`, `ci-results/recomp/release-parts/release.txt`): as 6 partes
foram baixadas de volta pelos links públicos, sem login; uma delas foi interrompida de propósito
em 262.144.000 bytes e continuada pelo mesmo link (resposta 206, o servidor mandou só o resto); o
SHA-256 de cada parte é o da parte enviada (`parts.sha256`) e o `.apk` que elas dão é byte a byte
o da sessão 47. **Não testado:** a extração com o ZArchiver em um celular (o CI usou o `7z`).

A mesma release ainda tem o primeiro corte, em 3 partes de 2000 MiB (`ets2-demo-full.7z.001` a
`.003`, execução `44809033639`, também conferido); os dois cortes não se misturam.

**O `.apk` em um arquivo só (artefato; precisa de login no GitHub e tem validade):**
<https://github.com/Enzo-cyber2025/5/actions/runs/44809033639/artifacts/14664223984> (até 18/02/2027,
90 dias, o máximo do GitHub) e
<https://github.com/Enzo-cyber2025/5/actions/runs/44777640684/artifacts/14654405215> (até 27/11/2026).
São 5,84 GiB em um download só: se ele parar no meio, o navegador pode não conseguir continuar.

| | |
|---|---|
| Nome do arquivo baixado | `ets2-demo-full.apk` |
| Tamanho | 6.275.782.348 bytes (5,84 GiB) |
| SHA-256 | `445f2122f44e233b5c5878f6e015e7cda377aba0c0b53c4b22cc86f7d6c1691a` |
| Validade | release: sem validade, sem login; artefatos: 18/02/2027 e 27/11/2026, com login |
| Execução que gerou | `44777640684`, commit `989ff07c` (sessão 47: **naquela versão, o padrão era Vulkan nativo**, `runtime/vkr.c`; o botão GFX troca para "Vulkan pelo Mesa" ou "OpenGL ES do aparelho"). O APK da sessão 45 (`44763887558`, artefato `14646074430`) desenha igual; este só acrescenta o controle da camada de validação |

O envio usa `actions/upload-artifact@v7` com `archive: false`: o GitHub guarda o arquivo como ele é,
sem `.zip` em volta. Cada execução nova do workflow gera outro APK, com outro link e outro SHA-256
(a assinatura e as datas mudam); os dados do jogo dentro dele são os mesmos.

O APK **não está nos arquivos do repositório**: um arquivo de 5,84 GiB não entra no git, e ele contém
os arquivos do jogo, que são da SCS Software. O que está no repositório é o código que o gera e os
relatórios abaixo. A release acima existe porque o dono do repositório pediu um link sem validade
(`ci/release.conf`, `ci/release_apk.sh`, `.github/workflows/recomp-release.yml`); ela é pública e
pode ser apagada a qualquer momento na página de releases.

**Byte a byte.** Quatro comparações, todas feitas pelo CI na execução `44725750745`; os relatórios
estão em `ci-results/recomp/demo-android/`:

| O que foi comparado | Como | Resultado | Relatório |
|---|---|---|---|
| Cada arquivo de dados lido de dentro do APK contra o arquivo tirado do instalador oficial | `unzip -p` + `cmp`, byte por byte | **13 de 13 idênticos**, 6.205.230.949 bytes comparados, 0 pulados | `data-proof.txt` |
| Os mesmos bytes contra o SHA-1 que o próprio instalador da SCS traz para cada arquivo | `innoextract --list-checksums` + `sha1sum` | **13 de 13 dão o mesmo SHA-1** | `data-proof.txt`, `installer-checksums.txt` |
| O arquivo que o Android guarda depois de instalar contra o APK montado | `sha256sum` no aparelho de teste | **idêntico**, 6.258.644.521 bytes | `android.log` |
| O que o app lê no Android pela mesma função que o jogo usa para ler arquivos (`x_embed_pread`) contra os arquivos do instalador | SHA-256 de cada arquivo calculado dentro do app | **13 de 13 idênticos**, 6.205.230.949 bytes lidos | `data-proof-android.txt` |
| O `.apk` baixado de volta do link contra o APK montado | `download-artifact` + `cmp` | **idêntico**, 6.258.644.521 bytes; 1 arquivo no download, começa com `PK\x03\x04` | `download-proof.txt` |

SHA-256 de cada arquivo de dados (igual nos três lugares: instalador, dentro do APK, lido pelo app no
Android):

| Arquivo | Bytes | SHA-256 |
|---|---|---|
| `base.scs` | 6.143.823.061 | `f0e0f89490acc6699500755875b38062c2d1da6c24faf600485142470810f774` |
| `locale.scs` | 31.708.085 | `255917d3f697a23ce3c359b64bc08845ce53af564fe1083216a9aaf7e8c57225` |
| `effect.scs` | 18.448.870 | `c8203bc87a93cb9d634c843e3b8465e0b564d07fb31a174f1d5c27b229a79732` |
| `def.scs` | 9.248.281 | `15ad4f1b00ca5ecb260d05677e4391cbe5c0690d8d320961b4d63f85e219aa5d` |
| `manual.pdf` | 1.962.885 | `46150b609bc8fe1fcf29c688a61db08139361b37d7d828e45cf68cb28e443c05` |
| `core.scs` | 12.940 | `a24b7a1048364535992e1a6687379caeed976a0afc43f5ebdace004e9e38588c` |
| `base_cfg.scs` | 12.016 | `ff025df14bf7c911742591023230ce4f548439c1b58cbdeffe8961f463ff0a23` |
| `readme.rtf` | 5.355 | `0108b01785b4ad0e1ed210c6ccea6cc6041843fe3a52d912a19086fa8d4da425` |
| 5 arquivos em `licenses/` | 9.456 | em `data-sha256.txt` |

O instalador usado é o que o servidor da SCS entrega (`EuroTruckSimulator2_1_40_4_8_setup.zip`,
5.965.775.665 bytes, SHA-256 `2f366848ede678e4326de0e2ff0a7bcea60f7063d9ba876d8ad30902b8fea23b`).

Para conferir no seu aparelho ou computador: `sha256sum ets2-demo-full.apk` tem que dar o SHA-256 da
primeira tabela; `unzip -p ets2-demo-full.apk assets/game/def.scs | sha256sum` tem que dar o da
segunda. O `base.scs` está em 6 pedaços (`assets/game/base.scs.piece000` a `piece005`, 1 GiB cada):
`for i in 0 1 2 3 4 5; do unzip -p ets2-demo-full.apk assets/game/base.scs.piece00$i; done | sha256sum`.

**O que "byte a byte" cobre e o que não cobre.**

- Cobre os **dados do jogo**: são 100% os bytes do instalador, sem conversão, sem recompressão.
- Não se aplica ao **código**. O `eurotrucks2.exe` é x86-64 e o celular é ARM64; o código dentro do
  APK é outro por definição (26,2 MB viram 136,8 MB). O que se compara ali é o resultado de cada
  função, e esse número **não é 100%**: 347.222 chamadas iguais em todos os bits comparados e 15
  diferentes (execução `44641664463`, `ci-results/recomp/diff/game/`). As 15 diferem só nos bits de
  estado do MXCSR (o original lê `0x1fa0` ou parecido; o recompilado não acumula esses bits). Uma
  tentativa de tirar esses bits do processador (`RT_HOST_FPFLAGS`, só no workflow de comparação)
  baixou de 15 para 13 diferenças; não resolve e não é usada no jogo.
- Fora da conta nessa comparação: 210 chamadas (tempo esgotado ou processo de teste morto) e 41
  que dependem do processador.

**O que o app faz na hora de abrir.** Nada é copiado, descompactado ou baixado. O app lê o índice do
APK e cria 13 arquivos de marcação, sem conteúdo gravado, que servem de nome para o jogo abrir; a
leitura vai direto ao APK instalado. Na sessão 39 a pasta do app ocupava 25.744 KiB no aparelho de
teste, contra 6,2 GB de dados. A soma SHA-256 usada na prova acima só roda quando a variável de teste `RECOMP_HASH_DATA` é
dada; num celular ela não roda.

O que **continua sendo feito durante o jogo** no caminho OpenGL ES, porque o jogo pede OpenGL 3.3 de
PC e o celular tem OpenGL ES: o texto de cada shader é ajustado quando o jogo o envia, alguns formatos
de textura são trocados por equivalentes, e texturas S3TC/RGTC são decodificadas pelo processador só
se o aparelho não as aceitar (no aparelho de teste foram passadas como estão). Fazer isso antes
exigiria reescrever os `.scs`, e aí os dados deixariam de ser byte a byte os do instalador.

### Arquivos do jogo: dentro do APK, lidos no lugar (18/11/2026)

**Correção.** Este texto dizia que os dados não cabiam no APK porque "o Android recusa APK acima de
4 GiB". Isso nunca tinha sido testado e está errado. O que o código do Android mostra é mais estreito:
as assinaturas novas (v2/v3) não são procuradas num arquivo ZIP64 (`ApkSigningBlockUtils`: "ZIP64 APK
not supported"). A assinatura antiga (v1, a do JAR) continua valendo, desde que o app declare
`targetSdkVersion` 29 ou menor. Foi esse o caminho feito e medido:

- **Um APK só, com os 6,2 GB dentro.** `android/game/embed_data.py` pega o APK sem dados e grava os 13
  arquivos do jogo como entradas `assets/game/...`, sem compressão, cada uma começando num múltiplo de
  16.384 bytes. O resultado é um ZIP64 de **6.254.827.049 bytes** com 31 entradas, assinado só com v1.
  `zipalign` e `apksigner` recusam ZIP64, então o ZIP e a assinatura (`MANIFEST.MF`, `CERT.SF`,
  `CERT.RSA`) são escritos pelo próprio script.
- **Nenhuma entrada chega a 4 GiB.** Pela leitura do código com que o Android confere a assinatura v1
  (`android_util_jar_StrictJarFile.cpp`), o tamanho de cada entrada é guardado em 32 bits. Por isso o
  `base.scs` (6.143.823.061 bytes) vai em 6 pedaços de até 1 GiB (`base.scs.piece000` ...); para o
  jogo continua sendo um arquivo só. O que foi instalado e medido é esta forma, em pedaços.
- **Nada é extraído nem baixado.** `runtime/win32_ext8.c` lê o diretório do ZIP64 e cria, na pasta do
  app, um arquivo vazio do mesmo tamanho para cada arquivo do jogo (só nome e tamanho, sem ocupar o
  espaço: a pasta do app inteira usava 25.744 KiB 45 s depois de abrir, quase tudo a imagem do
  executável, de 26.243.648 bytes). Quando o jogo abre um deles, o runtime abre o próprio
  APK instalado e lê ou mapeia os bytes na posição da entrada. Só leitura: escrever num arquivo desses
  devolve o erro 5 do Windows.
- *(Vale para o APK grande daquela sessão. Desde 21/11/2026 o app tem de novo código de rede e a
  permissão de internet, usados só pelo APK pequeno para buscar os dados; ver "Download no celular".)*
  **O app não tem mais código de rede nem permissão nenhuma** (`requested permissions:` vazio no
  `dumpsys`). A tela de download foi removida.

**Tamanhos e se está completo (19/11/2026, execução `44632943555`, `demo-android/full-apk.log`).**

| O quê | Bytes |
|---|---|
| Instalador oficial (`EuroTruckSimulator2_1_40_4_8_setup.zip`) | 5.965.775.665 |
| Jogo instalado no Windows: 24 arquivos | cerca de 6.265.000.000 (5.975 MiB) |
| Desses, os 13 arquivos de dados que vão no APK | 6.205.230.949 |
| APK só com o app (código do jogo recompilado, runtime, bibliotecas) | 57.512.063 |
| APK completo | 6.258.611.753 |
| Conteúdo dos 6 arquivos `.scs` depois de descomprimido | 17.306.068.743 |

Os 11 arquivos que não vão no APK são só do Windows: os dois `eurotrucks2.exe` (32 e 64 bits; o de 64
é o que foi recompilado), `fmod.dll` e `fmodstudio.dll` (recompiladas), as DLLs do Tobii e três
`.cmd`. O código cresce (26,2 MB de x86-64 viram 136,8 MB de ARM64), mas isso já está nos 57 MB do
app, comprimido. Não existe uma versão de 13 GB desta demo: os dados são os mesmos arquivos, byte a
byte, porque não são código e não mudam com o processador.

`ci/scs_check.py` abre cada `.scs`, lê o índice do próprio arquivo e confere **cada arquivo de dentro**
(descomprime, compara tamanho e CRC-32 com o índice) e se sobram bytes que nenhuma entrada explica:

| Arquivo | Entradas | Com defeito | Bytes sem dono |
|---|---|---|---|
| `base.scs` | 116.166 | 0 | 0 (fora os 4.076 de preenchimento do cabeçalho) |
| `def.scs` | 22.872 | 0 | 0 |
| `effect.scs` | 14.066 | 0 | 0 |
| `locale.scs` | 214 | 0 | 0 |
| `core.scs` | 9 | 0 | 0 |
| `base_cfg.scs` | 2 | 0 | 0 |

São 153.329 entradas, todas presentes e com o CRC-32 certo. O jogo, ao abrir, conta as mesmas
quantidades (`[hashfs] base.scs: Created and validated, 116166 entries`). O que isso não prova: que
o instalador da SCS traz tudo o que o jogo um dia pede. O registro do jogo tem duas linhas de erro de
conteúdo desde as primeiras sessões que chegaram ao mapa (`Missing data for ferry item!
(ferry.portotorres ...)` e `Game state load failed. Game state will be restored from the initial
save.`); não foi conferido se a demo no Windows escreve as mesmas.

O que foi medido antes (`ci-results/recomp/demo-android/`, execuções `44386581196` e `44418008809`):

| Verificação | Resultado |
|---|---|
| Leitura de volta com o leitor ZIP do Python, cada entrada contra a assinatura | "every entry signed and intact" |
| `unzip -t` | sem erros |
| `jarsigner -verify` (Java) | `jar verified` |
| `adb install` no Android 14 ARM64 **sem nenhuma pasta de dados** | `Success`, 29 s (`install.txt`); `targetSdk=29`, `apkSigningVersion=1` |
| O que o jogo vê em `C:\game` | `base.scs=6143823061` e os outros, com os tamanhos certos |
| Conferência do próprio jogo (`[hashfs] ... Created and validated`) | os 6 `.scs` validados, com os mesmos resumos da sessão 30, que usou arquivos comuns |
| Sessão 32 (24 min, só o APK instalado) | 0 paradas, 79 comandos, 4.300 quadros, cabine em Erfurt, motor ligado, **caminhão a 29 km/h** (`demo-shots/32-…`), 1.433 s de som com 7,1 s de falhas |

Programa de teste, não é o ETS2 (`tests/embed/`, roda em todo `recomp-tests`, x86-64 e ARM64): um
programa Windows recompilado lista, abre, lê, posiciona e mapeia os mesmos arquivos duas vezes, uma em
arquivos comuns e outra dentro de um pacote, e as saídas têm de ser iguais. Três rodadas, uma delas com
um pacote ZIP64 de 4,40 GiB: 72 linhas iguais em cada uma.

Limites, sem enfeite:

- **Só foi instalado no Android 14 do CI** (contêiner redroid, `adb install`). Nunca num celular. Em
  aparelho real o instalador da tela, o Play Protect (que avisa sobre app feito para Android antigo) e
  o espaço livre (o Android copia os 6,25 GB) não foram testados.
- A sessão 31, primeira com este APK, chegou à cabine mas o caminhão ficou parado: o roteiro mandou os
  toques de dirigir enquanto o mapa ainda carregava. Na sessão 32 os toques foram mandados depois de a
  cabine aparecer.
- O APK contém os arquivos da SCS Software. Ele sai só como artefato da execução, guardado por 3 dias,
  e nunca é commitado.

### Gráficos pelo OpenGL ES do aparelho (19/11/2026)

Desde a sessão 35 o app tem mais de um caminho de gráficos. **Desde a sessão 45 o renderizador próprio
em Vulkan 1.3 foi o padrão geral**, com duas exceções atuais: aparelhos sem suporte suficiente e o
padrão Mesa para Samsung/Xclipse descrito adiante. O OpenGL ES descrito aqui é uma reserva e uma das
opções do botão **GFX**. O texto desta seção descreve a camada OpenGL ES como foi medida nas sessões
35 a 39, quando era o padrão:

1. **OpenGL ES do aparelho** (padrão; `runtime/gl_es.h`, usado por `runtime/gl_host.c`). O OpenGL 3.3 do
   jogo é entregue direto à biblioteca OpenGL ES 3.x que o fabricante do celular fornece (`libEGL.so` e
   `libGLESv3.so`). Não passa pelo Mesa nem pelo Vulkan do app.
2. **Mesa/zink sobre Vulkan** (o caminho antigo, seção seguinte). Fica como reserva: o botão **GFX** na
   tela troca de um para o outro (a escolha vale a partir da próxima abertura), e o app troca sozinho
   se o aparelho não der um contexto OpenGL ES 3 ou se o autoteste do início desenhar errado.
   `RECOMP_GFX=mesa` ou `gles` em `env.txt` força um deles.

Isto continua sendo conversão feita enquanto o jogo roda, só que menor: o OpenGL ES 3.2 tem quase tudo
do OpenGL 3.3. O que a camada faz:

- Texto dos shaders: `#version 330` vira `#version 320 es` na primeira linha, entram as precisões que o
  ES exige, e as saídas de shader de fragmento ganham número (`layout(location = N)`), que o ES exige
  quando há mais de uma.
- Formatos de textura que o ES não aceita são reordenados na entrada (BGRA, 16 bits empacotados) ou
  trocados por um equivalente (SRGB8 vira SRGB8_ALPHA8, porque o jogo desenha em texturas SRGB8 e o ES
  não deixa). Texturas S3TC/RGTC vão comprimidas quando o aparelho aceita; senão são descomprimidas
  pela CPU.
- Funções que o ES não tem (`glPolygonMode`, `glDrawBuffer`, `glMapBuffer`, consultas `SAMPLES_PASSED`
  ...) são refeitas com as que ele tem ou ignoradas quando não mudam a imagem.

O que foi medido:

| Verificação | Resultado |
|---|---|
| **Todos** os shaders do jogo, não só os de uma sessão (`ci/shader_census.py`, workflow `recomp-shaders`, relatório em `ci-results/recomp/shaders/census.txt`) | 2.408 shaders dentro de `effect.scs`. Depois da camada: 2.406 válidos no compilador de referência (glslang) e 2.406 aceitos pelo compilador OpenGL ES do Mesa, com e sem conversão implícita de inteiro. Os 2 recusados são recusados também na forma original, como OpenGL 3.3 (uma `struct` com sampler). 564 shaders de fragmento têm 2 ou 4 saídas; todos saem numerados. |
| Camada contra uma biblioteca de mentira (`tests/gles/test_es.c`) | 81 verificações, 0 erradas (x86-64 e ARM64). Programa de teste, não é o ETS2. |
| Camada contra uma biblioteca OpenGL ES de verdade, a do Mesa (`tests/gles/real_es.c`) | 32 verificações, 0 erradas, também com a descompressão por CPU forçada (x86-64 e ARM64). Programa de teste, não é o ETS2. |
| O jogo no Android 14 do CI, sessão 37 (execução `44632943555`) | 30 min, 0 paradas, 77 comandos. Biblioteca do "aparelho": ANGLE 2.1.1, OpenGL ES 3.2. Menus, assistente de controle, mapa e cabine em Erfurt desenhados (`demo-shots/37-…`). Nenhum shader recusado, nenhum framebuffer recusado, 0 erros de OpenGL. 1.800 s de som, 0,0 s de falhas. |

As sessões 35 e 36 acharam três erros que os testes de mesa não acharam, todos corrigidos: a linha
`#version` não ficava na primeira linha (tela preta, todos os shaders recusados); o ANGLE exige número
em cada saída quando há mais de uma (metade dos shaders de fragmento recusada); SRGB8 não serve de alvo
de desenho no ES.

Limites, sem enfeite:

- **O CI não roda numa GPU física.** Nele, OpenGL ES é o ANGLE do Google sobre Vulkan calculado
  pela CPU. O usuário reportou que OpenGL ES ficou correto no Samsung/Xclipse dele; isso não equivale
  a um teste completo da camada nem informa modelo, versão do Android ou desempenho.
- **A velocidade no CI não mudou** (mundo 3D 1,7 a 1,9 quadro por segundo, igual ao caminho Mesa): em
  100 quadros, 50 de 52 segundos são espera pela biblioteca gráfica, que ali desenha com a CPU (3,4
  processadores ocupados). O código do jogo traduzido usa 5% do tempo. Num aparelho com GPU essa espera
  é o trabalho da GPU; quanto ela leva não foi medido.
- A imagem pronta ainda é lida de volta e copiada para a janela pela CPU (`show()` em
  `android/game/main.c`): 0,1 s a cada 100 quadros no CI.
- Faltam na camada: `noperspective`, `glGetTexImage`, `glTexImage1D`. Nenhum dos 2.408 shaders usa
  `noperspective`; se o jogo chama as outras duas não foi medido.
- O manifesto do app declara Vulkan 1.3 como desejado, não obrigatório (`android:required="false"`):
  num aparelho com Vulkan mais antigo o app instala e desenha por este caminho OpenGL ES.

### Driver do sistema e Xclipse (caminho Mesa/zink)

Vale para o caminho de reserva. O app não leva driver de vídeo. `runtime/gl_host.c` abre o `libvulkan.so` do aparelho e o zink escolhe
a GPU dele (Xclipse nos Exynos, Adreno, Mali). No início o app mostra e registra o dispositivo:
`[vk] Vulkan device in use: <nome>; ... this is the system's own driver`. Se o Android só oferecer
Vulkan por software, aparece um aviso.

Para Xclipse (fabricante `0x144D` ou nome contendo "Xclipse") `runtime/vk_pass.c` liga de saída a
lista de precaução do modo seguro (esconde `VK_EXT_extended_dynamic_state` 1/2/3,
`vertex_input_dynamic_state`, `graphics_pipeline_library`, `descriptor_buffer`,
`color_write_enable`). A regra foi criada por relatos de texturas quebradas com zink em Xclipse antes
da One UI 7 (PojavLauncher, issues 5180, 6667 e 6676). No comparativo reportado pelo usuário em um
Samsung/Xclipse, Vulkan (Mesa) e OpenGL ES ficaram corretos, enquanto os artefatos apareceram apenas
no Vulkan nativo. O modelo e a versão do Android não foram informados; o resultado localiza o problema
no caminho nativo, mas não identifica a operação defeituosa. `RECOMP_VK_HIDE=none` em `env.txt`
desliga a regra do Mesa/zink.

### Vulkan 1.3 ou mais novo (sessão 40, 20/11/2026)

Esta seção descreve o caminho **pelo Mesa** (OpenGL convertido para Vulkan), que foi o padrão das
sessões 40 a 44. Depois, o padrão geral passou ao renderizador próprio; hoje Mesa também é o padrão
automático em Samsung/Xclipse quando não há escolha de gráficos salva. Nos demais aparelhos, continua
a primeira reserva e a opção "Vulkan (Mesa)" do botão GFX. Por ele o app desenha **através do Vulkan
do aparelho, versão 1.3 ou mais nova**.

- Antes de carregar o Mesa, `runtime/vk_version.h` cria uma instância Vulkan só para ler duas versões:
  a que o carregador do sistema oferece e a que o aparelho oferece. Se alguma for menor que 1.3
  (`RECOMP_VK_MIN` muda o mínimo), o Mesa não é usado e o app segue pelo OpenGL ES do aparelho, com um
  aviso na tela dizendo qual Vulkan o aparelho tem.
- `runtime/vk_pass.c` registra a versão com que o Mesa cria a instância e conta as chamadas de comandos
  que só existem a partir do Vulkan 1.3.
- O botão **GFX** continua trocando entre "Vulkan (pelo Mesa)" e "OpenGL ES do aparelho".

Medido na sessão 40 (execução `44725750745`, Android 14 ARM64 no CI, driver SwiftShader, que é Vulkan
por software; `ci-results/recomp/demo-android/recomp.log.txt`):

| | |
|---|---|
| Versões lidas | carregador 1.3.0, aparelho 1.3.0 ("SwiftShader Device (LLVM 10.0.0)") |
| Instância criada pelo Mesa | Vulkan 1.3.0, resultado 0 (sem erro) |
| Recursos do Vulkan 1.3 que o Mesa ligou | `dynamicRendering`, `synchronization2`, `maintenance4` e outros 11 |
| Chamadas de comandos que só existem do 1.3 em diante, até o quadro 3000 | 463.158 (`vkCmdBeginRendering` 44.453, `vkCmdEndRendering` 44.453, `vkCmdPipelineBarrier2` 374.252) |
| Até o mesmo ponto | 490 pipelines, 438.626 desenhos, **0 chamadas Vulkan com erro** |
| Sessão | 1.209 s, app rodando no fim, 0 paradas; cabine do Iveco em Erfurt (`demo-shots/40-vulkan13-cabine-erfurt.jpg`) |
| Quadros por segundo | menus 6,5 a 6,9; no mundo 3D 0,7 a 1,0 |

O mundo 3D ficou mais lento do que na sessão 34 pelo mesmo caminho (1,8 a 1,9) e do que na sessão 39
pelo OpenGL ES (1,9). Esta sessão rodou com o registro `RECOMP_GL_MAP=1` ligado (seção seguinte); se a
diferença vem dele não foi medido. Os números desta sessão são Vulkan por software no CI e **não dizem
como fica o desempenho numa GPU física**. O comparativo informado pelo usuário é o único resultado
físico descrito aqui e só confirma os modos gráficos no Samsung/Xclipse dele.

Teste da checagem de versão (programa de teste, não é o ETS2): `tests/vk13/`, contra uma biblioteca
Vulkan de mentira que responde 1.3, 1.2 ou 1.1: 24 verificações, 0 erradas, em x86-64 e ARM64
(`ci-results/recomp/tests/vk13-*.log`).

**Isto ainda é conversão enquanto o jogo roda**: o jogo chama OpenGL e o Mesa transforma cada chamada
em Vulkan. Não é um renderizador Vulkan nativo.

### O renderizador do próprio jogo: onde ele está (sessão 40)

Pedido: reescrever a renderização em Vulkan a partir do código do jogo, sem conversão. **Isso não está
feito.** O que está feito é o primeiro passo: medir qual parte do executável é o renderizador.

Com `RECOMP_GL_MAP=1` o runtime anota, em cada chamada de função OpenGL, de que ponto do jogo ela veio
(`runtime/win32_ext.c`). `ci/render_map.py` junta isso com a lista de funções do jogo. Resultado da
sessão 40, 20 minutos de menus e mundo 3D (`ci-results/recomp/demo-android/render-sites.txt`):

| | |
|---|---|
| Pontos do jogo que chamam OpenGL | 395 |
| Funções do jogo onde esses pontos estão | **64** de 91.794 |
| Tamanho dessas 64 funções no executável original | 69.328 bytes de código x86-64 (de 26,2 MB) |
| Funções OpenGL diferentes usadas | 95 (das 2.982 que o runtime oferece) |
| Chamadas contadas | 5.961.810 |

- 51 das 64 funções ficam juntas, entre os endereços `0x14018d2f0` e `0x1401a6780`: é a camada OpenGL
  do motor. Cada uma faz uma tarefa: `0x14018e390` só chama `glUseProgram`; `0x14019eb40` faz os
  desenhos (`glDrawArrays`, `glDrawElementsBaseVertex`, `glDrawElementsInstancedBaseVertex`);
  `0x14019b550` envia os valores dos shaders (`glUniform*fv`, 3,5 milhões de chamadas); `0x14019ad30`
  liga e desliga mistura, profundidade e estêncil.
- As outras 13 só aparecem chamando `glClear` e `glClearColor`.
- Os shaders chegam como texto GLSL enquanto o jogo roda: 272 `glShaderSource`, 136 programas.
- O executável não traz nomes para as classes do jogo: só 168 classes têm informação de tipo, e
  nenhuma é de desenho (`ci-results/recomp/demo/render-classes.txt`). Os nomes terão de ser dados à mão.

Limites desta medição: ela só vê as funções que foram chamadas nesses 20 minutos (chuva, noite, outras
telas podem usar mais), e o endereço anotado é o de retorno, então uma função que salta para o OpenGL
em vez de chamar aparece com o endereço de quem a chamou.

Estado desses passos em 20/11/2026 (detalhes na seção seguinte):

1. Renderizador Vulkan escrito à mão: **feito** (`runtime/vkr.c`), o jogo roda nele (sessões 42 e 43).
2. Shaders do jogo convertidos para SPIR-V na montagem do APK: **feito**, 2.405 de 2.407.
3. Trocar as 51 funções da camada OpenGL do jogo por funções nativas: **não feito**. O código do jogo
   continua chamando as funções com nome `gl...`; o que mudou é quem atende: em vez do Mesa, o
   renderizador novo executa cada uma com comandos Vulkan.
4. Comparar as imagens com as do caminho pelo Mesa: feito a olho em duas telas (ativação e cabine);
   comparação ponto a ponto **não feita**.

### Renderizador próprio em Vulkan 1.3: caminho nativo (sessões 42 a 47)

`runtime/vkr.c` (cerca de 2.650 linhas de C) é um renderizador escrito à mão sobre Vulkan 1.3. Ele
continua sendo a escolha automática na maioria dos aparelhos. **Em Samsung/Xclipse, quando o usuário
ainda não salvou uma escolha de gráficos, o app começa pelo Vulkan (Mesa)**: no comparativo reportado
pelo usuário, os artefatos aparecem no Vulkan nativo, mas não no Mesa nem no OpenGL ES. Isso é uma
proteção por padrão, não uma correção da causa dentro do renderizador nativo. O botão GFX mantém
Vulkan nativo como escolha manual; uma escolha salva pelo usuário é respeitada. As chamadas do jogo
vão direto ao renderizador quando ele é escolhido: não há Mesa, OpenGL ou OpenGL ES carregado e nenhum
shader é compilado no aparelho. Mesa sobre Vulkan e OpenGL ES continuam disponíveis no APK.

**Aviso sobre "na GPU":** o CI não tem placa de vídeo nem celular: o "aparelho Vulkan" dele é o
SwiftShader, que calcula tudo no processador. O comparativo físico informado pelo usuário confirma os
modos que funcionam no Samsung/Xclipse dele, mas não testa a alteração do padrão (ainda sem APK novo)
nem revela modelo, versão do Android ou causa exata. Outros modelos de Xclipse, Adreno e Mali continuam
sem validação física.

O que foi feito para o padrão ser "Vulkan nativo na GPU" (sessão 45):

- **Escolha do aparelho Vulkan:** quando há mais de um, o renderizador prefere placa de vídeo
  separada, depois integrada, depois virtual, e só por último um que desenhe pelo processador
  (`RECOMP_VKR_DEVICE=<parte do nome>` força um). O registro e a faixa na tela dizem o nome e o tipo;
  se o aparelho só tiver Vulkan por software, a faixa avisa.
- **Imagem direto para a tela:** o renderizador cria uma `VkSwapchain` sobre a janela do Android
  (`VK_KHR_android_surface`) e desenha nela a imagem pronta do jogo e, por cima, os botões do app.
  A imagem não é mais lida de volta nem copiada pelo processador a cada quadro. Se o aparelho não
  aceitar (ou parar de aceitar), o app volta sozinho para a cópia pelo processador.
- **Memória em blocos:** texturas e buffers recebem pedaços de blocos grandes (32 MB) em vez de uma
  alocação Vulkan cada (aparelhos limitam o número de alocações, em geral a 4.096).
- **Reserva automática:** sem Vulkan 1.3 o app segue pelo Mesa e depois pelo OpenGL ES, com uma faixa
  dizendo o motivo. Se o app fechar duas vezes seguidas antes de desenhar 30 quadros neste caminho,
  a abertura seguinte usa o Mesa e avisa (GFX escolhe o Vulkan nativo de novo).
- **Verificação das regras do Vulkan:** com `RECOMP_VKR_VALIDATE=1` o renderizador roda sob a camada
  de validação da Khronos (vai dentro do APK, 27,7 MB, usada só nesse caso), que confere cada chamada
  Vulkan contra a especificação, inclusive regras que um Vulkan por software tolera e o driver de um
  celular pode não tolerar.

Como funciona:

- Shaders: `ci/shader_pack.py` tira os 2.407 textos GLSL de `effect.scs` durante a montagem do APK e
  os converte para SPIR-V com o `glslang`; o pacote (`assets/vkr/shaders.vkpack`, 8.926.852 bytes) vai
  dentro do APK e é lido no lugar. Quando o jogo entrega um texto, o renderizador acha o SPIR-V pronto
  pelo hash do texto. Medido na sessão 41: o jogo entrega os textos do arquivo com 1 byte a mais na
  frente (172 de 172), por isso o hash é contado a partir de `#version`.
- 2 dos 2.407 shaders (de fragmento) o `glslang` recusa ("non-uniform struct contains a sampler");
  programas que os usem não desenham neste caminho. Em 40 minutos de sessão nenhum foi pedido.
- Cada estado e cada desenho vira comando Vulkan direto (pipelines guardadas por estado, `dynamic
  rendering`, conjuntos de descritores, buffers mapeados, cópias entre imagens).
- Texturas BC (DXT/RGTC): usadas como estão quando o Vulkan do aparelho aceita; quando não aceita, o
  renderizador as descomprime no processador (só verificado no programa de teste).
- A imagem pronta vai para a tela por `VkSwapchain` (desde a sessão 45; nas sessões 42 a 44 era
  copiada pelo processador).

Medido com o jogo (Android 14 ARM64 no redroid, Vulkan por software SwiftShader 1.3.0, sem placa de
vídeo; `ci-results/recomp/demo-android/render-vulkan.txt`):

| | Sessão 42 | Sessão 43 | Sessão 44 | Sessão 45 (APK do link) |
|---|---|---|---|---|
| Como o caminho foi escolhido | `RECOMP_GFX=vulkan` | `RECOMP_GFX=vulkan` | `RECOMP_GFX=vulkan` | **pelo app, sozinho (padrão)** |
| Duração, paradas do jogo | 1.207 s, 0 | 1.206 s, 0 | 1.206 s, 0 | 1.206 s, 0 |
| Quadros / desenhos | 4.001 / 1.696.503 | 3.501 / 1.284.887 (no último registro) | 3.501 / 1.343.698 (no último registro) | 3.501 / 1.352.359 (no último registro) |
| Programas de shader ligados / pipelines | 137 / 218 | 150 / 227 | 150 / 227 | 166 / 258 |
| Shaders pedidos que faltavam no pacote | 0 | 0 | 0 | 0 |
| Operações pedidas e não feitas | 0 | 0 | 0 | 0 |
| Quadros entregues à tela pela `VkSwapchain` | 0 (cópia pelo processador) | 0 | 0 | **3.500 de 3.501**; a tela não precisou ser refeita |
| Quadros lidos de volta pelo processador | todos | todos | todos | 10 (só para o registro) |
| Blocos de memória Vulkan | um por textura/buffer | idem | idem | **31 no máximo, para 518 texturas e buffers** |
| Menus, quadros por segundo | 6,6 a 6,7 | 4,8 a 6,0 | 5,1 a 6,0 | 5,0 a 5,6 |
| Mundo 3D (cabine em Erfurt) | 1,8 | 1,6 a 1,9 | 1,6 a 1,9 | 1,5 a 1,8 |
| Som | - | 1.200 s, 0,0 s de falhas | 1.200 s, 0,0 s de falhas | 1.200 s, 0,1 s de falhas |
| Imagem | cabine desenhada, **escura demais** | brilho corrigido | igual à 43 | igual à 43, com os botões do app desenhados pela placa por cima |
| Botão GFX | - | - | compilado, não apertado | **apertado 3 vezes**: a escolha gravada passou por Mesa, OpenGL ES e voltou ao Vulkan nativo (`demo-shots/45-vulkan-nativo-padrao-botao-gfx.jpg`) |

- Sessão 42: primeira vez que o jogo rodou neste renderizador. A imagem saiu escura: o jogo liga
  `GL_FRAMEBUFFER_SRGB` e copia a imagem final sRGB para a janela, e a janela não fazia a conversão.
  Corrigido na sessão 43 (`demo-shots/42-renderizador-vulkan-cabine-escura.jpg` e
  `43-renderizador-vulkan-cabine-erfurt.jpg`).
- Velocidade: igual à melhor medida do caminho pelo Mesa na mesma máquina (1,8 a 1,9 na sessão 34) e
  maior que a da sessão 40 (0,7 a 1,0, que tinha um registro extra ligado). **Não é uma medida de
  celular**: a máquina de teste desenha pelo processador, então quase todo o tempo é do SwiftShader
  calculando os pontos, em qualquer caminho.

- Sessão 45: a velocidade não mudou em relação às sessões 43 e 44 (dentro da variação entre sessões),
  como esperado nesta máquina: sem placa de vídeo, o tempo é do SwiftShader calculando os pontos, e a
  cópia que a `VkSwapchain` evita era uma parte pequena dele. O ganho de não ler a imagem de volta só
  pode aparecer em uma placa de vídeo de verdade, e isso não foi medido.

Sessões 46 e 47, o jogo sob a camada de validação da Khronos (`RECOMP_VKR_VALIDATE=1`; a camada
1.4.363.1 confere cada chamada Vulkan do renderizador contra a especificação):

| | Sessão 46 | Sessão 47 |
|---|---|---|
| Execução | `44770552838` | `44777640684` |
| Controle (uma chamada errada de propósito no início; a camada tem que acusar) | não existia ainda | **acusada**: a camada estava conferindo |
| Mensagens da camada (erros e avisos) | 0 | **0** |
| Quadros / desenhos conferidos (último registro) | 3.501 / 1.432.497 | 3.501 / 1.591.634 |
| O que foi desenhado | menus e a cabine em Erfurt (1,7 quadro por segundo) | menus e a vista aérea de Erfurt da introdução do primeiro trabalho (2,2 a 2,5); o roteiro de toques não chegou à cabine desta vez |
| Duração, paradas, som | 1.212 s, 0, 1.200 s com 0,0 s de falhas | 1.205 s, 0, 1.200 s com 0,0 s de falhas |

- O que isso mostra: nas cenas visitadas o renderizador não quebrou nenhuma regra do Vulkan que a
  camada confere. A cabine só foi conferida na sessão 46, que ainda não tinha o controle; a sessão 47,
  com o controle, conferiu os menus e outra cena 3D (`demo-shots/47-vulkan-nativo-validado-erfurt.jpg`).
- O que isso **não** mostra: que qualquer driver de celular aceita tudo (drivers têm defeitos próprios)
  nem a velocidade. O resultado informado pelo usuário é apenas um comparativo visual no Xclipse dele; o
  renderizador nativo continua sem diagnóstico técnico e outras GPUs não foram testadas.

Programa de teste (**não é o ETS2**): `tests/vkr` desenha cenas com resultado conhecido usando só o
renderizador. **65 verificações, 0 erradas**, em três implementações de Vulkan por software
(SwiftShader; lavapipe x86-64 e ARM64 no CI), também com as texturas BC descomprimidas pelo
renderizador. Desde a sessão 45 o teste inclui: 8.000 texturas e buffers vivos ao mesmo tempo em 2
blocos de memória; a imagem e os botões entregues a uma `VkSwapchain` e conferidos ponto a ponto; a
janela sendo tirada e devolvida. O teste `tests/vkr/test_policy.c` confere também o fallback
automático em Xclipse e que a escolha manual mantém o Vulkan nativo disponível (5 verificações). No
CI o teste do renderer roda mais uma vez sob a camada de validação da Khronos: 0 mensagens, com o
controle acusado (`ci-results/recomp/tests/vkr-x86_64.log`, `vkr-arm64.log`).

Como usar no APK: fora de Samsung/Xclipse, o padrão continua sendo "Vulkan 1.3 nativo". Em
Samsung/Xclipse, sem uma escolha de gráficos salva, o padrão é "Vulkan (Mesa)" e a faixa inicial
explica o motivo. O botão **GFX** escolhe para a próxima abertura entre "Vulkan (Mesa)", "OpenGL ES do
aparelho" e "Vulkan nativo"; uma escolha manual fica guardada. Assim, Vulkan nativo continua
acessível para comparar ou testar no Xclipse, sem ser escolhido automaticamente.

O que não foi medido ou não está feito:

- O APK usado no comparativo do usuário antecede esta alteração; **a seleção automática de Mesa em
  Xclipse ainda não foi verificada num APK atualizado**. Não foi feita uma investigação do defeito
  dentro do renderer nativo.
- A janela mudando de tamanho ou o app indo para o fundo e voltando com a `VkSwapchain` ligada: o
  código trata, o programa de teste tira e devolve a janela, mas com o jogo no Android não foi testado.
- A reserva automática depois de duas aberturas sem imagem nunca foi acionada em teste.
- Sem suporte: consultas de oclusão, texturas 3D, multiamostragem, `glReadPixels` fora de RGBA8.
- Chuva, noite, outras cidades e as telas não visitadas nas sessões não foram vistas.

### Vulkan: como o caminho pelo Mesa funciona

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

NativeActivity em C, sem Java, Android 10 ou mais novo (testado no 14), só ARM64. Nome na tela inicial:
**ETS 2 Demo R**; o ícone é um desenho original (caminhão laranja sem marca), não o ícone do jogo.

**Dois APKs saem do mesmo código.** O grande leva os dados do jogo dentro (seção "Arquivos do jogo"
acima): instalar e abrir; não baixa nada e não lê pasta nenhuma fora da dele. O pequeno (70 MB, o da
seção "Download no celular") não leva dado nenhum e os busca sozinho na primeira abertura, com a
permissão de internet. No pequeno ainda dá para, em vez do download, copiar a pasta da demo para
`Android/data/dev.recomp.ets2/files/game` (esse caminho não foi testado de novo nesta versão).

- Modo MENU: tocar move o ponteiro e clica. Botões Esc, Enter, ABC (teclado desenhado pelo app) e X.
- Modo DIRIGIR: `<` `>` volante, ACEL, FREIO, E motor, P freio de mão, T engate, L faróis,
  1/2 câmeras, M mapa, F pisca-alerta. Teclado físico também funciona.
- Controle Bluetooth/USB: botões, analógicos, gatilhos e direcional chegam ao jogo como um controle
  XInput (`runtime/win32_ext7.c`, escrito nativo; o jogo carrega `xinput1_4.dll`). O app pergunta ao
  Android se há um controle ligado já na partida, para o jogo achar o dispositivo ao abrir o perfil.
  Por padrão o controle também aperta teclas (A = Enter, B/Start = Esc, X = E, Y = espaço, gatilhos =
  W/S), o que serve para quem escolheu "Keyboard" no assistente; `RECOMP_PAD=xinput` em `env.txt`
  deixa só o XInput, `RECOMP_PAD=keys` só as teclas. Sem vibração.
  **O que foi testado:** o caminho jogo ⇄ XInput (sessão 25, estado do controle escrito por um arquivo
  de teste) e botões enviados pela ferramenta `input` do Android. **Não testado:** um controle físico;
  a leitura dos eixos do Android (`AMotionEvent`) nunca recebeu um evento real.
- Logs em `Documents/ETS2/logs/recomp-*.log` (nome com data e hora), criados pelo MediaStore sem
  pedir acesso amplo ao armazenamento. Se o MediaStore falhar, o app usa
  `Android/data/dev.recomp.ets2/files/recomp.log`; `env.txt` continua na pasta privada do app.

O APK é montado no CI em duas etapas: o job `apk` compila e gera o pacote sem dados
(`ci-results/recomp/demo-apk/apk-build.log`); o job `android` junta os dados (`ci/demo_fullapk.sh`,
`demo-android/full-apk.log`), instala, joga a sessão e publica o artefato `ets2-demo-full.apk`: o
próprio `.apk`, **sem `.zip`, sem senha, sem criptografia e sem compressão**, guardado por 7 dias (ele
contém os arquivos do jogo). Para instalar: abrir o link da seção "Download" logado no GitHub; o que
baixa já é o `.apk`. São 5,83 GiB para baixar e mais 5,83 GiB ocupados depois de instalado.

O que falta: validar um APK atualizado no aparelho e medir desempenho; testar outros modelos de GPU
(Xclipse/Adreno/Mali podem pedir outras regras em `vk_pass.c`); ouvir o som e testar um controle físico.

**A parada ao carregar o mapa (sessão 23): causa achada e corrigida.** Toda chamada por ponteiro de
função passa por `rt_find` (`runtime/rt.c`), que guarda as últimas respostas numa tabela de 4.096
posições. Cada posição tinha dois campos, endereço e função, escritos e lidos um de cada vez. Quando
duas threads usavam a mesma posição para funções diferentes no mesmo instante, uma podia ler o
endereço de uma função ao lado do ponteiro da outra, e o jogo executava **outra função** no lugar da
que chamou. Isso só acontece com várias threads chamando ao mesmo tempo (o carregamento do mapa), por
isso era raro. Agora cada posição é um ponteiro só, lido e escrito de uma vez.

- Reprodução: 21 carregamentos seguidos no Linux ARM64 com o código antigo, 1 parada
  (`ci-results/recomp/demo-stress-before/`). No relatório dela, a função que o jogo queria
  (`0x140127c10`) e a que foi executada (`0x14013e650`) caem na mesma posição da tabela (777 de 4.096).
  Na parada da sessão 23 o estado também é o de outra função no lugar da chamada (a função de
  comparação chamada não usa pilha e a que estava rodando tinha 40 bytes de pilha); qual era não dá
  para saber pelo relatório.
- Teste novo `tests/src/t12_icall.c`: 4.096 funções, 4 threads chamando pares que dividem a mesma
  posição. Com o código antigo, centenas a milhares de chamadas erradas em 16 milhões, em 9 de 9
  execuções (x86-64); com o novo, 0.
- Depois da correção (execução `44126527204`): 72 carregamentos seguidos no Linux ARM64, nenhuma parada
  (`ci-results/recomp/demo-stress/summary.txt`). No Android (sessão 27) o app foi aberto 7 vezes sem
  parar; **um** carregamento foi até a cabine e o caminhão andou a 12 km/h com o botão ACEL
  (`demo-shots/27-…`). As outras 6 aberturas foram apagadas pelo próprio roteiro cerca de 80 s depois
  de começar a carregar o mapa, antes do ponto em que a sessão 23 parou: não contam como
  carregamentos completos. A parada era de 1 em 5 no Android e 1 em 21 no Linux, então 72 execuções
  sem parada não provam sozinhas que acabou; a prova é o teste `t12_icall` e a coincidência da posição.
- Ferramentas que ficaram: `stress_shards`/`stress_runs` em `ci/demo_live.conf` repetem a abertura no
  Linux; `android_loop=1` faz a sessão Android continuar depois de uma parada e guardar o relatório em
  `demo-live/stops.txt`, com nomes de função (`ci/demo_symbolize.py`); `ci/demo_crash_*.txt` são
  relatórios de parada que o job `analyze` cruza com o executável (`demo/crashsite-*.txt`).

Os dados do jogo nunca são commitados; eles só existem dentro do artefato `ets2-demo-full.apk`.

## Partes

| pasta | o que é |
|---|---|
| `lifter/` | `lift.py`: lê o PE32+, descobre funções (tabela de unwind, chamadas, endereços tomados, relocações), recupera tabelas de `switch` e gera C. `pe.py`: leitor de PE. `pe_tool.py`: move uma DLL de endereço e zera os bytes de instrução. |
| `runtime/` | `rt.c`/`rt.h`: mapeia a imagem, pilha/TEB/TLS por thread, chamadas indiretas, ordem de memória do x86 (TSO) em ARM. `win32.c`: camada Win32 (kernel32, user32, arquivos). `vk_bridge.c`: `vulkan-1.dll` do programa → Vulkan do aparelho. |
| `tests/` | 12 programas de console × 6 variantes de compilador, e um programa gráfico em Vulkan (`gfx/`). `native_runner.c` executa o código x86 **original** direto na CPU. Mais três testes pequenos: `dll/` (biblioteca recompilada junto com o programa), `audio/` (som) e `pad/` (controle: o programa carrega `xinput1_4.dll`, `xinput1_3.dll` e `xinput9_1_0.dll` e lê o controle com e sem um ligado). |
| `android/` | APK sem Java (NativeActivity em C) que roda o programa de teste recompilado na superfície do app; `android/game/` é o app do ETS2. |
| `diff/` | comparação função por função contra o código de máquina original (`diff_native`, `diff_replay`, `diff_tests.sh`); workflow `recomp-diff`. |
| `data/` | `inno_data.c`: tira os arquivos do jogo do instalador oficial; `http_jni.c`: rede (HTTPS do próprio Android, por JNI). O APK pequeno usa o `http_jni.c` para buscar os dados (`android/game/fetch_files.c`); o extrator não é usado pelo app e ficou com o teste `inno_test.sh`. |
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

### Função por função, bit a bit, contra o código original (`diff/`)

A comparação acima olha o que o programa imprime. Esta olha **cada função**:

1. Num processador x86-64 (`diff_native`), o `.exe` é mapeado e cada função é chamada como o **código de
   máquina original**, a partir de um estado gerado (16 registradores gerais, 16 XMM, uma pilha, seis
   áreas de memória e um bloco de thread em endereços fixos; 4 estilos de estado). O resultado vira um
   registro de resumos.
2. Num processador ARM64 (`diff_replay`), a mesma função **recompilada** é chamada a partir do mesmo
   estado e o resultado é comparado: os 16 registradores gerais, os 16 XMM inteiros (128 bits), todo byte
   das áreas de memória, do bloco de thread e da pilha de quem chamou, e toda página da imagem que a
   função escreveu.

Não entra na comparação: flags aritméticas, registradores x87 e a pilha abaixo do ponto de retorno. O
registro guarda resumos (16 bits por registrador, 64 bits para a memória), então uma diferença num
registrador pode passar sem ser vista com chance de 1 em 65 536. Quando a função original não retorna
daquele estado (ponteiro inválido, chamada ao sistema), só se exige que a recompilada também não retorne.

**Resultado no executável do jogo** (`ci-results/recomp/diff/game/`, execução 44189270241; original num
Xeon 6975P-C, recompilado num Neoverse-N2, gcc 13 `-O1`):

| | chamadas |
|---|---|
| feitas (91 794 funções × 8 estados) | 734 352 |
| comparadas | 734 100 |
| original retornou e o recompilado saiu **igual em todos os bits comparados** | **347 211** |
| original retornou e o recompilado saiu **diferente** | **26** |
| nenhum dos dois retornou | 386 863 |
| só o original parou | 0 |
| fora da conta: tempo esgotado no original (211); instrução sem resposta única entre processadores, como `cpuid`, `rdtsc`, `rcpps`/`rsqrtps` (41) | 252 |

Das 91 790 funções testadas, 53 213 retornaram em pelo menos um estado; **as outras 38 577 nunca
retornaram de um estado gerado, e delas só se sabe que a recompilada também não retorna**. As 26
diferenças estão em 14 funções (`differences-strict.txt`):

- 15 chamadas: a função lê o MXCSR logo depois de calcular. O original vê o bit "inexato" (`0x1FA0`), o
  recompilado vê `0x1F80`: os seis bits de estado do MXCSR não são acompanhados. Pegar esses bits do
  processador hospedeiro foi tentado e é errado (piorou a conta e quebrou o teste `t11_x87`).
- 11 chamadas em 2 funções: variantes AVX/FMA de rotinas matemáticas (`vmulsd`, `vfmadd213sd` ...), que o
  recompilador não traduz. O jogo só entra nelas quando o `cpuid` diz que há AVX, e o runtime diz que não.

Essa comparação roda o C gerado com `-DRT_STRICT_LOADS` (`rt.h`), que faz duas coisas do x86-64 que um
programa correto nunca percebe: toda leitura acontece mesmo que o valor não seja usado, e endereço com
lixo nos bits de cima é recusado. Sem essa opção (`compare-plain.txt`, as mesmas opções de compilação do
jogo) aparecem mais 16 chamadas em que só o original para: o ARM64 ignora o byte de cima de um endereço.
O que foi comparado é o C gerado compilado com gcc para Linux ARM64; o `libets2.so` do APK é o mesmo C
compilado com o clang do NDK, e esse binário não passou por esta comparação. As DLLs do FMOD também não.

**Nos programas de teste** (36 programas, 16 estados por função): 203 419 chamadas iguais e 0 diferentes,
em x86-64 e em ARM64 (`tests-*-strict.txt`); em 4 194 nenhum dos dois retorna.

O que essa comparação achou e foi consertado: `fld` de 80 bits com formato não normal e arredondamento
duplo em denormais; `fprem` com expoentes muito distantes (redução parcial) e, no ARM, o sinal do NaN;
`ldmxcsr` com bits reservados; recursão mútua por salto que estourava a pilha do C com gcc `-O1`.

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

- Bits de estado do MXCSR (inexato, estouro ...) não são acompanhados: quem lê recebe o que gravou.
- x87: só cargas, armazenamentos, pilha, `fprem` e `fxsave`/`fxrstor` (sem aritmética). Sem AVX/FMA (as instruções
  aparecem no relatório como não traduzidas).
- Código gerado em tempo de execução ou auto-modificável não é suportado.
- O compilador C pode eliminar uma leitura cujo valor não é usado e uma gravação do mesmo valor que a memória
  já tem. O conteúdo da memória fica igual; a diferença só apareceria se a página fosse inválida ou
  somente-leitura (o original pararia, o recompilado não). A comparação estrita (`-DRT_STRICT_LOADS`)
  força todas as leituras e gravações; foi ela que achou o caso da gravação em 19/11/2026 (gcc 13,
  240 casos nos programas de teste, conteúdo da memória igual em todos).
- Saltos indiretos que não são tabela de `switch` viram chamada por tabela de funções.
- A camada Win32 pequena cobre o que os programas de teste usam (44 funções + 63 do Vulkan); a
  camada grande (`win32_ext*.c`) cobre 408 das 718 funções que a demo do ETS2 importa (outras 181 são do FMOD recompilado). O resto
  devolve zero e é registrado como `[missing]` quando chamado.
- Nenhum arquivo de jogo é commitado. O executável da demo oficial fica só no runner e no
  cache privado do Actions; daqui saem apenas relatórios em texto.
