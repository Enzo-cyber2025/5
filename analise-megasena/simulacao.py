#!/usr/bin/env python3
"""
100.000 sorteios simulados da Mega-Sena + busca das dezenas que mais aparecem JUNTAS.

Dois cenários:
  A) 100.000 sorteios TODOS DIFERENTES (amostragem sem reposição) — o pedido literal.
  B) 100.000 sorteios INDEPENDENTES (repetição permitida) — como a Mega-Sena real funciona.

Métrica de "aparecer junto": para um conjunto S de 6 dezenas, conta-se em quantos
sorteios 4 ou mais dezenas de S saíram na MESMA combinação. Isso é calculado de forma
exata por inclusão-exclusão a partir das contagens de quadras, quinas e senas:

    N(≥4) = Q − 4·R + 10·T

com Q = soma das ocorrências das 15 quadras de S, R das 6 quinas e T da sena.
A busca é gulosa com múltiplos pontos de partida + busca local (trocas 1-a-1).

Uso: python3 simulacao.py
"""
from __future__ import annotations

import collections
import itertools
import json
import math
import random
import statistics
from pathlib import Path

RAIZ = Path(__file__).resolve().parent
SAIDA = RAIZ / "resultados"
N_SORTEIOS = 100_000
UNIVERSO, DEZENAS = 60, 6
SEMENTE = 20261229
SEMENTE_ESTABILIDADE = [1, 7, 42, 1996, 3099]


def sorteios_distintos(n: int, rng: random.Random) -> list[tuple[int, ...]]:
    """n combinações de 6 dezenas, todas diferentes entre si."""
    vistos: set[tuple[int, ...]] = set()
    while len(vistos) < n:
        vistos.add(tuple(sorted(rng.sample(range(1, UNIVERSO + 1), DEZENAS))))
    return list(vistos)


def sorteios_independentes(n: int, rng: random.Random) -> list[tuple[int, ...]]:
    """n combinações independentes (pode repetir, como na loteria real)."""
    return [tuple(sorted(rng.sample(range(1, UNIVERSO + 1), DEZENAS))) for _ in range(n)]


def contar(sorteios: list[tuple[int, ...]]):
    """Contagens de dezenas isoladas, pares, ternos, quadras, quinas e senas."""
    cont = {
        "dezenas": collections.Counter(),
        "pares": collections.Counter(),
        "ternos": collections.Counter(),
        "quadras": collections.Counter(),
        "quinas": collections.Counter(),
        "senas": collections.Counter(),
    }
    for s in sorteios:
        cont["dezenas"].update(s)
        cont["senas"][s] += 1
        cont["quinas"].update(itertools.combinations(s, 5))
        cont["quadras"].update(itertools.combinations(s, 4))
        cont["ternos"].update(itertools.combinations(s, 3))
        cont["pares"].update(itertools.combinations(s, 2))
    return cont


def avaliar(S: tuple[int, ...], cont) -> int:
    """Quantos sorteios tiveram 4+ dezenas de S, por inclusão-exclusão."""
    q = sum(cont["quadras"][c] for c in itertools.combinations(S, 4))
    r = sum(cont["quinas"][c] for c in itertools.combinations(S, 5))
    t = cont["senas"][S]
    return q - 4 * r + 10 * t


def detalhar(S: tuple[int, ...], cont):
    """Distribuição exata de acertos do conjunto S em todos os sorteios."""
    q = sum(cont["quadras"][c] for c in itertools.combinations(S, 4))
    r = sum(cont["quinas"][c] for c in itertools.combinations(S, 5))
    t = cont["senas"][S]
    return {"acertos_6": t, "acertos_5": r - 6 * t, "acertos_4": q - 5 * r + 15 * t}


def busca_melhor_conjunto(cont, sementes: int = 300) -> tuple[tuple[int, ...], int]:
    """Conjunto de 6 dezenas que maximiza as aparições conjuntas (4+ acertos).

    Guloso multi-partida a partir das quadras mais frequentes + busca local por troca.
    """
    score = lambda S: avaliar(tuple(sorted(S)), cont)

    candidatos = [tuple(sorted(q)) for q, _ in cont["quadras"].most_common(sementes)]
    melhores = []
    for base in candidatos:
        S = set(base)
        # completa de 4 para 6 com as dezenas que mais aparecem
        while len(S) < DEZENAS:
            resto = [d for d in range(1, UNIVERSO + 1) if d not in S]
            S.add(max(resto, key=lambda d: cont["dezenas"][d]))
        atual = score(S)
        melhorou = True
        while melhorou:
            melhorou = False
            for dentro in sorted(S):
                for fora in range(1, UNIVERSO + 1):
                    if fora in S:
                        continue
                    teste = set(S)
                    teste.remove(dentro)
                    teste.add(fora)
                    novo = score(teste)
                    if novo > atual:
                        S, atual, melhorou = teste, novo, True
                        break
                if melhorou:
                    break
        melhores.append((atual, tuple(sorted(S))))
    melhores.sort(reverse=True)
    return melhores[0][1], melhores[0][0]


def resumo_cenario(nome: str, sorteios, rng_seed: int):
    cont = contar(sorteios)
    freq = cont["dezenas"]
    total = len(sorteios) * DEZENAS
    esperado = total / UNIVERSO
    chi2 = sum((freq[d] - esperado) ** 2 / esperado for d in range(1, UNIVERSO + 1))

    ranking = sorted(range(1, UNIVERSO + 1), key=lambda d: (-freq[d], d))
    S, valor = busca_melhor_conjunto(cont)
    det = detalhar(S, cont)

    repetidas = [(c, v) for c, v in cont["senas"].items() if v > 1]
    return {
        "cenario": nome,
        "semente": rng_seed,
        "sorteios": len(sorteios),
        "combinacoes_distintas": len(set(sorteios)),
        "frequencia": {
            "esperado_por_dezena": round(esperado, 2),
            "qui_quadrado": round(chi2, 2),
            "top6": [{"dezena": d, "vezes": freq[d]} for d in ranking[:6]],
            "bottom6": [{"dezena": d, "vezes": freq[d]} for d in ranking[-6:]],
            "todas": {f"{d:02d}": freq[d] for d in range(1, UNIVERSO + 1)},
        },
        "juntos": {
            "conjunto": list(S),
            "sorteios_com_4_ou_mais": valor,
            "detalhe_acertos": det,
            "quadras": [
                {"dezenas": list(q), "vezes": v}
                for q, v in cont["quadras"].most_common(5)
            ],
            "quinas": [
                {"dezenas": list(q), "vezes": v}
                for q, v in cont["quinas"].most_common(5)
            ],
            "senas_repetidas": sorted(
                ([list(c), v] for c, v in repetidas), key=lambda x: -x[1]
            )[:5],
            "qtd_senas_repetidas": len(repetidas),
        },
        "pares_top": [
            {"dezenas": list(p), "vezes": v} for p, v in cont["pares"].most_common(5)
        ],
        "ternos_top": [
            {"dezenas": list(p), "vezes": v} for p, v in cont["ternos"].most_common(5)
        ],
    }


def estabilidade(n_rodadas: int = 5):
    """Repete o experimento com outras sementes: o resultado se mantém?"""
    saida = []
    for semente in SEMENTE_ESTABILIDADE[:n_rodadas]:
        rng = random.Random(semente)
        sorteios = sorteios_distintos(N_SORTEIOS, rng)
        cont = contar(sorteios)
        S, valor = busca_melhor_conjunto(cont, sementes=120)
        ranking = sorted(range(1, UNIVERSO + 1), key=lambda d: (-cont["dezenas"][d], d))
        saida.append(
            {
                "semente": semente,
                "conjunto_mais_junto": list(S),
                "sorteios_com_4_ou_mais": valor,
                "top6_mais_frequentes": ranking[:6],
            }
        )
    return saida


def historico_real():
    """A mesma métrica aplicada aos 3.099 concursos reais (para comparar)."""
    import csv

    sorteios = []
    with (RAIZ / "dados" / "sorteios-megasena.csv").open(encoding="utf-8") as f:
        for linha in csv.DictReader(f):
            sorteios.append(tuple(sorted(int(x) for x in linha["dezenas"].split())))
    cont = contar(sorteios)
    S, valor = busca_melhor_conjunto(cont, sementes=300)
    det = detalhar(S, cont)
    frequencias = cont["dezenas"]
    esperado = len(sorteios) * DEZENAS / UNIVERSO
    return {
        "concursos": len(sorteios),
        "conjunto_mais_junto": list(S),
        "sorteios_com_4_ou_mais": valor,
        "detalhe_acertos": det,
        "esperado_para_um_conjunto_qualquer": round(
            len(sorteios)
            * (math.comb(6, 4) * math.comb(54, 2) + math.comb(6, 5) * 54 + 1)
            / math.comb(UNIVERSO, DEZENAS),
            2,
        ),
        "top6_frequencia": [
            {"dezena": d, "vezes": frequencias[d]}
            for d in sorted(range(1, UNIVERSO + 1), key=lambda d: (-frequencias[d], d))[:6]
        ],
        "quadra_mais_repetida": [
            {"dezenas": list(q), "vezes": v} for q, v in cont["quadras"].most_common(3)
        ],
    }


def calibracao(n_rep: int = 20, sementes: int = 80, base: int = 5000):
    """Qual é o 'máximo de aparições conjuntas' que o azar produz?

    Repete o experimento inteiro (100 mil sorteios distintos) com sementes diferentes e
    guarda o melhor conjunto de cada rodada — é a distribuição nula do nosso resultado.
    """
    maximos, conjuntos = [], []
    for i in range(n_rep):
        rng = random.Random(base + i)
        cont = contar(sorteios_distintos(N_SORTEIOS, rng))
        S, v = busca_melhor_conjunto(cont, sementes=sementes)
        maximos.append(v)
        conjuntos.append(list(S))
    return {
        "replicacoes": n_rep,
        "media": round(statistics.mean(maximos), 2),
        "desvio": round(statistics.pstdev(maximos), 2),
        "min": min(maximos),
        "max": max(maximos),
        "mediana": statistics.median(maximos),
        "todos_maximos": sorted(maximos),
        "conjuntos": conjuntos,
    }


def calibracao_historico(n_rep: int = 20, sementes: int = 120, base: int = 700):
    """Mesma calibração, no tamanho do histórico real (3.099 sorteios)."""
    maximos = []
    for i in range(n_rep):
        cont = contar(sorteios_independentes(3099, random.Random(base + i)))
        _, v = busca_melhor_conjunto(cont, sementes=sementes)
        maximos.append(v)
    return {
        "replicacoes": n_rep,
        "n_sorteios": 3099,
        "media": round(statistics.mean(maximos), 2),
        "desvio": round(statistics.pstdev(maximos), 2),
        "min": min(maximos),
        "max": max(maximos),
        "todos_maximos": sorted(maximos),
    }


def distribuicao_conjunto_aleatorio(cont, n: int = 3000, seed: int = 99):
    """Distribuição do nº de sorteios com 4+ acertos para um conjunto de 6 dezenas ao acaso."""
    rng = random.Random(seed)
    valores = [avaliar(tuple(sorted(rng.sample(range(1, UNIVERSO + 1), DEZENAS))), cont) for _ in range(n)]
    valores.sort()
    return {
        "amostra": n,
        "media": round(statistics.mean(valores), 2),
        "desvio": round(statistics.pstdev(valores), 2),
        "p5": valores[int(0.05 * n)],
        "p50": valores[int(0.50 * n)],
        "p95": valores[int(0.95 * n)],
        "p99": valores[int(0.99 * n)],
        "maximo": valores[-1],
        "teorico_esperado": round(N_SORTEIOS * (math.comb(6, 4) * math.comb(54, 2) + math.comb(6, 5) * 54 + 1)
                                   / math.comb(UNIVERSO, DEZENAS), 2),
        "histograma": sorted(collections.Counter((v // 5) * 5 for v in valores).items()),
    }


def main():
    SAIDA.mkdir(exist_ok=True)
    rng = random.Random(SEMENTE)

    print("gerando 100.000 sorteios distintos...", flush=True)
    distintos = sorteios_distintos(N_SORTEIOS, rng)
    a = resumo_cenario("A — sorteios todos diferentes", distintos, SEMENTE)

    print("gerando 100.000 sorteios independentes...", flush=True)
    independentes = sorteios_independentes(N_SORTEIOS, random.Random(SEMENTE + 1))
    b = resumo_cenario("B — sorteios independentes (repetição possível)", independentes, SEMENTE + 1)

    print("testando estabilidade com outras sementes...", flush=True)
    est = estabilidade()

    real = historico_real()

    print("calibrando o máximo por azar (20 experimentos completos)...", flush=True)
    cal = calibracao()

    cal_hist = calibracao_historico()
    cont_a = contar(distintos)
    aleatorio = distribuicao_conjunto_aleatorio(cont_a)

    resultado = {
        "gerado_em": "2026-12-29",
        "n_sorteios": N_SORTEIOS,
        "universo": f"{DEZENAS} dezenas de 1 a {UNIVERSO}",
        "total_combinacoes_possiveis": math.comb(UNIVERSO, DEZENAS),
        "cenarios": {"A": a, "B": b},
        "estabilidade": est,
        "calibracao_maximo": cal,
        "calibracao_historico": cal_hist,
        "historico_real": real,
        "conjunto_aleatorio": aleatorio,
    }
    (SAIDA / "simulacao_100k.json").write_text(
        json.dumps(resultado, ensure_ascii=False, indent=1), encoding="utf-8"
    )

    # CSV das frequências
    with (SAIDA / "simulacao_100k_frequencia.csv").open("w", encoding="utf-8") as f:
        f.write("dezena,vezes_cenario_A,vezes_cenario_B\n")
        for d in range(1, UNIVERSO + 1):
            f.write(f"{d:02d},{a['frequencia']['todas'][f'{d:02d}']},{b['frequencia']['todas'][f'{d:02d}']}\n")

    print(json.dumps({
        "A_juntos": {k: a["juntos"][k] for k in ("conjunto", "sorteios_com_4_ou_mais", "detalhe_acertos")},
        "A_top6_freq": a["frequencia"]["top6"],
        "B_juntos": {k: b["juntos"][k] for k in ("conjunto", "sorteios_com_4_ou_mais", "detalhe_acertos")},
        "B_top6_freq": b["frequencia"]["top6"],
        "B_senas_repetidas": b["juntos"]["qtd_senas_repetidas"],
        "estabilidade": est,
        "calibracao_maximo": cal,
        "calibracao_historico": cal_hist,
        "historico_real": real,
        "conjunto_aleatorio": aleatorio,
    }, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
