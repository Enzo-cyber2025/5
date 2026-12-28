# F1 3GHz — Unreal Engine 5 (Path Tracing)

Este é o projeto Unreal correspondente ao jogo. O que está pronto aqui:

- `F1_3GHz.uproject` — projeto UE 5.4 com ChaosVehiclesPlugin (física veicular),
  EnhancedInput e GeometryScripting.
- `Config/DefaultEngine.ini` — Lumen (GI/reflexos em tempo real) + **Path Tracing**
  configurado (bounces, samples, ray-traced sombras/reflexos/GI), sombras virtuais.

## Como montar (30 min)
1. Rode `../blender/modelar_a_mao.py` no Blender → gera um `.glb` por carro real
   (10 F1, Indy DW12, GT3, rua) com a rede de nós BeamNG numa coleção separada.
2. Abra `F1_3GHz.uproject`, crie o mapa e importe os `.glb`
   (escala: 1 unidade Unreal = 1 cm; marque "Import Materials/Textures").
   Frente do carro = coordenada do perfil em `js/data.js` (já conferida no script).
3. Pistas: use os pontos à mão de `js/data.js` (`TRACKS`) como splines
   (SplineMesh/extrusão) — os mesmos pontos que o jogo web usa.
4. Veículo: ChaosWheeledVehicleMovement + curvas de pneu do `js/main.js`
   (referência de Pacejka), ou o seu próprio pawn lendo o mapa aero do CFDOF.
   Colisão soft-body: rode a rede de nós/vigas de `js/beamng.js` como
   Physics Constraint Actors, ou use deformação esquelética por dano.
5. Path Tracing é um modo de renderização para stills/cinematics
   (View → Path Tracing); para jogar, use Lumen (já ligado no .ini).

## Por que o executável entregue não é UE?
O pedido foi "faça mesmo que inviável". Path Tracing em tempo real de um jogo
completo Unreal 5 não pode ser compilado neste ambiente, e um `.uproject` sozinho
não é jogável. Por isso o **`.exe` entregue (`F1-3GHz-CFD.exe`) é o build jogável**
(WebGL com o visual físico/GI equivalente) e este projeto é a base para portar —
os modelos Blender, as pistas e os mapas CFD são os mesmos nos dois lados.
