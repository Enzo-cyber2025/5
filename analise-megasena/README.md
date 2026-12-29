# Análise da Mega-Sena — 3.099 sorteios

Análise estatística completa do histórico da Mega-Sena, do concurso 1 (11/03/1996) ao
3.099 (15/12/2026), com foco na pergunta: **quais números e combinações mais apareceram —
e o que isso significa de verdade?**

## Comece por aqui

- **[simulacao_100k.html](simulacao_100k.html)** — 100.000 sorteios simulados: as 6 dezenas
  que mais aparecem **juntas** (com calibração contra o azar)
- **[relatorio.html](relatorio.html)** — análise dos 3.099 concursos reais, relatório visual
- **[RELATORIO.md](RELATORIO.md)** — a mesma análise em texto, com todas as tabelas
- **[resultados/](resultados/)** — CSVs e `resumo.json` com os números brutos

## Resposta em uma linha

A combinação das seis dezenas mais sorteadas é **05 · 10 · 27 · 33 · 37 · 53** (11,06% de todas
as bolas). Ela nunca saiu junta em 3.099 concursos e, jogada em todos eles, teria dado no
máximo 3 acertos — como qualquer combinação aleatória. As combinações mais repetidas (pares
05-27 e 36-53, 43 vezes) estão **abaixo** da média que o azar produz (45,2 vezes).

## Estrutura

| Caminho | O que é |
|---|---|
| `dados/sorteios-megasena.csv` | 3.099 concursos: número, data, dezenas, ganhadores |
| `analise.py` | roda toda a análise e grava `resultados/resumo.json` |
| `gerar_html.py` | monta o `relatorio.html` a partir do `resumo.json` |
| `simulacao.py` | 100.000 sorteios simulados + busca das dezenas que mais aparecem juntas |
| `gerar_html_sim.py` | monta o `simulacao_100k.html` |
| `SIMULACAO_100K.md` | resumo em texto da simulação |
| `resultados/simulacao_100k.json` | resultados da simulação, calibração e comparação com o real |
| `resultados/frequencia_dezenas.csv` | frequência, %, z, p-valor, atraso atual, maior atraso |
| `resultados/top_{2,3,4,5}_dezenas_juntas.csv` | combinações mais repetidas por tamanho |
| `resultados/resumo.json` | todos os resultados, incluindo Monte Carlo e backtest |

## Como reproduzir

Sem dependências externas (apenas a biblioteca padrão do Python 3):

```bash
cd analise-megasena
python3 analise.py       # ~3 minutos (7.000 simulações Monte Carlo)
python3 gerar_html.py
python3 simulacao.py     # ~1 minuto (100.000 sorteios + 40 experimentos de calibração)
python3 gerar_html_sim.py
```

## Fonte e validação

Histórico oficial da Caixa compilado pelo projeto *Mundo das Loterias*
([`eduardoapr/sorteios-loterias-caixa`](https://github.com/eduardoapr/sorteios-loterias-caixa),
retrato de 2026-12-28, CC BY 4.0). Os 3.090 concursos em comum foram conferidos contra a base
do projeto [`senalytics`](https://github.com/cristianmacedo/senalytics): **zero divergências**
de data ou dezenas.

## Aviso

Material analítico e educacional. Não é recomendação de aposta. Cada sorteio é independente e
toda combinação tem a mesma probabilidade (1 em 50.063.860). Jogos de azar envolvem risco de
perda financeira.
