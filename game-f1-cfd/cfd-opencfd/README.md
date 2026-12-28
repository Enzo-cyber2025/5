# CFD — FreeCAD (CFDOF) → OpenFOAM → jogo (tempo real)

O pedido era: *extrair do FreeCAD via Actions/CFDOF e calcular o ar em tempo real*.
Isto está montado em duas camadas:

## 1) Offline (a fonte da verdade)
1. **FreeCAD**: rode [`freecad/macro_cfdof.py`](freecad/macro_cfdof.py)
   (`freecadcmd macro_cfdof.py`, variável `CAR_NAME` para trocar o carro).
   Ele lê o perfil **à mão** de `../js/data.js`, faz o loft do sólido e grava
   `case/constant/triSurface/car.stl` + `case/car-info.json`.
2. **CFDOF** (workbench do FreeCAD): abra o case em `case/`, configure
   inlet 55 m/s, `car` = wall, rode **snappyHexMesh** e **simpleFoam** (kΩSST).
   Os dicionários já vêm prontos em `case/system/` e `case/0/`.
3. **Pós-processamento**: `forceCoeffs` (patch `car`) → Cd/Cl por ângulo de asa.
4. Cole os coeficientes em `AERO_MAPS` (`../js/data.js`) — o jogo interpola o mapa.

## 2) GitHub Actions (extração automática)
[`github-actions/cfdof.yml`](github-actions/cfdof.yml) é um workflow
`workflow_dispatch`: instala FreeCAD/OpenFOAM, roda a macro, gera a malha,
roda o solver e publica o relatório de coeficientes como artefato.
Para usar: copie-o para `.github/workflows/cfdof.yml` do repositório e dispare
manualmente com o nome do carro. (Não roda sozinho para não gastar minutos de CI.)

## 3) Tempo real no jogo
O OpenFOAM **não** roda dentro do jogo (seria inviável a 60 fps). O que roda ao
vivo é o modelo rápido alimentado pelo mapa do CFDOF:
- `js/cfd.js · computeAero()` — arrasto e downforce por eixo a cada passo de física,
  com efeito de **esteira** (ar sujo atrás de um rival reduz o downforce) e dano.
- `js/cfd.js · CFDParticles` — campo de partículas advectado ao redor do perfil
  (acelera no topo = sucção, desacelera na esteira, vórtices da asa traseira).
- HUD direito mostra downforce (kg), arrasto (N), Cd efetivo e % de ar limpo.

> Honesto: neste ambiente (sem FreeCAD/OpenFOAM instalados) o caso foi montado e
> conferido, mas **não executado** — os `AERO_MAPS` atuais são valores de entrada
> plausíveis por categoria, prontos para serem substituídos pela saída do solver.
