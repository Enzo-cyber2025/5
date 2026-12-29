# Mega-Sena — análise de todos os 3.099 sorteios

**Período:** concurso 1 (11/03/1996) ao concurso 3.099 (15/12/2026) · **18.594 dezenas sorteadas**

Resposta curta: **a “combinação dos números que mais aparecem” é 05 · 10 · 27 · 33 · 37 · 53.**
Ela reúne 11,06% de todas as bolas já sorteadas, mas **nunca saiu junta** em 3.099 concursos —
e, jogada em todos eles, teria dado no máximo 3 acertos, exatamente como qualquer combinação
aleatória. Detalhe na seção 3.

---

## 1. Ranking de frequência das 60 dezenas

Cada dezena deveria sair **309,9 vezes** (18.594 ÷ 60); um desvio-padrão vale ±16,7.

| # | Dezena | Vezes | % do total | z | Atraso atual |
|---|--------|-------|------------|---|--------------|
| 1 | **10** | 365 | 1,96% | +3,30 | 9 |
| 2 | **53** | 352 | 1,89% | +2,52 | 3 |
| 3 | **05** | 337 | 1,81% | +1,62 | 20 |
| 4 | **37** | 336 | 1,81% | +1,56 | 2 |
| 5 | **27** | 334 | 1,80% | +1,44 | 9 |
| 6 | **33** | 333 | 1,79% | +1,38 | 0 |
| 7 | 30 | 332 | 1,79% | +1,32 | 0 |
| 8 | 17 | 331 | 1,78% | +1,26 | 5 |
| 9 | 38 | 331 | 1,78% | +1,26 | 13 |
| 10 | 43 | 329 | 1,77% | +1,14 | 0 |
| … | … | … | … | … | … |
| 56 | 03 | 285 | 1,53% | −1,49 | 7 |
| 57 | 22 | 281 | 1,51% | −1,73 | 5 |
| 58 | 15 | 276 | 1,48% | −2,03 | 39 |
| 59 | 55 | 265 | 1,43% | −2,69 | 24 |
| 60 | **26** | 250 | 1,34% | −3,59 | 52 |

Tabela completa (60 linhas, com p-valor, maior atraso e intervalo médio):
`resultados/frequencia_dezenas.csv`.

**A leitura correta:** a dezena 10 tem z = +3,30 e a 26, z = −3,59. São 60 dezenas testadas
simultaneamente — depois de corrigir por múltiplas comparações, nenhuma é anômala. Além disso,
as líderes de cada bloco de 500 sorteios foram **23, 08, 02, 10, 11, 10**: o topo troca de dono.
E a correlação entre as frequências da 1ª e da 2ª metade do histórico é **0,083** (erro-padrão
0,13) — ou seja, **zero**. Quem foi quente numa época não continua quente na seguinte.

## 2. A “combinação” que mais aparece

Tomando as 6 dezenas mais frequentes de todo o histórico:

```
05 · 10 · 27 · 33 · 37 · 53
```

| Indicador | Valor |
|---|---|
| Soma das frequências das 6 | 2.057 de 18.594 (11,06%; esperado 10%) |
| Vezes que as 6 saíram juntas | **0** em 3.099 concursos |
| Vezes que 5 saíram juntas | 0 |
| Vezes que 4 saíram juntas | 0 |
| Vezes que 3 saíram juntas | 52 |
| Acertos por sorteio se fosse jogada sempre | 0,664 (o azar entrega 0,600) |
| Chance de sair em qualquer sorteio | 1 em 50.063.860 |

Distribuição real dos acertos dessa combinação em todos os concursos: 1.486 sorteios com
0 acerto, 1.221 com 1, 340 com 2 e 52 com 3. **Nunca chegou a 4.**

## 3. “Qual combinação de 6 dezenas mais se repetiu?”

**Nenhuma.** As 3.099 combinações sorteadas são todas diferentes — 3.099 combinações distintas
em 50.063.860 possíveis. O que se repete são pedaços da combinação:

| Tamanho | Combinações possíveis | Vistas | Máximo | Empatadas no máximo | Esperado por combinação | As campeãs |
|---|---|---|---|---|---|---|
| Pares | 1.770 | 1.770 | **43×** | 2 | 26,26 | 05-27, 36-53 (43), 04-52, 38-53, 23-53 (42) |
| Ternos | 34.220 | 28.532 | **8×** | 14 | 1,81 | 04-17-52, 04-27-52, 04-28-30, 04-36-53, 04-52-56, 05-24-25, 06-11-40, 08-11-39, 09-41-49, 10-32-49, 24-25-42, 29-32-38, 29-38-50, 36-53-55 |
| Quadras | 487.635 | 44.268 | **4×** | 5 | 0,095 | 02-13-41-53, 04-18-21-38, 08-09-25-41, 30-38-46-59, 36-53-55-60 |
| Quinas | 5.461.512 | 18.568 | **2×** | 26 | 0,0034 | 26 quinas empatadas (ex.: 14-23-24-26-51) |

Todas as listas em `resultados/top_*_dezenas_juntas.csv`.

### O teste que separa padrão de coincidência

Simulação de 4.000 históricos falsos de 3.099 sorteios (sorteio uniforme):

| Estatística | Observado | Média por azar | Percentil 95 | p-valor |
|---|---|---|---|---|
| Par mais repetido | 43× | 45,23× | 49× | 0,938 |
| Terno mais repetido | 8× | 9,61× | 11× | 1,000 |
| Quadra mais repetida | 4× | 3,81× | 4× | 0,785 |

O par campeão da história (43×) é **menos** repetido do que a média do azar (45,2×).
Não existe excesso de repetição em nenhum nível.

## 4. Padrões estruturais (todos dentro do esperado)

| Indicador | Observado | Esperado |
|---|---|---|
| Soma média das 6 dezenas | 183,1 | 183,0 |
| Soma mediana | 184 | 50% dos sorteios entre 155 e 211 |
| Amplitude média (maior − menor) | 43,6 | mínima 9, máxima 59 |
| Sorteios com algum par consecutivo | 42,01% (1.302) | ~42% |
| Média de dezenas pares | 3,02 | 3,00 |
| Média de dezenas ≤ 31 | 3,07 | 3,10 |
| Dezenas repetidas do sorteio anterior | 0,58 | 0,60 |
| Sorteios com final de dezena repetido | 80,9% (2.507) | ~81% |

## 5. Isso prevê o próximo sorteio? Não.

Backtest walk-forward: a cada concurso, apostar nas 6 dezenas mais quentes (ou mais frias, ou
mais atrasadas) dos 500 sorteios anteriores. 2.599 concursos avaliados.

| Estratégia | Média de acertos | Azar puro | z |
|---|---|---|---|
| 6 mais quentes | 0,6014 | 0,6000 | +0,10 |
| 6 mais frias | 0,5818 | 0,6000 | −1,32 |
| 6 mais atrasadas | 0,5729 | 0,6000 | −1,96 |

As “quentes” rendem o mesmo que o azar. As “atrasadas” rendem **menos** — a falácia do
apostador cobra o preço.

**Uma ressalva honesta:** o qui-quadrado geral é 85,7, com p ≈ 0,0023 em simulação
(distribuição nula média 53,9, percentil 95 em 70,7). Ou seja, o histórico é um pouco mais
desigual do que um sorteio perfeitamente uniforme produziria. Mas desvio **sem persistência**
(ver correlação 0,083 entre metades, e o rodízio de líderes por bloco) é ruído amostral, não
viés explorável — e o backtest confirma: nenhuma regra baseada em frequência bateu o azar.

## 6. Contexto dos prêmios

- 2.433 concursos (78,51%) sem nenhum ganhador da sena;
- média de 1,50 ganhador por concurso premiado;
- recorde de 52 ganhadores, no concurso 2.110.

Probabilidades por aposta simples: 4 acertos 1 em 2.332 · 5 acertos 1 em 154.518 ·
6 acertos 1 em 50.063.860.

## 7. Conclusões práticas

1. Todo sorteio é independente: a chance é sempre 1 em 50.063.860, independentemente do histórico.
2. Nenhuma combinação de 6 dezenas se repetiu em 3.099 concursos, e as combinações “mais
   frequentes” estão na média ou abaixo dela.
3. Números “atrasados” não estão devendo sair; números “quentes” não estão em série.
4. A única vantagem real de uma combinação é **menos gente jogando nela** — isso muda o quanto
   você divide o prêmio, não se você ganha.
5. Trate como entretenimento com orçamento fixo, nunca como investimento.

---

## Metodologia e reprodutibilidade

```
analise-megasena/
├── analise.py                  # roda tudo, sem dependências externas
├── gerar_html.py               # gera relatorio.html a partir de resultados/resumo.json
├── relatorio.html              # relatório visual (autocontido)
├── RELATORIO.md                # este documento
├── dados/sorteios-megasena.csv # 3.099 concursos (fonte: Caixa via Mundo das Loterias, CC BY 4.0)
└── resultados/                 # frequências, combinações, resumo.json
```

```bash
cd analise-megasena
python3 analise.py      # ~3 min (4.000 + 3.000 simulações Monte Carlo)
python3 gerar_html.py   # gera relatorio.html
```

**Fonte dos dados:** histórico oficial da Caixa compilado pelo projeto *Mundo das Loterias*
(`eduardoapr/sorteios-loterias-caixa`, retrato de 2026-12-28, CC BY 4.0). Validação
independente: os 3.090 concursos em comum foram comparados com a base do projeto
`senalytics` (cristianmacedo) — **zero divergências** de data ou dezenas.

**Testes aplicados:** qui-quadrado de aderência (com nula calibrada por Monte Carlo, porque a
restrição de 6 dezenas por sorteio altera a distribuição), binomial exato por dezena com
correção de múltiplas comparações, análise de subconjuntos de 2 a 6 dezenas, simulação de
4.000 históricos falsos para os máximos de repetição, teste de estabilidade entre metades e
backtest walk-forward de estratégias populares.

**Limitações:** o arquivo cobre até o concurso 3.099 (15/12/2026); a base não traz valores de
prêmio por faixa, então a análise financeira é qualitativa. Resultados de loteria são
publicados pela Caixa sob seus próprios termos de uso — a licença CC BY 4.0 do projeto de
origem cobre apenas o layout e as colunas calculadas.

Material analítico e educacional. Não é recomendação de aposta. Jogos de azar envolvem risco
de perda financeira.
