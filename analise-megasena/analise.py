#!/usr/bin/env python3
"""
Análise estatística completa do histórico da Mega-Sena.

Fonte dos dados: dados/sorteios-megasena.csv
  concurso,data,dezenas,maior_dezena,todas_ate_31,ganhadores_faixa_principal
  (histórico da Caixa compilado por Mundo das Loterias, CC BY 4.0;
   validado contra a base do projeto senalytics — 3.090 concursos idênticos)

Saídas em resultados/ (CSV + resumo.json). Sem dependências externas.
Uso: python3 analise.py
"""
from __future__ import annotations

import collections
import csv
import itertools
import json
import math
import random
import statistics
from pathlib import Path

RAIZ = Path(__file__).resolve().parent
CSV_ENTRADA = RAIZ / "dados" / "sorteios-megasena.csv"
SAIDA = RAIZ / "resultados"
DEZENAS = 6
UNIVERSO = 60
TOTAL_COMBINACOES = math.comb(UNIVERSO, DEZENAS)  # 50.063.860
SEMENTE = 20261229


# --------------------------------------------------------------------------- #
# Estatística auxiliar (sem scipy)
# --------------------------------------------------------------------------- #
def gama_inc_sup(a: float, x: float) -> float:
    """Q(a, x): função gama incompleta regularizada superior."""
    if x < a + 1:
        ap, termo, soma = a, 1.0 / a, 1.0 / a
        for _ in range(10000):
            ap += 1
            termo *= x / ap
            soma += termo
            if abs(termo) < abs(soma) * 1e-15:
                break
        p = soma * math.exp(-x + a * math.log(x) - math.lgamma(a))
        return 1.0 - p
    b, c, d = x + 1 - a, 1e300, 1.0 / (x + 1 - a)
    h = d
    for i in range(1, 10000):
        an = -i * (i - a)
        b += 2
        d = an * d + b
        if abs(d) < 1e-300:
            d = 1e-300
        c = b + an / c
        if abs(c) < 1e-300:
            c = 1e-300
        d = 1 / d
        delta = d * c
        h *= delta
        if abs(delta - 1) < 1e-15:
            break
    return math.exp(-x + a * math.log(x) - math.lgamma(a)) * h


def p_qui_quadrado(chi2: float, gl: int) -> float:
    return gama_inc_sup(gl / 2, chi2 / 2)


def p_binomial_cauda(k: int, n: int, p: float) -> float:
    """P(X >= k) para X ~ Binomial(n, p) — exato, calculado em escala log."""
    if k <= 0:
        return 1.0
    if k > n:
        return 0.0
    log_p, log_q = math.log(p), math.log1p(-p)
    logs = [
        math.lgamma(n + 1) - math.lgamma(i + 1) - math.lgamma(n - i + 1) + i * log_p + (n - i) * log_q
        for i in range(k, n + 1)
    ]
    m = max(logs)
    cauda = math.exp(m) * sum(math.exp(x - m) for x in logs)
    return min(1.0, max(0.0, cauda))


def p_poisson_cauda(k: int, lam: float) -> float:
    """P(X >= k) para X ~ Poisson(lam) — usado como aproximação de raridade."""
    if k <= 0:
        return 1.0
    termo = math.exp(-lam)
    soma = termo
    for i in range(1, k):
        termo *= lam / i
        soma += termo
    return min(1.0, max(0.0, 1.0 - soma))


# --------------------------------------------------------------------------- #
# Leitura e validação
# --------------------------------------------------------------------------- #
def carregar():
    concursos = []
    with CSV_ENTRADA.open(encoding="utf-8") as f:
        for linha in csv.DictReader(f):
            nums = tuple(sorted(int(x) for x in linha["dezenas"].split()))
            assert len(nums) == DEZENAS and len(set(nums)) == DEZENAS, linha
            assert all(1 <= n <= UNIVERSO for n in nums), linha
            concursos.append(
                {
                    "concurso": int(linha["concurso"]),
                    "data": linha["data"],
                    "dezenas": nums,
                    "ganhadores": int(linha["ganhadores_faixa_principal"]),
                }
            )
    numeros = [c["concurso"] for c in concursos]
    assert numeros == list(range(1, len(concursos) + 1)), "numeração de concursos com falha"
    datas = [c["data"] for c in concursos]
    assert datas == sorted(datas), "datas fora de ordem"
    return concursos


# --------------------------------------------------------------------------- #
# Blocos de análise
# --------------------------------------------------------------------------- #
def frequencia_por_dezena(concursos):
    n = len(concursos)
    total = n * DEZENAS
    esperado = total / UNIVERSO
    contagem = collections.Counter(d for c in concursos for d in c["dezenas"])
    sigma = math.sqrt(n * (DEZENAS / UNIVERSO) * (1 - DEZENAS / UNIVERSO))
    ultima = {}
    historico = collections.defaultdict(list)
    for i, c in enumerate(concursos):
        for d in c["dezenas"]:
            ultima[d] = i
            historico[d].append(i)
    maior_atraso, atraso_atual, intervalo_medio = {}, {}, {}
    for d in range(1, UNIVERSO + 1):
        idx = historico[d]
        atraso_atual[d] = n - 1 - idx[-1]
        maior_atraso[d] = max(
            [idx[0]] + [b - a - 1 for a, b in zip(idx, idx[1:])] + [n - 1 - idx[-1]]
        )
        intervalo_medio[d] = (idx[-1] - idx[0]) / (len(idx) - 1) if len(idx) > 1 else float("nan")
    linhas = []
    for d in range(1, UNIVERSO + 1):
        k = contagem[d]
        z = (k - esperado) / sigma
        linhas.append(
            {
                "dezena": d,
                "frequencia": k,
                "percentual": round(100 * k / total, 3),
                "desvio_vs_esperado": k - esperado,
                "z": round(z, 2),
                # p bilateral binomial exato
                "p_bilateral": min(1.0, 2 * min(p_binomial_cauda(k, n, DEZENAS / UNIVERSO),
                                                     p_binomial_cauda(n - k, n, 1 - DEZENAS / UNIVERSO))),
                "atraso_atual": atraso_atual[d],
                "maior_atraso": maior_atraso[d],
                "intervalo_medio": round(intervalo_medio[d], 2),
                "ultima_aparicao": concursos[ultima[d]]["data"],
            }
        )
    chi2 = sum((contagem[d] - esperado) ** 2 / esperado for d in range(1, UNIVERSO + 1))
    return {
        "total_sorteios": n,
        "total_dezenas_sorteadas": total,
        "esperado_por_dezena": esperado,
        "sigma_binomial": sigma,
        "qui_quadrado": chi2,
        "qui_quadrado_gl": UNIVERSO - 1,
        "qui_quadrado_p": p_qui_quadrado(chi2, UNIVERSO - 1),
        "dezenas": linhas,
    }


def frequencia_por_subconjunto(concursos):
    """Pares, ternos, quadras, quinas: contagem real x esperada por puro azar."""
    n = len(concursos)
    resultado = {}
    for k in (2, 3, 4, 5):
        contagem = collections.Counter(
            combo for c in concursos for combo in itertools.combinations(c["dezenas"], k)
        )
        universo = math.comb(UNIVERSO, k)
        lam = n * math.comb(DEZENAS, k) / universo
        maximo = max(contagem.values())
        empatados = sorted([list(c) for c, v in contagem.items() if v == maximo])
        # P(alguma combinação específica aparecer >= maximo) e quantas se espera em >= maximo
        p_especifico = p_poisson_cauda(maximo, lam)
        esperados_com_max = universo * p_especifico
        resultado[k] = {
            "combinacoes_possiveis": universo,
            "combinacoes_observadas": len(contagem),
            "ocorrencias_esperadas_por_combinacao": round(lam, 4),
            "maximo_ocorrencias": maximo,
            "qtd_empatadas_no_maximo": len(empatados),
            "empatadas": empatados,
            "p_uma_combinacao_especifica_repete_tanto": p_especifico,
            "qtd_esperada_com_essa_contagem_por_azar": esperados_com_max,
            "top": [
                {"dezenas": list(c), "ocorrencias": v}
                for c, v in contagem.most_common(20)
            ],
            "top5_menos_frequentes": [
                {"dezenas": list(c), "ocorrencias": v}
                for c, v in sorted(contagem.items(), key=lambda kv: (kv[1], kv[0]))[:10]
            ],
        }
    # combinação exata de 6 dezenas
    exatas = collections.Counter(c["dezenas"] for c in concursos)
    resultado[6] = {
        "combinacoes_possiveis": TOTAL_COMBINACOES,
        "combinacoes_observadas": len(exatas),
        "maximo_ocorrencias": max(exatas.values()),
        "repeticoes": [list(c) for c, v in exatas.items() if v > 1],
        "ocorrencias_esperadas_por_combinacao": round(n / TOTAL_COMBINACOES, 8),
    }
    return resultado


def padroes_estruturais(concursos):
    n = len(concursos)
    somas = [sum(c["dezenas"]) for c in concursos]
    amplitude = [c["dezenas"][-1] - c["dezenas"][0] for c in concursos]
    consecutivos = [sum(1 for a, b in zip(c["dezenas"], c["dezenas"][1:]) if b - a == 1) for c in concursos]
    pares = [sum(1 for d in c["dezenas"] if d % 2 == 0) for c in concursos]
    primos_set = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59}
    primos = [sum(1 for d in c["dezenas"] if d in primos_set) for c in concursos]
    fim_igual = [1 if len({d % 10 for d in c["dezenas"]}) < DEZENAS else 0 for c in concursos]
    dezenas_ate_31 = [sum(1 for d in c["dezenas"] if d <= 31) for c in concursos]
    repeticoes_anterior = [0] + [
        len(set(concursos[i]["dezenas"]) & set(concursos[i - 1]["dezenas"]))
        for i in range(1, n)
    ]
    # atraso atual e máximo (por sorteio sem a dezena) já estão em frequencia_por_dezena
    faixas = collections.Counter()
    for c in concursos:
        faixas[(c["dezenas"][0] - 1) // 10 + 1] += 1
    faixa_por_bola = collections.Counter()
    for c in concursos:
        for d in c["dezenas"]:
            faixa_por_bola[(d - 1) // 10 + 1] += 1
    return {
        "soma": {
            "media": statistics.mean(somas),
            "mediana": statistics.median(somas),
            "min": min(somas),
            "max": max(somas),
            "esperado_uniforme": DEZENAS * (UNIVERSO + 1) / 2,
            "desvio": statistics.pstdev(somas),
            "desvio_teorico": math.sqrt(
                DEZENAS
                * (UNIVERSO + 1)
                * (UNIVERSO - DEZENAS)
                / 12
                * (UNIVERSO / (UNIVERSO - 1))
            ),
            "faixa_50_por_cento_central": [
                statistics.quantiles(somas, n=4)[0],
                statistics.quantiles(somas, n=4)[2],
            ],
            "histograma": sorted(collections.Counter((s // 20) * 20 for s in somas).items()),
        },
        "amplitude": {"media": statistics.mean(amplitude), "min": min(amplitude), "max": max(amplitude)},
        "consecutivos": {
            "sorteios_com_ao_menos_um_par_consecutivo": sum(1 for x in consecutivos if x > 0),
            "percentual": round(100 * sum(1 for x in consecutivos if x > 0) / n, 2),
            "maximo": max(consecutivos),
            "distribuicao": sorted(collections.Counter(consecutivos).items()),
        },
        "pares_impares": {
            "distribuicao": sorted(collections.Counter(pares).items()),
            "media_pares": statistics.mean(pares),
        },
        "primos": {"distribuicao": sorted(collections.Counter(primos).items())},
        "mesmo_final": {
            "sorteios_com_final_repetido": sum(fim_igual),
            "percentual": round(100 * sum(fim_igual) / n, 2),
        },
        "dezenas_ate_31": {
            "distribuicao": sorted(collections.Counter(dezenas_ate_31).items()),
            "media": round(statistics.mean(dezenas_ate_31), 3),
            "esperado": DEZENAS * 31 / UNIVERSO,
        },
        "faixas": {
            "sorteios_cuja_1a_dezena_esta_na_faixa": sorted(faixas.items()),
            "dezenas_por_faixa": sorted(faixa_por_bola.items()),
        },
        "repeticao_do_sorteio_anterior": {
            "distribuicao": sorted(collections.Counter(repeticoes_anterior).items()),
            "media": round(statistics.mean(repeticoes_anterior), 3),
            "esperado": DEZENAS * DEZENAS / UNIVERSO,
        },
    }


def combinacao_mais_frequente(concursos, freq):
    """A 'combinação dos números que mais aparecem' e o que ela teria rendido."""
    ranking = sorted(freq["dezenas"], key=lambda x: (-x["frequencia"], x["dezena"]))
    top6 = sorted(r["dezena"] for r in ranking[:6])
    total = freq["total_dezenas_sorteadas"]

    # quantas vezes cada subconjunto dessa combinação saiu junto
    def juntos(k):
        alvo = set(top6)
        return sum(1 for c in concursos if len(alvo & set(c["dezenas"])) == k)

    # distribuição de acertos considerando a soma de frequências
    esperado_hits = sum(cnt for cnt in (r["frequencia"] for r in ranking[:6])) * DEZENAS / total
    alvo = set(top6)
    distribuicao_acertos = collections.Counter(len(alvo & set(c["dezenas"])) for c in concursos)
    return {
        "distribuicao_de_acertos_se_jogada_em_todos_os_concursos": sorted(distribuicao_acertos.items()),
        "probabilidade_de_aparecer_nos_proximos_3099": 1 - (1 - 1 / TOTAL_COMBINACOES) ** 3099,
        "prob_4_acertos_por_sorteio": 1 / (math.comb(6, 4) * math.comb(54, 2) / TOTAL_COMBINACOES),
        "prob_5_acertos_por_sorteio": 1 / (math.comb(6, 5) * math.comb(54, 1) / TOTAL_COMBINACOES),
        "criterio": "as 6 dezenas mais sorteadas em todo o histórico",
        "combinacao": top6,
        "frequencias": {r["dezena"]: r["frequencia"] for r in ranking[:6]},
        "soma_frequencias": sum(r["frequencia"] for r in ranking[:6]),
        "participacao_percentual": round(100 * sum(r["frequencia"] for r in ranking[:6]) / total, 2),
        "vezes_que_os_6_sairam_juntos": juntos(6),
        "vezes_que_5_sairam_juntos": juntos(5),
        "vezes_que_4_sairam_juntos": juntos(4),
        "vezes_que_3_sairam_juntos": juntos(3),
        "acertos_esperados_por_sorteio_por_azar": round(esperado_hits, 4),
        "probabilidade_de_acertar_6": 1 / TOTAL_COMBINACOES,
        "ranking_60": [r["dezena"] for r in ranking],
        "quentes_ultimos_100": sorted(
            (
                (d, sum(1 for c in concursos[-100:] if d in c["dezenas"]))
                for d in range(1, UNIVERSO + 1)
            ),
            key=lambda kv: (-kv[1], kv[0]),
        )[:10],
        "frias_ultimos_100": sorted(
            (
                (d, sum(1 for c in concursos[-100:] if d in c["dezenas"]))
                for d in range(1, UNIVERSO + 1)
            ),
            key=lambda kv: (kv[1], kv[0]),
        )[:10],
    }


def monte_carlo(concursos, n_sim=4000, seed=SEMENTE):
    """Distribuição nula: máximos de repetição esperados só pelo azar."""
    rng = random.Random(seed)
    n = len(concursos)
    observado = {}
    for k in (2, 3, 4):
        contagem = collections.Counter(
            combo for c in concursos for combo in itertools.combinations(c["dezenas"], k)
        )
        observado[k] = max(contagem.values())
    maximos = {2: [], 3: [], 4: []}
    for _ in range(n_sim):
        contagem = {2: collections.Counter(), 3: collections.Counter(), 4: collections.Counter()}
        for _ in range(n):
            sorteio = tuple(sorted(rng.sample(range(1, UNIVERSO + 1), DEZENAS)))
            for k in (2, 3, 4):
                contagem[k].update(itertools.combinations(sorteio, k))
        for k in (2, 3, 4):
            maximos[k].append(max(contagem[k].values()))
    resumo = {}
    for k in (2, 3, 4):
        dist = maximos[k]
        p = sum(1 for v in dist if v >= observado[k]) / n_sim
        resumo[k] = {
            "observado": observado[k],
            "media_simulada": round(statistics.mean(dist), 2),
            "mediana_simulada": statistics.median(dist),
            "p95_simulado": sorted(dist)[int(0.95 * n_sim)],
            "min": min(dist),
            "max": max(dist),
            "p_valor": p,
            "simulacoes": n_sim,
        }
    return resumo


def analise_temporal(concursos):
    """Estabilidade ao longo do tempo: a dezena 10 lidera em todas as épocas?"""
    n = len(concursos)
    blocos = []
    tamanho = 500
    for inicio in range(0, n, tamanho):
        bloco = concursos[inicio : inicio + tamanho]
        if len(bloco) < 100:
            continue
        contagem = collections.Counter(d for c in bloco for d in c["dezenas"])
        top = sorted(contagem.items(), key=lambda kv: (-kv[1], kv[0]))[:6]
        blocos.append(
            {
                "de": f"{bloco[0]['data']} (conc. {bloco[0]['concurso']})",
                "ate": f"{bloco[-1]['data']} (conc. {bloco[-1]['concurso']})",
                "n": len(bloco),
                "top6": [d for d, _ in top],
                "contagens_top6": [v for _, v in top],
                "lider": top[0][0],
            }
        )
    # correlação entre frequência na 1ª metade e na 2ª metade
    metade = n // 2
    a = collections.Counter(d for c in concursos[:metade] for d in c["dezenas"])
    b = collections.Counter(d for c in concursos[metade:] for d in c["dezenas"])
    xa = [a[d] for d in range(1, UNIVERSO + 1)]
    xb = [b[d] for d in range(1, UNIVERSO + 1)]
    ma, mb = statistics.mean(xa), statistics.mean(xb)
    cov = sum((x - ma) * (y - mb) for x, y in zip(xa, xb)) / len(xa)
    r = cov / (statistics.pstdev(xa) * statistics.pstdev(xb))
    return {"blocos_de_500": blocos, "correlacao_1a_vs_2a_metade": round(r, 3)}


def prêmios(concursos):
    ganhadores = [c["ganhadores"] for c in concursos]
    vazios = sum(1 for g in ganhadores if g == 0)
    return {
        "concursos_sem_ganhador_da_sena": vazios,
        "percentual": round(100 * vazios / len(concursos), 2),
        "max_ganhadores": max(ganhadores),
        "concurso_com_mais_ganhadores": concursos[ganhadores.index(max(ganhadores))]["concurso"],
        "media_ganhadores_quando_ha": round(
            statistics.mean([g for g in ganhadores if g > 0]), 2
        ),
        "distribuicao": sorted(collections.Counter(ganhadores).items())[:15],
        "probabilidade_teorica_sem_ganhador_por_sorteio": (1 - 1 / TOTAL_COMBINACOES) ** 3000,
    }


def estabilidade(concursos, n_sim=3000, seed=SEMENTE + 1):
    """Os desvios de frequência persistem no tempo (viés) ou se diluem (ruído)?

    - qui-quadrado de cada metade do histórico e de cada bloco;
    - correlação entre as frequências da 1ª e da 2ª metade;
    - distribuição nula do qui-quadrado por simulação (a restrição de 6 dezenas
      por sorteio faz a distribuição não ser exatamente chi2 com 59 g.l.).
    """
    n = len(concursos)
    metade = n // 2

    def contagens(sub):
        return collections.Counter(d for c in sub for d in c["dezenas"])

    def chi2_de(sub):
        c = contagens(sub)
        e = len(sub) * DEZENAS / UNIVERSO
        return sum((c[d] - e) ** 2 / e for d in range(1, UNIVERSO + 1))

    chi2_geral = chi2_de(concursos)
    chi2_1, chi2_2 = chi2_de(concursos[:metade]), chi2_de(concursos[metade:])
    a, b = contagens(concursos[:metade]), contagens(concursos[metade:])
    xa = [a[d] for d in range(1, UNIVERSO + 1)]
    xb = [b[d] for d in range(1, UNIVERSO + 1)]
    ma, mb = statistics.mean(xa), statistics.mean(xb)
    cov = sum((x - ma) * (y - mb) for x, y in zip(xa, xb)) / len(xa)
    r = cov / (statistics.pstdev(xa) * statistics.pstdev(xb))

    # distribuição nula do qui-quadrado (mesmo n de sorteios)
    rng = random.Random(seed)
    nulos = []
    for _ in range(n_sim):
        c = [0] * (UNIVERSO + 1)
        for _ in range(n):
            for x in rng.sample(range(1, UNIVERSO + 1), DEZENAS):
                c[x] += 1
        e = n * DEZENAS / UNIVERSO
        nulos.append(sum((c[d] - e) ** 2 / e for d in range(1, UNIVERSO + 1)))
    p_mc = sum(1 for v in nulos if v >= chi2_geral) / n_sim
    return {
        "chi2_geral": round(chi2_geral, 2),
        "chi2_p_simulado": p_mc,
        "chi2_1a_metade": round(chi2_1, 2),
        "chi2_2a_metade": round(chi2_2, 2),
        "nulos_simulados": {
            "media": round(statistics.mean(nulos), 2),
            "p95": round(sorted(nulos)[int(0.95 * n_sim)], 2),
            "max": round(max(nulos), 2),
        },
        "correlacao_entre_metades": round(r, 3),
        "correlacao_erro_padrao": round(1 / math.sqrt(UNIVERSO - 1), 3),
        "lider_de_cada_bloco_de_500": [
            b_["lider"] for b_ in analise_temporal(concursos)["blocos_de_500"]
        ],
    }


def backtest_estrategias(concursos, janela=500):
    """As 'quentes', as 'frias' e as 'atrasadas' acertam mais que o azar?"""
    n = len(concursos)
    sorteios = [c["dezenas"] for c in concursos]

    def quentes(jan):
        c = collections.Counter(d for s in jan for d in s)
        return sorted(c, key=lambda d: (-c[d], d))[:DEZENAS]

    def frias(jan):
        c = collections.Counter(d for s in jan for d in s)
        return sorted(range(1, UNIVERSO + 1), key=lambda d: (c[d], d))[:DEZENAS]

    def atrasadas(jan):
        ultimo = {}
        for i, s in enumerate(jan):
            for d in s:
                ultimo[d] = i
        return sorted(range(1, UNIVERSO + 1), key=lambda d: ultimo.get(d, -1))[:DEZENAS]

    resultado = {}
    for nome, escolhe in (
        ("6_mais_quentes", quentes),
        ("6_mais_frias", frias),
        ("6_mais_atrasadas", atrasadas),
    ):
        acertos = []
        for i in range(janela, n):
            aposta = set(escolhe(sorteios[i - janela : i]))
            acertos.append(len(aposta & set(sorteios[i])))
        media = statistics.mean(acertos)
        esperado = DEZENAS * DEZENAS / UNIVERSO  # 0,6 acertos por sorteio
        # variância hipergeométrica de acertos por sorteio
        variancia = (
            DEZENAS * (DEZENAS / UNIVERSO) * (1 - DEZENAS / UNIVERSO)
            * (UNIVERSO - DEZENAS) / (UNIVERSO - 1)
        )
        erro = math.sqrt(variancia / len(acertos))
        resultado[nome] = {
            "sorteios_testados": len(acertos),
            "media_acertos": round(media, 4),
            "esperado_por_azar": esperado,
            "z": round((media - esperado) / erro, 2),
            "melhor_resultado": max(acertos),
            "distribuicao": sorted(collections.Counter(acertos).items()),
        }
    return resultado


def main():
    SAIDA.mkdir(exist_ok=True)
    concursos = carregar()
    freq = frequencia_por_dezena(concursos)
    subs = frequencia_por_subconjunto(concursos)
    padroes = padroes_estruturais(concursos)
    combo = combinacao_mais_frequente(concursos, freq)
    temporal = analise_temporal(concursos)
    mc = monte_carlo(concursos, n_sim=4000)
    estab = estabilidade(concursos, n_sim=3000)
    bt = backtest_estrategias(concursos)
    prem = prêmios(concursos)

    resumo = {
        "gerado_em": "2026-12-29",
        "fonte": "dados/sorteios-megasena.csv (Caixa via Mundo das Loterias, retrato 2026-12-28); "
        "validado contra senalytics (3.090 concursos, 0 divergências)",
        "periodo": {"primeiro": concursos[0], "ultimo_concurso": concursos[-1]["concurso"],
                    "ultima_data": concursos[-1]["data"]},
        "frequencia": freq,
        "subconjuntos": {str(k): v for k, v in subs.items()},
        "padroes": padroes,
        "combinacao_top": combo,
        "temporal": temporal,
        "monte_carlo": {str(k): v for k, v in mc.items()},
        "estabilidade": estab,
        "backtest_estrategias": bt,
        "premios": prem,
    }
    (SAIDA / "resumo.json").write_text(json.dumps(resumo, ensure_ascii=False, indent=1), encoding="utf-8")

    # CSVs
    with (SAIDA / "frequencia_dezenas.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(freq["dezenas"][0]))
        w.writeheader()
        for linha in sorted(freq["dezenas"], key=lambda r: -r["frequencia"]):
            w.writerow(linha)
    for k in (2, 3, 4, 5):
        with (SAIDA / f"top_{k}_dezenas_juntas.csv").open("w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow([f"{k} dezenas", "ocorrencias"])
            for item in subs[k]["top"]:
                w.writerow([" ".join(f"{d:02d}" for d in item["dezenas"]), item["ocorrencias"]])

    print(json.dumps({
        "sorteios": freq["total_sorteios"],
        "chi2": round(freq["qui_quadrado"], 3),
        "p": round(freq["qui_quadrado_p"], 5),
        "combo": combo["combinacao"],
        "mc": mc,
        "estabilidade": estab,
        "backtest": bt,
    }, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
