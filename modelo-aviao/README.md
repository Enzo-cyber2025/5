# Avião de madeira e plástico — modelo 3D (.obj para FreeCAD)

Modelo 3D completo de um avião de brinquedo em **madeira** e **plástico**, com
**interior**, **mecanismos** e **redundância estrutural**.

## Links diretos (download)

- **OBJ:** https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/06ce509b-5/modelo-aviao/aviao_madeira_plastico.obj
- **MTL (materiais):** https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/06ce509b-5/modelo-aviao/aviao_madeira_plastico.mtl
- **Pacote ZIP (OBJ + MTL + macro + prévias):** https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/06ce509b-5/modelo-aviao/aviao_madeira_plastico.zip
- **Macro para FreeCAD:** https://raw.githubusercontent.com/Enzo-cyber2025/5/arena/06ce509b-5/modelo-aviao/importar_no_freecad.FCMacro

> Ao baixar o `.obj`, baixe também o `.mtl` e mantenha os dois na mesma pasta.

## Arquivos

| Arquivo | Descrição |
| --- | --- |
| `aviao_madeira_plastico.obj` | Malha 3D: 61 peças separadas (`o ...`) e normais suaves |
| `aviao_madeira_plastico.mtl` | 2 madeiras + 5 plásticos (azul, preto, cinza, vermelho, transparente) |
| `importar_no_freecad.FCMacro` | Importa, aplica cores/transparência e cria grupos Madeira / Plástico |
| `gerar_aviao.py` | Gerador paramétrico, sem dependências externas |
| `renderizar_previa.py` | Renderizador de prévias (aceita `--hide Nome_Objeto`) |
| `previa.png`, `previa_corte.png` | Vista externa e vista cortada (sem a casca da fuselagem) |

## Dimensões e coordenadas

- **Unidade:** milímetros (formato OBJ não embute unidade; no FreeCAD use mm).
- **Eixos:** `+X` = nariz, `-X` = cauda, `±Y` = envergadura, `+Z` = cima.
- **Comprimento:** 264 mm | **Envergadura:** 292 mm | **Altura:** 109,4 mm
- **Total:** 61 objetos, 19.532 vértices, 20.396 faces — todas as malhas são
  fechadas (manifold), com volumes positivos e normais orientados para fora.

## Conteúdo detalhado

**Estrutura externa (madeira)**
- `Fuselagem_Madeira`: casca oca com espessura de parede e boca de cabine recortada
- `Asa_Principal_Madeira`: perfil NACA camberado, diedro, pontas arredondadas e
  recorte para os ailerons
- `Estabilizador_Horizontal_Madeira`, `Estabilizador_Vertical_Madeira`,
  `Aileron_Direito/Esquerdo_Madeira`, `Profundor_Madeira`, `Leme_Madeira`:
  superfícies fixas e móveis separadas

**Exterior (plástico)**
- `Cabine_Plastico` (transparente), `Anel_Motor_Plastico`, `Cone_Nariz_Plastico`,
  `Cubo_Helice_Plastico`, `Helice_Plastico`, `Dobradicas_Controle_Plastico`,
  suportes, pneus, aros e eixos do trem de pouso

**Interior (visível pela cabine transparente)**
- `Piso_Cabine_Madeira`, `Banco_Cabine_Plastico`, `Piloto_Cabine_Plastico`,
  `Painel_Instrumentos_Plastico`, `Mostradores_Plastico`,
  `Manche_Comando_Plastico`, `Pedais_Leme_Plastico`,
  `Parede_Fogo_Plastico`, `Tanque_Combustivel_Plastico`, `Bateria_Plastico`

**Mecanismos**
- `Bloco_Motor_Plastico` (com aletas e cabeçotes), `Virabrequim_Helice_Plastico`,
  4 servos (`Servo_Aileron_Direita/Esquerda`, `Servo_Profundor`, `Servo_Leme`),
  hastes de comando e `Haste_Aileron_Direita/Esquerda`

**Redundância**
- Duas longarinas por semiasa (`Longarinas_Asa_*_Madeira`) + 6 nervuras com
  furo de alivio por lado (`Nervuras_Asa_*_Madeira`)
- 6 costelas e 4 longarinas internas na fuselagem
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
