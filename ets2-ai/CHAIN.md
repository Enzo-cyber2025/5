# Cadeia de treino 500B — contador ao vivo

| metrica | valor |
|---|---|
| amostras acumuladas | **62,060,911,841** |
| % da meta (500 bilhoes de amostras = ~1,25 bilhao de km) | **12.41%** |
| km simulados equivalentes | ~155,152,280 km |
| certificado 1 BILHAO de km (400 bi de amostras) | ainda nao — faltam 337,939,088,159 amostras (~844,847,720 km) |
| garantia anti-repeticao | semente da sessao = SEED + acumulado — nenhuma sessao repete dados (impressao digital no metrics.json) |
| sessao media | 2x T4, ~11,5 h, FP32 em fluxo |

Cada janela (seg/qui/sab) colhe a sessao anterior, versiona o checkpoint privado (Kaggle) e empurra a proxima. Automatico.
