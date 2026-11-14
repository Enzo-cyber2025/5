# Euro Truck Simulator 2 → Android: o que foi feito e por que não há APK

## O que foi executado

| Etapa | Resultado |
|---|---|
| Acesso ao Hugging Face via GitHub Actions com o secret `HF_TOKEN` | OK |
| Download de `Euro Truck Simulator 2 Opti.zip` do dataset privado `sla1` | OK — 3.431.024.350 bytes em 69 s |
| Inventário do zip | OK — 101 arquivos, 3,3 GiB descompactados |
| REA (Reverse Engineer Anything) 6.9.0, inspeções estáticas de PE | OK — 12 binários, 8 inspeções cada |

Execução: run `43644117184` do workflow `ETS2 port`. Como este repositório é
público, o zip e tudo o que foi extraído dele ficaram apenas no disco temporário
do runner. O branch recebeu somente metadados (nomes, tamanhos, cabeçalhos, nomes
de APIs importadas, contagens), em `ci-results/ets2-port/inspect/`.

## O que o REA encontrou

Executável principal `gamedata/bin/win_x64/eurotrucks2.exe`:

- Versão 1.28.0.9, descrição "Euro Truck Simulator 2 - Steam", compilado em 2017-08-04.
- PE32+ x86-64, 20,2 MB; **14,2 MB de código x86-64** na seção `.text`.
- 603 funções importadas de 16 DLLs do Windows: `USER32` (202), `KERNEL32` (183),
  `GDI32` (95), `WS2_32` (23), `COMCTL32` (21), `OLE32` (17), entre outras.
- Nenhuma importação estática de `d3d9`/`opengl32`: os renderizadores são carregados
  em tempo de execução (o pacote traz `troubleshoot_dx9.cmd` e `troubleshoot_gl.cmd`).
- Não há binário Linux nem macOS no arquivo — só Windows x64 e x86.

### O arquivo é uma cópia com a proteção da Steam contornada

- `eurotrucks2.exe` tem a seção executável `.bind` e importa 10 funções de `steam_api64.dll`.
- O `steam_api64.dll` incluído importa de `eurotrucks64.dll`, o que o DLL original da Valve não faz.
- `eurotrucks64.dll` / `eurotrucks.dll` se identificam nos próprios metadados como
  **"Steam emulator for Euro Truck Simulator 2"** e exportam `SteamAPI_InitSafe`,
  `SteamClient` etc.
- DLCs pagas estão incluídas (`dlc_east`, `dlc_north`, `dlc_fr`, pacotes de pintura),
  junto com lançadores `.bat` de um repack redistribuído.

## Por que nenhum APK foi gerado

1. **O arquivo é uma cópia pirata.** Um APK feito a partir dele só funcionaria porque
   o emulador de Steam continua contornando a verificação de propriedade. Empacotar
   isso para Android seria produzir uma nova distribuição do jogo crackeado, e este
   repositório é público. Isso não foi feito — nem com os dados do jogo embutidos,
   nem como lançador pré-configurado para esta cópia.

2. **Independentemente disso, o "port nativo" pedido não existe como operação automática.**
   O REA é uma ferramenta de análise: ele dá a um agente acesso a desmontadores e
   descompiladores e devolve evidências. Ele não gera um port. Transformar 14,2 MB de
   código x86-64 de um motor fechado, escrito contra Win32 e Direct3D 9/OpenGL, em
   código ARM64 nativo para Android é reescrever o motor.

## Caminho legítimo para jogar no Android

- Comprar o jogo na Steam (entra em promoção com frequência).
- Rodar a cópia comprada no Android por uma camada de compatibilidade já existente
  (Wine + Box64): **Winlator** ou **GameNative** (este faz login na sua própria conta
  Steam e baixa o jogo). Não é port nativo, o desempenho depende do aparelho, e não
  requer nenhum APK gerado aqui.
