# Avião de madeira e plástico — modelo 3D (.obj para FreeCAD)

Modelo 3D em **escala real** de uma aeronave leve em **madeira** e **plástico**,
com **interior** (sem figura de piloto), **mecanismos** e **redundância estrutural**.

## Links diretos (download)

- **OBJ:** https://raw.githubusercontent.com/Enzo-cyber2025/5/main/modelo-aviao/aviao_madeira_plastico.obj
- **Pacote ZIP** (OBJ + MTL + macro + prévias, recomendado): https://raw.githubusercontent.com/Enzo-cyber2025/5/main/modelo-aviao/aviao_madeira_plastico.zip
- **MTL (materiais):** https://raw.githubusercontent.com/Enzo-cyber2025/5/main/modelo-aviao/aviao_madeira_plastico.mtl
- **Macro para FreeCAD:** https://raw.githubusercontent.com/Enzo-cyber2025/5/main/modelo-aviao/importar_no_freecad.FCMacro

> Ao baixar o `.obj`, baixe também o `.mtl` e mantenha os dois na mesma pasta.
> Para baixar tudo de uma vez, use o ZIP.

## Arquivos

| Arquivo | Descrição |
| --- | --- |
| `aviao_madeira_plastico.obj` | Malha 3D: 60 peças separadas (`o ...`) e normais suaves |
| `aviao_madeira_plastico.mtl` | 2 madeiras + 5 plásticos (azul, preto, cinza, vermelho, transparente) |
| `importar_no_freecad.FCMacro` | Importa, aplica cores/transparência e cria grupos Madeira / Plástico |
| `gerar_aviao.py` | Gerador paramétrico, sem dependências externas |
| `renderizar_previa.py` | Renderizador de prévias (aceita `--hide Nome_Objeto`) |
| `previa.png`, `previa_corte.png` | Vista externa e vista cortada (sem a casca da fuselagem) |

## Dimensões e coordenadas (escala real)

- **Comprimento:** 4,00 m (4000 mm) — `X` de -2000 a +2000
- **Envergadura:** 10,00 m (10000 mm) — `Y` de -5000 a +5000
- **Altura:** 1,00 m (1000 mm) — `Z` de -400 a +600
- **Unidade:** milímetros (o formato OBJ não embute unidade; no FreeCAD use mm)
- **Eixos:** `+X` = nariz, `-X` = cauda, `±Y` = asas, `+Z` = cima
- **Total:** 60 objetos, 31.042 vértices, 31.888 faces — todas as malhas são
  fechadas (manifold), com volumes positivos e normais orientados para fora.

## Conteúdo detalhado

**Estrutura externa (madeira)**
- `Fuselagem_Madeira`: casca oca de 20 mm de parede, com boca de cabine recortada
- `Asa_Principal_Madeira`: perfil NACA camberado, diedro, pontas elípticas e
  recorte para os ailerons (corda ~620 mm na raiz, ~320 mm na ponta)
- `Estabilizador_Horizontal_Madeira`, `Estabilizador_Vertical_Madeira`,
  `Aileron_Direito/Esquerdo_Madeira`, `Profundor_Madeira`, `Leme_Madeira`:
  superfícies fixas e móveis separadas

**Exterior (plástico)**
- `Cabine_Plastico` (transparente), `Anel_Motor_Plastico`, `Cone_Nariz_Plastico`,
  `Cubo_Helice_Plastico`, `Helice_Plastico`, `Dobradicas_Controle_Plastico`,
  suportes, pneus, aros e eixos do trem de pouso

**Interior (sem figura de piloto; visível pela cabine transparente)**
- `Piso_Cabine_Madeira`, `Banco_Cabine_Plastico`,
  `Painel_Instrumentos_Plastico`, `Mostradores_Plastico`,
  `Manche_Comando_Plastico`, `Pedais_Leme_Plastico`,
  `Parede_Fogo_Plastico`, `Tanque_Combustivel_Plastico`, `Bateria_Plastico`

**Mecanismos**
- `Bloco_Motor_Plastico` (com 6 aletas e 2 cabeçotes), `Virabrequim_Helice_Plastico`,
  4 servos (`Servo_Aileron_Direita/Esquerda`, `Servo_Profundor`, `Servo_Leme`),
  hastes de comando e pushrods

**Redundância**
- Duas longarinas por semiasa + 10 nervuras furadas por lado
- 8 costelas e 4 longarinas internas na fuselagem
- Tirantes externos em V (2 por lado) e parafusos duplos de fixação da asa
- Trem de pouso principal com montante duplo em V, patim de cauda de reserva,
  pushrods duplicados para profundor e leme, dois servos de aileron e dois
  pinos de retenção da hélice

## Como abrir no FreeCAD

1. **Com cores e grupos (recomendado):** `Macro → Macros...` → selecione
   `importar_no_freecad.FCMacro` → **Executar**. Cria os grupos `Madeira` e
   `Plastico`, aplica as cores e deixa a cabine com 60% de transparência.
2. **Importação direta:** `Arquivo → Importar...` → `aviao_madeira_plastico.obj`.
   Cada peça vira um `Mesh::Feature` independente. Para ver interior,
   mecanismos e redundância, oculte `Fuselagem_Madeira` (como em
   `previa_corte.png`).
3. **Opcional — sólidos:** selecione as malhas e use
   `Malha → Converter malha em forma` para operações booleanas, usinagem ou
   impressão 3D.

## Regenerar / personalizar

```bash
python3 gerar_aviao.py
python3 renderizar_previa.py
python3 renderizar_previa.py previa_corte.png --hide Fuselagem_Madeira
```
