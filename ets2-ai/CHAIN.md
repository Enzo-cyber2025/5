# Cadeia de treino 500B — contador ao vivo

| metrica | valor |
|---|---|
| amostras acumuladas | **73,009,207,703** |
| % da meta (500 bilhoes de amostras = ~1,25 bilhao de km) | **14.60%** |
| km simulados equivalentes | ~182,523,019 km |
| certificado 1 BILHAO de km (400 bi de amostras) | ainda nao — faltam 326,990,792,297 amostras (~817,476,981 km) |
| garantia anti-repeticao | semente da sessao = SEED + acumulado — nenhuma sessao repete dados (impressao digital no metrics.json) |
| sessao media | 2x T4, ~11,5 h, FP32 em fluxo |

Cada janela (seg/qui/sab) colhe a sessao anterior, versiona o checkpoint privado (Kaggle) e empurra a proxima. Automatico.
