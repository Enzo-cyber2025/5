# Cadeia de treino 500B — contador ao vivo

| metrica | valor |
|---|---|
| amostras acumuladas | **67,900,066,686** |
| % da meta (500 bilhoes de amostras = ~1,25 bilhao de km) | **13.58%** |
| km simulados equivalentes | ~169,750,167 km |
| certificado 1 BILHAO de km (400 bi de amostras) | ainda nao — faltam 332,099,933,314 amostras (~830,249,833 km) |
| garantia anti-repeticao | semente da sessao = SEED + acumulado — nenhuma sessao repete dados (impressao digital no metrics.json) |
| sessao media | 2x T4, ~11,5 h, FP32 em fluxo |

Cada janela (seg/qui/sab) colhe a sessao anterior, versiona o checkpoint privado (Kaggle) e empurra a proxima. Automatico.
