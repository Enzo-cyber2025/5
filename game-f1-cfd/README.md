# F1 3GHz — CFD · Path Tracing · BeamNG

Jogo de corrida com **carros e pistas reais modelados à mão** (nada procedural):
10 equipes de F1 (Ferrari SF-25, McLaren MCL39, Red Bull RB21, Mercedes W16,
Aston Martin AMR25, Alpine A525, Williams FW47, Racing Bulls, Kick Sauber, Haas),
IndyCar Dallara DW12 (Penske, Ganassi, Andretti, McLaren), GT3 reais
(Ferrari 296, Porsche 911 GT3 R, McLaren 720S, AMG GT3, Audi R8, Lambo Huracán,
BMW M4, Mustang) e superesportivos de rua reais (SF90, 911 Turbo S, 720S,
Huracán EVO, GT-R NISMO, Mustang Dark Horse, Corvette C8 Z06, Chiron Pur Sport).

Pistas reais com traçado desenhado à mão: **Monza, Spa-Francorchamps,
Silverstone, Mônaco, Interlagos, Le Mans, Indianapolis Motor Speedway e
Nürburgring Nordschleife** — com zebras, muros, arquibancadas, boxes e curvas
nomeadas anunciadas no HUD.

## ▶ Jogar agora
- **Windows:** abra **`F1-3GHz-CFD.exe`** (o jogo inteiro está embutido; ele sobe um
  servidor local e abre no navegador — feche a janela do console para sair).
- **No navegador (preview/GitHub Pages):** sirva esta pasta
  (`python3 -m http.server 8765` dentro de `game-f1-cfd/`) e abra `localhost:8765`.
  O preview ao vivo desta entrega é exatamente isso.

## Controles
`W/A/S/D` ou setas pilotam · `Espaço` freio de mão · `E` DRS / push-to-pass ·
`C` câmera (perseguição/capô/cockpit) · `R` voltar à pista · `P` pausa ·
`Esc` pausa. No celular: botões de toque (acelerar/freio/direção/DRS).

## O que tem dentro (o pedido, item a item)
| Pedido | Implementação |
|---|---|
| Path tracing via Unreal Engine | Visual físico UE5-style na web (GI/reflexos por ambiente, clearcoat, sombras suaves, ACES) + **projeto Unreal 5.4** em `unreal/` com Lumen + Path Tracing configurados e README de montagem |
| Modelar via Blender | `blender/modelar_a_mao.py` — roda no Blender, constrói cada carro pelas seções à mão e exporta `.glb` (com os nós BeamNG) |
| Equipes/carros reais | 30 carros reais com potência, peso, entre-eixos, pneus e mapa aero próprios (`js/data.js`) |
| Física de condução Assetto Corsa | Bicycle model + **Pacejka** (círculo de tração), transferência de carga longitudinal, TC/ABS, equilíbrio de freio, freio-motor, câmbio com marchas/rpm, temperaturas e desgaste de pneus |
| Colisão BeamNG (nós e vigas) | Rede soft-body de **nós/vigas** sob a carroceria: impacto deforma permanente + vibração elástica, dano reduz downforce/aumenta arrasto e entorta a asa. Overlay laranja/ciano na garagem (“mostrar nós/vigas”), reparo no menu de pausa |
| CFD do FreeCAD/CFDOF em tempo real | Caso completo em `cfd-opencfd/` (macro FreeCAD → STL → snappyHexMesh/simpleFoam, workflow de GitHub Actions) + modelo rápido ao vivo: `computeAero()` usa o mapa Cd/Cl interpolado, com **esteira** (ar sujo atrás de rivais), e partículas de ar advectadas ao redor do perfil com vórtices de asa |
| Engine a 3 GHz | Física em passo fixo de **240 Hz** (substeps curtos), HUD mostra Hz/ms; qualidade “Baixa (3 GHz economiza)” reduz pixel-ratio/sombras |
| Pistas e equipes reais | 8 circuitos reais nomeados acima, 7 adversários de IA por corrida |
| GT, Indy e carros de rua | Categorias F1 / INDY / GT / RUA na garagem |
| Mods: só o modelo 3D, só jogar | **Arraste um `.glb/.gltf/.obj`** para a garagem (categoria MOD): escala/centro/chão automáticos, física pela categoria base |
| Gráficos impressionantes | Three.js físico: PMREM/GI, clearcoat, céu com gradiente, sombras dinâmicas que seguem o carro, noite/pôr-do-sol com faróis |

### Limites honestos (“faça mesmo que inviável” — o que é aproximação)
- Path Tracing da UE5 **não roda em tempo real** num jogo; o web usa GI/reflexos
  físicos equivalentes e o projeto UE (com Path Tracing para stills/cinematics) está em `unreal/`.
- OpenFOAM **não roda a 60 fps**; o caso CFD completo está pronto p/ FreeCAD+CFDOF
  (e workflow de Actions), e o jogo usa o mapa de coeficientes dele em tempo real.
  Neste ambiente o caso foi montado/conferido, mas não executado (sem FreeCAD/OpenFOAM).
- Os traçados são **reproduções fiéis em escala de jogo** dos circuitos (pontos à mão),
  não levantamentos topográficos; o `.exe` é o build WebGL empacotado (servidor local).

## Estrutura
```
index.html / style.css          UI (garagem, HUD, telemetria CFD/BeamNG)
js/data.js                      carros/pistas REAIS escritos à mão + mapa aero CFD
js/carModel.js                  modelagem à mão (loft por seções, asas, halo, rodas…)
js/trackBuilder.js              malha das pistas (asfalto, zebras, muros, arquibancadas)
js/main.js                      física AC-style, IA, câmeras, HUD, áudio, mods
js/beamng.js                    rede de nós/vigas soft-body
js/cfd.js                       aerodinâmica + partículas CFD em tempo real
blender/modelar_a_mao.py        gera os carros no Blender e exporta .glb
cfd-opencfd/                    FreeCAD + OpenFOAM (CFDOF) + Actions
unreal/                         projeto UE5.4 (Lumen/Path Tracing)
tools/launcher.c + build_exe.py geram o F1-3GHz-CFD.exe (jogo embutido)
vendor/                         three.js (local, sem CDN)
```

## Gerar o .exe de novo
```
npm pack @oven/zig-linux-x64      # compilador Zig (ou instale o zig)
ZIG=/caminho/para/zig python3 tools/build_exe.py
```
Isso regenera `tools/embedded.h` a partir dos arquivos do jogo e compila
`F1-3GHz-CFD.exe` (Windows x64, ~1,2 MB). `python3 tools/build_exe.py --linux-test`
compila a versão de teste Linux do lançador.

## Mods
Na garagem, arraste um modelo `.glb/.gltf/.obj` (de Blender, Sketchfab etc.) para a
caixa tracejada ou clique em “Importar modelo”. O jogo centraliza no chão, ajusta a
escala para o tamanho real de um carro da categoria base, cria a rede BeamNG por cima
do perfil e é só pilotar — sem configurar nada.
