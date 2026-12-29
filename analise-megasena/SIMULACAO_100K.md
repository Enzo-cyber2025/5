# 100.000 sorteios simulados — quais 6 dezenas aparecem juntas?

Semente fixa `20261229`, 100.000 combinações de 6 dezenas (1 a 60), **todas diferentes**.
Métrica de "aparecer junto": em quantos sorteios **4 ou mais** dezenas do conjunto saíram na
mesma combinação. A busca varre os 50.063.860 conjuntos possíveis (guloso multipartida +
busca local) e o cálculo é exato por inclusão-exclusão: `N = Q − 4R + 10T`.

## 1. A resposta

```
12 · 17 · 22 · 26 · 30 · 42
```

| Indicador | Valor |
|---|---|
| Sorteios com 4 dessas dezenas | **81** |
| Sorteios com 5 dessas dezenas | 0 |
| Sorteios com as 6 (a combinação exata) | 0 |
| Um conjunto de 6 dezenas ao acaso faria | 43,5 (mediana 43 · p95 55) |

**81 é grande porque é o campeão de 50 milhões de candidatos**, não porque o conjunto seja
especial. É o máximo de uma distribuição cuja média, para um conjunto qualquer, é 43,5.

## 2. As 6 mais frequentes (o outro critério)

| Dezena | Vezes | Desvio |
|---|---|---|
| 30 | 10.277 | +2,77% |
| 55 | 10.200 | +2,00% |
| 10 | 10.182 | +1,82% |
| 21 | 10.168 | +1,68% |
| 39 | 10.145 | +1,45% |
| 57 | 10.130 | +1,30% |

Qui-quadrado = 56,1 com 59 graus de liberdade: perfeitamente comum para sorteio uniforme.
E essas 6 dezenas, **juntas**, só apareceram 4+ vezes na mesma combinação em **35** sorteios —
*menos* que a média de um conjunto aleatório (43,5).

## 3. O mesmo experimento com outras sementes

| Semente | Conjunto "mais junto" | Sorteios com 4+ | Top 6 por frequência |
|---|---|---|---|
| 1 | 23 · 24 · 44 · 46 · 54 · 58 | 81 | 36 · 28 · 07 · 48 · 11 · 33 |
| 7 | 08 · 22 · 33 · 35 · 41 · 54 | 82 | 54 · 22 · 41 · 50 · 12 · 46 |
| 42 | 17 · 18 · 29 · 37 · 52 · 60 | 80 | 07 · 33 · 28 · 41 · 20 · 45 |
| 1996 | 12 · 14 · 28 · 36 · 39 · 53 | 84 | 07 · 15 · 38 · 49 · 12 · 55 |
| 3099 | 16 · 18 · 21 · 23 · 25 · 47 | 81 | 47 · 13 · 37 · 24 · 27 · 08 |

Nenhuma dezena se repete em todos os conjuntos. **Calibração:** em 20 experimentos completos
independentes, o melhor resultado foi **82,6 ± 2,1** (mínimo 79, máximo 87). O nosso 81 está
na média — exatamente o que o azar produz.

## 4. Validação do simulador

Em 100.000 sorteios **independentes** (repetição permitida), a previsão do "paradoxo dos
aniversários" é C(100.000, 2) ÷ 50.063.860 = **99,9** combinações repetidas. Obtivemos
**100** (99.900 combinações distintas, cada repetida no máximo 2 vezes). O simulador se
comporta como a loteria real.

## 5. A mesma conta nos 3.099 concursos reais

```
20 · 31 · 34 · 37 · 38 · 45
```

| Indicador | Valor |
|---|---|
| Concursos com 4 dessas dezenas | 11 |
| Esperado para um conjunto qualquer | 1,35 |
| Máximo por azar em 3.099 sorteios (20 simulações) | **11,4 ± 0,7** (10 a 13) |

Quem jogasse essas 6 dezenas em todos os concursos teria feito 11 quadras — mas o "campeão"
de qualquer histórico do mesmo tamanho faz de 10 a 13. Está na média do azar.

## 6. Conclusão

Há três respostas diferentes para "os números que mais aparecem", e **nenhuma delas melhora
a chance de ganhar**:

| Pergunta | Simulação (100 mil) | História real (3.099) |
|---|---|---|
| Que 6 aparecem mais **juntas**? | 12 · 17 · 22 · 26 · 30 · 42 | 20 · 31 · 34 · 37 · 38 · 45 |
| Que 6 são as mais **frequentes**? | 30 · 55 · 10 · 21 · 39 · 57 | 10 · 53 · 05 · 37 · 27 · 33 |

A chance segue 1 em 50.063.860 por aposta, com qualquer combinação.

## Reprodutibilidade

```bash
cd analise-megasena
python3 simulacao.py        # ~1 min: gera resultados/simulacao_100k.json
python3 gerar_html_sim.py   # gera simulacao_100k.html
```

Detalhes no relatório visual: [`simulacao_100k.html`](simulacao_100k.html).
Material analítico e educacional; não é recomendação de aposta.
