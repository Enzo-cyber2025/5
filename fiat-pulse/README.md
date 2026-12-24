# Fiat Pulse para BeamNG.drive

Mod de veículo no formato do jogo (`vehicles/fiat_pulse/...` dentro do zip).

**Download:** `fiat_pulse.zip` (nesta pasta).

## Como instalar

1. Baixe o zip **sem descompactar**.
2. Coloque em `Documents/BeamNG.drive/0.3x/mods/` (ou arraste na janela do jogo).
3. No jogo: `Veículos` → **Fiat Pulse**.

## O que é este carro

A física vem do **Template Car Generator oficial** do BeamNG (o gerador que a
própria BeamNG distribui dentro do BeamNGpy, licença MIT). Ele monta um carro
completo: nós, vigas, triângulos de colisão, suspensão, rodas, direção,
câmbio, diferencial e motor. Em cima dessa base foram ajustados:

| Item | Valor |
| --- | --- |
| Comprimento / largura / altura | 4,10 / 1,78 / 1,63 m |
| Entre-eixos | 2,53 m |
| Bitola | 1,49 m (frente) / 1,48 m (trás) |
| Peso (soma dos nós) | ~1.150 kg |
| Suspensão | MacPherson na frente, eixo de torção atrás |
| Motor | 1.0 turbo flex: 200 Nm de 1750 a 3500 rpm, 130 cv a 5750 rpm, corte em 6500 |
| Câmbio | 5 marchas (o template não tem CVT; o real turbo é CVT) |
| Tração | dianteira (diferencial aberto) |
| Cores | Vermelho Montecarlo, Branco Banchisa, Prata Bossa Nova, Cinza Sao Paulo, Preto Vulcano, Azul Amalfi |

## O que NÃO é

A **carroceria é a genérica do template** (monovolume/station low-poly), só
esticada para as medidas do Pulse. Não é o desenho do Fiat Pulse: não existe
malha 3D livre do carro para importar, e as malhas que existem em sites de
modelos têm licença que não permite redistribuir.

## Como regenerar

```sh
PYTHONDONTWRITEBYTECODE=1 python3 montar.py
```

`base/` é a saída crua do gerador oficial (não editar à mão); `montar.py`
aplica motor, câmbio, cores, nome e empacota `fiat_pulse.zip`. `mod/` é o
resultado descompactado, igual ao conteúdo do zip.

Licença do template: ver `LICENSE-beamngpy.txt` (MIT, BeamNG GmbH).
