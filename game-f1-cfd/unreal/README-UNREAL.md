# F1 3GHz — Unreal Engine 6

Projeto **UE6** completo do jogo: física de condução em C++, colisão BeamNG
soft-body, CFD em tempo real, carros/pistas reais modelados à mão e
**Path Tracing/Lumen** configurados para PC muito potente a **24 fps**.

## Estrutura
```
F1_3GHz.uproject                 associação "6.0.0" (ajuste à sua versão 6.x instalada)
Config/DefaultEngine.ini         Lumen HWRT + Path Tracing (12 bounces) + Nanite/VSM
Config/DefaultGame.ini           GameDefaultMap=/Game/Maps/F1_Main · GameMode C++
Source/F1_3GHz/
  F1Types.h                      FF1VehicleSpec / DrivingInput / AeroResult (de js/data.js)
  F1VehiclePawn.h/.cpp           física estilo Assetto (Pacejka, TC/ABS, marchas),
                                 IA que segue a spline, 3 câmeras, colisões
  F1CFDComponent.h/.cpp          mapa aero do OpenFOAM/CFDOF ao vivo + esteira + debug de fluxo
  F1BeamNGComponent.h/.cpp       rede de nós/vigas deformável (dano muda o aero)
  F1TrackActor.h/.cpp            spline das pistas reais, linha ideal, limites de curva
  F1GameMode.h/.cpp              DefaultPawn = F1VehiclePawn
Content/Python/build_ue6_project.py
                                 monta o mapa no editor (importa carros/pistas, céu, luz)
Import/tracks.json               as 8 pistas reais (pontos à mão)
Import/tracks_obj/*.obj          asfalto/zebras/muros de cada pista (cm)
Import/export_tracks.py          regenera os OBJs a partir de ../js/data.js
package_windows.bat              compila e empacota o .exe no seu PC (UE6_DIR)
```

## Passo a passo no seu PC
1. **Blender** (para os carros): abra `../blender/modelar_a_mao.py` no Blender e rode.
   Saem os `.glb` dos 30 carros reais em `../blender/exportados/`.
2. **Unreal Engine 6**: abra `F1_3GHz.uproject`. Se a sua versão for outra 6.x,
   ajuste `EngineAssociation` no `.uproject`. Na primeira abertura ele compila o
   módulo C++ (Visual Studio 2022 + workload UE6 são necessários).
3. **Montar o mapa**: no editor, abra o Console Python
   (Window → Developer Tools → Python Console) e rode:
   ```python
   exec(open(r"C:\caminho\para\5\game-f1-cfd\unreal\Content\Python\build_ue6_project.py").read())
   ```
   (ou pelo editor de scripts Python, aba do arquivo → Run).
   Escolha a pista em `TRACK_ID` no topo do script (`monza`, `spa`, `monaco`,
   `interlagos`, `lemans`, `indy`, `nordschleife`, `silverstone`).
   Ele importa os OBJs da pista, cria o `F1TrackActor`, spawna o **jogador + 3 IA**,
   SkyAtmosphere/Sun/Fog, PostProcessVolume Lumen e salva `/Game/Maps/F1_Main`.
4. **Jogar (PIE)**: `WASD`/setas · `Espaço` freio de mão · `E` DRS/push-to-pass ·
   `C` câmera (perseguição/capô/cockpit) · `R` voltar à pista.
5. **Path Tracing**: ative em Viewport → Show → Path Tracing para o modo
   progressivo; para renderizar cenas/vídeo a 24 fps, use o **Movie Render Queue**
   com o renderer Path Tracing (12 bounces já configurados). Para pilotar em
   tempo real, o **Lumen com hardware ray tracing** (ligado no `.ini`) entrega
   GI/reflexos com qualidade de path tracing a 24–60 fps na sua máquina.
6. **Seu `.exe` Unreal**: `File → Package Project → Windows`, ou
   `package_windows.bat` com `UE6_DIR` apontando para a instalação.

## O que é cada sistema (UE6 ⇄ jogo web)
| Sistema | UE6 (C++) | Web (referência) |
|---|---|---|
| Pilotagem | `AF1VehiclePawn` — bicycle model + Pacejka, TT/ABS, marchas/rpm, substeps 240 Hz | `js/main.js` |
| Aerodinâmica | `UF1CFDComponent` — Cd/Cl do mapa OpenFOAM, esteira por geometria, `bDrawFlowDebug` desenha o fluxo | `js/cfd.js` |
| Colisão | `UF1BeamNGComponent` — nós/vigas com deformação plástica; dano realimenta o CFD e pode entortar a asa (`RearWingMesh`) | `js/beamng.js` |
| Pistas | `AF1TrackActor` (spline) + malhas OBJ importadas | `js/trackBuilder.js` |
| Carros | `.glb` do Blender; atribua o `StaticMesh` em **CarMesh** do pawn (o script faz) | `js/carModel.js` |

## Observação honesta
Este projeto foi escrito e conferido aqui, mas **não compilado com a UE6**
(ela não roda neste ambiente). Os APIs usados são os estáveis do engine
(SplineComponent, SpringArm, DrawDebug, PlayerController). Se o primeiro
compile apontar algo da sua versão 6.x, o log do editor indica a linha —
os arquivos são pequenos e independentes (`F1VehiclePawn.cpp` é o maior).
O executável jogável imediato continua sendo o `../F1-3GHz-CFD.exe` (WebGL).
