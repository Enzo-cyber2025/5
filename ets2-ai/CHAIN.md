# Cadeia de treino 500B — contador ao vivo

| metrica | valor |
|---|---|
| amostras acumuladas | **67,158,124,943** |
| % da meta (500 bilhoes de amostras = ~1,25 bilhao de km) | **13.43%** |
| km simulados equivalentes | ~167,895,312 km |
| certificado 1 BILHAO de km (400 bi de amostras) | ainda nao — faltam 332,841,875,057 amostras (~832,104,688 km) |
| garantia anti-repeticao | semente da sessao = SEED + acumulado — nenhuma sessao repete dados (impressao digital no metrics.json) |
| sessao media | 2x T4, ~11,5 h, FP32 em fluxo |

Cada janela (seg/qui/sab) colhe a sessao anterior, versiona o checkpoint privado (Kaggle) e empurra a proxima. Automatico.
