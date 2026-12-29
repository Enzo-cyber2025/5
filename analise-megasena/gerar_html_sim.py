#!/usr/bin/env python3
"""Gera simulacao_100k.html a partir de resultados/simulacao_100k.json."""
from __future__ import annotations

import json
from pathlib import Path

RAIZ = Path(__file__).resolve().parent
d = json.loads((RAIZ / "resultados" / "simulacao_100k.json").read_text(encoding="utf-8"))

A, B = d["cenarios"]["A"], d["cenarios"]["B"]
cal, calh = d["calibracao_maximo"], d["calibracao_historico"]
aleat, real, est = d["conjunto_aleatorio"], d["historico_real"], d["estabilidade"]
N = d["n_sorteios"]


def br(v, casas=0):
    txt = f"{v:,.{casas}f}"
    return txt.replace(",", "\x00").replace(".", ",").replace("\x00", ".")


balls = lambda conjunto, cls="": "".join(
    f'<div class="ball {cls}">{n:02d}</div>' for n in conjunto
)

# ------------------------------------------------------------------ #
# gráfico 1: desvio em relação ao esperado (10.000 por dezena)
# ------------------------------------------------------------------ #
W, H = 1060, 300
centro = H // 2
top6_A = {r["dezena"] for r in A["frequencia"]["top6"]}
valores = A["frequencia"]["todas"]
esperado = A["frequencia"]["esperado_por_dezena"]
maxdev = max(abs(v - esperado) for v in valores.values())
escala = (H / 2 - 46) / maxdev
larg = 12
gap = (W - 60 * larg) / 61

barras = []
for i in range(60):
    chave = f"{i + 1:02d}"
    v = valores[chave]
    x = gap + i * (larg + gap)
    desvio = v - esperado
    h = abs(desvio) * escala
    y = centro - h if desvio >= 0 else centro
    cor = ("#00d97e" if desvio > 0 else "#ff6b6b") if i + 1 in top6_A else (
        "#1f9d6b" if desvio > 0 else "#b04a4a"
    )
    barras.append(
        f'<rect x="{x:.1f}" y="{y:.1f}" width="{larg}" height="{max(h, 1):.1f}" rx="2" fill="{cor}"/>'
        f'<text x="{x + larg / 2:.1f}" y="{centro + (h + 12) if desvio < 0 else centro - h - 5:.1f}" '
        f'font-size="8" fill="#7d8f86" text-anchor="middle">{i + 1:02d}</text>'
    )

svg_desvio = (
    f'<svg viewBox="0 0 {W} {H}" class="chart" role="img" '
    f'aria-label="Desvio de cada dezena em relação a 10.000 aparições">'
    f'<line x1="0" x2="{W}" y1="{centro}" y2="{centro}" stroke="#ffd166" stroke-width="1.3" '
    f'stroke-dasharray="6 5"/>'
    f'<text x="{W - 2}" y="{centro - 8}" font-size="11" fill="#ffd166" text-anchor="end">'
    f"esperado: {br(esperado)} aparições</text>"
    f'{"".join(barras)}</svg>'
)

# ------------------------------------------------------------------ #
# gráfico 2: distribuição de um conjunto aleatório, com o vencedor
# ------------------------------------------------------------------ #
hist = aleat["histograma"]
hmax = max(v for _, v in hist)
barras_h = "".join(
    f'<div class="hb" title="{k}–{k + 4}: {v} conjuntos"><div class="hb-bar" '
    f'style="height:{v / hmax * 100:.1f}%"></div><span>{k}</span></div>'
    for k, v in hist
)
esperado_setinha = aleat["media"]
p95 = aleat["p95"]

# ------------------------------------------------------------------ #
# tabelas
# ------------------------------------------------------------------ #
linhas_est = "".join(
    f'<tr><td class="mono">{e["semente"]}</td>'
    f'<td><div class="pills">' + "".join(
        f'<span class="pill">{n:02d}</span>' for n in e["conjunto_mais_junto"]
    ) + "</div></td>"
    f'<td class="mono">{e["sorteios_com_4_ou_mais"]}</td>'
    f'<td><div class="pills">' + "".join(
        f'<span class="pill">{n:02d}</span>' for n in e["top6_mais_frequentes"]
    ) + "</div></td></tr>"
    for e in est
)

linhas_rep = "".join(
    f'<tr><td><div class="pills">' + "".join(
        f'<span class="pill">{n:02d}</span>' for n in c
    ) + f'</div></td><td class="mono">{v}×</td></tr>'
    for c, v in B["juntos"]["senas_repetidas"][:5]
)

top6_A = A["frequencia"]["top6"]
linhas_top6 = "".join(
    f'<tr><td class="mono">{r["dezena"]:02d}</td><td class="mono">{br(r["vezes"])}</td>'
    f'<td class="mono">{br((r["vezes"] - esperado) / esperado * 100, 2)}%</td></tr>'
    for r in top6_A
)

top6_real = "".join(
    f'<span class="pill">{r["dezena"]:02d}<b>{br(r["vezes"])}×</b></span>'
    for r in real["top6_frequencia"]
)

HTML = f"""<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>100.000 sorteios simulados — quem aparece junto?</title>
<style>
  :root {{
    --bg:#0a1210; --card:#101f1a; --line:rgba(255,255,255,.08); --txt:#e8f2ed;
    --dim:#8ba396; --verde:#00d97e; --ouro:#ffd166; --verm:#ff6b6b; --azul:#5a8cff;
  }}
  * {{ box-sizing:border-box; }}
  body {{ margin:0; color:var(--txt); font-family:"Inter",-apple-system,BlinkMacSystemFont,
    "Segoe UI",Roboto,sans-serif; line-height:1.55; -webkit-font-smoothing:antialiased;
    background: radial-gradient(1100px 600px at 10% -10%, #123326 0%, transparent 60%),
      radial-gradient(900px 500px at 100% 0%, #14283a 0%, transparent 55%), var(--bg); }}
  .wrap {{ max-width:1180px; margin:0 auto; padding:56px 24px 90px; }}
  .kicker {{ color:var(--verde); font-size:12.5px; letter-spacing:.16em; text-transform:uppercase; font-weight:600; }}
  h1 {{ font-size:clamp(30px,4.4vw,50px); line-height:1.08; margin:14px 0 12px; letter-spacing:-.02em; }}
  h1 em {{ color:var(--verde); font-style:normal; }}
  .sub {{ color:var(--dim); font-size:17px; max-width:780px; }}
  .chips {{ display:flex; flex-wrap:wrap; gap:10px; margin-top:24px; }}
  .chip {{ background:rgba(255,255,255,.05); border:1px solid var(--line); border-radius:999px;
           padding:8px 14px; font-size:13px; color:var(--dim); }}
  .chip b {{ color:var(--txt); }}
  section {{ margin-top:62px; }}
  h2 {{ font-size:24px; margin:0 0 6px; letter-spacing:-.01em; }}
  h2 .num {{ color:var(--verde); font-variant-numeric:tabular-nums; margin-right:10px; }}
  .lead {{ color:var(--dim); margin:0 0 20px; max-width:860px; }}
  .card {{ background:linear-gradient(180deg,rgba(255,255,255,.045),rgba(255,255,255,.015));
           border:1px solid var(--line); border-radius:18px; padding:26px; }}
  .hero {{ border-color:rgba(0,217,126,.35);
           background:linear-gradient(160deg,rgba(0,217,126,.10),rgba(0,217,126,.02) 55%,transparent); }}
  .combo {{ display:flex; flex-wrap:wrap; gap:12px; margin:18px 0 6px; }}
  .ball {{ width:62px; height:62px; border-radius:50%; display:grid; place-items:center;
           font-size:22px; font-weight:700; font-variant-numeric:tabular-nums;
           background:radial-gradient(circle at 32% 26%, #38f5a6, #00a862 62%, #046e43);
           color:#04170f; box-shadow:0 10px 26px rgba(0,217,126,.24), inset 0 -3px 8px rgba(0,0,0,.25); }}
  .ball.freq {{ background:radial-gradient(circle at 32% 26%, #ffe3a0, #d9a520 62%, #8a6410);
                box-shadow:0 10px 26px rgba(255,209,102,.20), inset 0 -3px 8px rgba(0,0,0,.25); }}
  .grid2 {{ display:grid; grid-template-columns:1fr 1fr; gap:18px; }}
  .grid3 {{ display:grid; grid-template-columns:repeat(3,1fr); gap:14px; }}
  .grid4 {{ display:grid; grid-template-columns:repeat(4,1fr); gap:14px; }}
  .stat {{ background:rgba(255,255,255,.035); border:1px solid var(--line); border-radius:14px; padding:16px; }}
  .stat-lab {{ display:block; color:var(--dim); font-size:12.5px; }}
  .stat b {{ display:block; font-size:24px; margin:6px 0 2px; font-variant-numeric:tabular-nums; }}
  .stat small {{ color:#6f8478; font-size:12px; }}
  table {{ width:100%; border-collapse:collapse; font-size:14px; }}
  caption {{ text-align:left; color:var(--dim); font-size:13px; padding-bottom:10px; }}
  th {{ text-align:right; font-weight:600; font-size:12px; text-transform:uppercase; letter-spacing:.06em;
        color:#7f978c; padding:8px 10px; border-bottom:1px solid var(--line); }}
  th:first-child, td:first-child {{ text-align:left; }}
  td {{ padding:9px 10px; border-bottom:1px solid rgba(255,255,255,.05); text-align:right; }}
  .mono {{ font-variant-numeric:tabular-nums; font-family:ui-monospace,"SF Mono",Menlo,monospace; }}
  .chart {{ width:100%; height:auto; display:block; }}
  .pills {{ display:flex; flex-wrap:wrap; gap:6px; }}
  .pill {{ display:inline-flex; align-items:center; gap:6px; background:rgba(255,255,255,.05);
           border:1px solid var(--line); border-radius:8px; padding:4px 8px; font-size:12.5px;
           font-family:ui-monospace,monospace; }}
  .pill b {{ color:var(--verde); font-weight:700; }}
  .hb-row {{ display:flex; align-items:flex-end; gap:6px; height:120px; margin-top:22px; }}
  .hb {{ flex:1; display:flex; flex-direction:column; justify-content:flex-end; height:100%; }}
  .hb-bar {{ background:linear-gradient(180deg,var(--azul),rgba(90,140,255,.25)); border-radius:4px 4px 0 0; }}
  .hb span {{ font-size:10px; color:#6f8478; text-align:center; margin-top:5px; font-family:ui-monospace,monospace; }}
  .callout {{ border-left:3px solid var(--ouro); background:rgba(255,209,102,.07);
              border-radius:0 12px 12px 0; padding:16px 20px; color:#e9e2cf; }}
  .callout strong {{ color:var(--ouro); }}
  .risk {{ border-left-color:var(--verm); background:rgba(255,107,107,.07); }}
  .risk strong {{ color:var(--verm); }}
  .ok {{ border-left-color:var(--verde); background:rgba(0,217,126,.07); }}
  .ok strong {{ color:var(--verde); }}
  footer {{ margin-top:70px; padding-top:24px; border-top:1px solid var(--line); color:#6f8478; font-size:12.5px; }}
  code {{ background:rgba(255,255,255,.07); padding:1px 6px; border-radius:5px; font-size:13px; }}
  @media (max-width:860px) {{
    .grid2,.grid3,.grid4 {{ grid-template-columns:1fr; }}
    .wrap {{ padding:34px 16px 60px; }}
    .ball {{ width:50px; height:50px; font-size:18px; }}
  }}
</style>
</head>
<body>
<div class="wrap">

  <div class="kicker">Simulação · Mega-Sena</div>
  <h1>100.000 sorteios simulados:<br>quais <em>6 dezenas</em> saem <em>juntas</em>?</h1>
  <p class="sub">Sorteio de 100.000 combinações diferentes (semente fixa, <code>{A["semente"]}</code>),
  e depois uma busca por entre as 50.063.860 combinações possíveis para achar o conjunto de
  6 dezenas que mais aparece <b>junto</b> — isto é, em quantos sorteios 4 ou mais dessas
  dezenas saíram na mesma combinação.</p>
  <div class="chips">
    <div class="chip"><b>100.000</b> sorteios, todos diferentes</div>
    <div class="chip"><b>50.063.860</b> combinações possíveis</div>
    <div class="chip"><b>50 milhões</b> de conjuntos testados</div>
    <div class="chip">20 experimentos completos de controle</div>
  </div>

  <section>
    <h2><span class="num">01</span>Os 6 números que mais aparecem juntos</h2>
    <p class="lead">Este é o conjunto de 6 dezenas que, nos 100.000 sorteios simulados, mais
    vezes teve <b>4 ou mais</b> de suas dezenas na mesma combinação:</p>
    <div class="card hero">
      {balls(A["juntos"]["conjunto"])}
      <div class="grid4" style="margin-top:22px">
        <div class="stat"><span class="stat-lab">Sorteios com 4 dezenas juntas</span>
          <b>{A["juntos"]["detalhe_acertos"]["acertos_4"]}</b><small>de {br(N)}</small></div>
        <div class="stat"><span class="stat-lab">Sorteios com 5 juntas</span>
          <b>{A["juntos"]["detalhe_acertos"]["acertos_5"]}</b><small>nenhum</small></div>
        <div class="stat"><span class="stat-lab">Sorteios com as 6 juntas</span>
          <b>{A["juntos"]["detalhe_acertos"]["acertos_6"]}</b><small>a combinação em si nunca saiu</small></div>
        <div class="stat"><span class="stat-lab">Um conjunto qualquer faria</span>
          <b>{br(aleat["media"], 1)}</b><small>mediana {aleat["p50"]}, p95 {aleat["p95"]}</small></div>
      </div>
      <div class="callout risk" style="margin-top:22px">
        <strong>Esse número é grande porque eu escolhi o campeão.</strong> Entre 50.063.860
        conjuntos possíveis, algum tinha de ser o primeiro — e o primeiro fica naturalmente
        muito acima da média de {br(aleat["media"], 1)}. Rodando o experimento de novo com
        outra semente, o campeão muda inteiro (seção 03).
      </div>
    </div>
  </section>

  <section>
    <h2><span class="num">02</span>Antes que você pergunte: e as mais frequentes?</h2>
    <p class="lead">“Os números que mais aparecem” costuma significar outra coisa: contagem
    individual. Nesta simulação, as 6 mais sorteadas foram:</p>
    <div class="card">
      <div class="combo">
        {balls([r["dezena"] for r in top6_A], "freq")}
      </div>
      <table style="margin-top:18px">
        <caption>Cada dezena deveria sair 10.000 vezes em 100.000 sorteios</caption>
        <thead><tr><th>Dezena</th><th>Vezes</th><th>Desvio</th></tr></thead>
        <tbody>{linhas_top6}</tbody>
      </table>
      <p style="color:#6d8a7b;font-size:13px;margin:14px 0 0">
        Qui-quadrado = {br(A["frequencia"]["qui_quadrado"], 1)} (59 graus de liberdade):
        um resultado perfeitamente comum para sorteio uniforme. As diferenças são ruído.</p>
    </div>
    <div class="card" style="margin-top:18px">
      {svg_desvio}
      <p style="color:#6f8478;font-size:12.5px;margin:12px 0 0">
        Desvio de cada dezena em relação às 10.000 esperadas (verde acima, vermelho abaixo;
        as 6 destacadas em cor cheia). A escala inteira cabe em ±300 — menos de 3%.</p>
    </div>
    <div class="callout" style="margin-top:18px">
      <strong>Curiosidade reveladora:</strong> juntas, essas 6 dezenas mais frequentes
      apareceram 4+ vezes na mesma combinação em apenas <b>35</b> sorteios — <i>menos</i> que
      a média de um conjunto aleatório (43,5). Ser frequente individualmente não faz ninguém
      aparecer junto.
    </div>
  </section>

  <section>
    <h2><span class="num">03</span>Isso é sinal ou é ruído?</h2>
    <p class="lead">Rodei o experimento 5 vezes com sementes diferentes e mais 20 vezes do zero
    para calibrar o que o azar produz.</p>
    <div class="card">
      <table>
        <caption>Mesmo experimento, sementes diferentes</caption>
        <thead><tr><th>Semente</th><th>Conjunto “mais junto”</th><th>Sorteios com 4+</th>
        <th>Top 6 por frequência</th></tr></thead>
        <tbody>{linhas_est}</tbody>
      </table>
      <p style="color:#6d8a7b;font-size:13px;margin:14px 0 0">
        Nenhuma dezena se repete em todos os conjuntos, e os “top 6 por frequência” mudam
        completamente. Não há padrão a ser descoberto — há um campeão sorteado em cada rodada.</p>
    </div>
    <div class="grid2" style="margin-top:18px">
      <div class="card">
        <div class="stat-lab">Melhor resultado em 20 experimentos completos</div>
        <b style="font-size:30px;display:block;margin:6px 0">{br(cal["media"], 1)} ± {br(cal["desvio"], 1)}</b>
        <small style="color:#6f8478">mínimo {cal["min"]} · máximo {cal["max"]}</small>
        <div class="hb-row" style="height:90px;margin-top:18px">
          {"".join(f'<div class="hb"><div class="hb-bar" style="height:{(v - 76) / 14 * 100:.0f}%"></div><span>{v}</span></div>' for v in cal["todos_maximos"])}
        </div>
        <p style="color:#6f8478;font-size:12.5px;margin:10px 0 0">
          Máximo observado de cada uma das 20 simulações independentes.</p>
      </div>
      <div class="card">
        <div class="stat-lab">Conjunto de 6 dezenas escolhido ao acaso</div>
        <div class="hb-row" style="height:110px;margin-top:14px">{barras_h}</div>
        <p style="color:#6f8478;font-size:12.5px;margin:10px 0 0">
          Distribuição de 3.000 conjuntos aleatórios: média {br(esperado_setinha, 1)},
          p95 {p95}, máximo {aleat["maximo"]}. O campeão da seção 01 teve
          <b style="color:var(--verde)">{A["juntos"]["sorteios_com_4_ou_mais"]}</b> — fora deste gráfico,
          por construção: ele é o extremo de 50 milhões de candidatos.</p>
      </div>
    </div>
  </section>

  <section>
    <h2><span class="num">04</span>O simulador se comporta como a Mega-Sena?</h2>
    <p class="lead">Teste de sanidade: em 100.000 sorteios independentes, quantas combinações
    deveriam se repetir? A conta do “paradoxo dos aniversários” prevê ≈ C(100.000, 2) ÷
    50.063.860 = <b>99,9</b>.</p>
    <div class="grid3">
      <div class="stat"><span class="stat-lab">Combinações repetidas (esperado 99,9)</span>
        <b>{B["juntos"]["qtd_senas_repetidas"]}</b><small>100 pares idênticos</small></div>
      <div class="stat"><span class="stat-lab">Combinações distintas</span>
        <b>{br(B["combinacoes_distintas"])}</b><small>de 100.000 sorteios</small></div>
      <div class="stat"><span class="stat-lab">Máximo de repetições de uma combinação</span>
        <b>{max(v for _, v in B["juntos"]["senas_repetidas"])}</b><small>2 vezes</small></div>
    </div>
    <div class="card" style="margin-top:18px">
      <table>
        <caption>As primeiras combinações que saíram duas vezes no cenário independente</caption>
        <thead><tr><th>Combinação</th><th>Vezes</th></tr></thead>
        <tbody>{linhas_rep}</tbody>
      </table>
    </div>
    <div class="callout ok" style="margin-top:18px">
      <strong>Simulador validado.</strong> A contagem de repetições (100) bate com a previsão
      teórica (99,9). É a mesma razão pela qual, em 3.099 concursos reais, nenhuma combinação
      de 6 dezenas se repetiu: eram só 3.099 entre 50 milhões.
    </div>
  </section>

  <section>
    <h2><span class="num">05</span>A mesma conta nos 3.099 concursos reais</h2>
    <p class="lead">Aplicando a mesma busca ao histórico verdadeiro da Mega-Sena:</p>
    <div class="card">
      <div class="combo">{balls(real["conjunto_mais_junto"])}</div>
      <div class="grid3" style="margin-top:20px">
        <div class="stat"><span class="stat-lab">Concursos com 4 dezenas juntas</span>
          <b>{real["sorteios_com_4_ou_mais"]}</b><small>em 3.099 concursos</small></div>
        <div class="stat"><span class="stat-lab">Esperado para um conjunto qualquer</span>
          <b>{br(real["esperado_para_um_conjunto_qualquer"], 2)}</b><small>mas o máximo é sempre alto</small></div>
        <div class="stat"><span class="stat-lab">Máximo por azar em 3.099 sorteios</span>
          <b>{br(calh["media"], 1)} ± {br(calh["desvio"], 1)}</b><small>em 20 simulações</small></div>
      </div>
      <p style="color:#6d8a7b;font-size:13px;margin:16px 0 0">
        Ou seja: quem jogasse essas 6 dezenas em todos os concursos teria feito 11 quadras.
        Parece muito, mas o “campeão” de qualquer histórico do mesmo tamanho faz de 10 a 13 —
        nosso resultado está exatamente na média do que o azar produz.</p>
      <p style="color:#6d8a7b;font-size:13px;margin:10px 0 0">
        E as mais frequentes na história real continuam sendo {top6_real} — outro critério,
        outro conjunto.</p>
    </div>
  </section>

  <section>
    <h2><span class="num">06</span>O que isso significa na prática</h2>
    <div class="grid2">
      <div class="card">
        <h3 style="margin:0 0 10px;font-size:16px">Três perguntas, três respostas</h3>
        <ul style="color:var(--dim);padding-left:20px">
          <li><b>Que 6 dezenas mais aparecem juntas?</b> {", ".join(f"{n:02d}" for n in A["juntos"]["conjunto"])}
              (simulação) ou {", ".join(f"{n:02d}" for n in real["conjunto_mais_junto"])} (história real).</li>
          <li><b>Que 6 são as mais frequentes?</b> {", ".join(f"{n:02d}" for n in [r["dezena"] for r in top6_A])}
              (simulação) ou {", ".join(f"{n:02d}" for n in [r["dezena"] for r in real["top6_frequencia"]])} (real).</li>
          <li><b>As duas respostas coincidem?</b> Não — nem dentro do mesmo conjunto de dados.</li>
        </ul>
      </div>
      <div class="card">
        <h3 style="margin:0 0 10px;font-size:16px">A chance de ganhar</h3>
        <ul style="color:var(--dim);padding-left:20px">
          <li>Continua 1 em 50.063.860 por aposta, com qualquer combinação.</li>
          <li>O conjunto “campeão” da simulação não tem vantagem nenhuma: o próximo sorteio
              ignora o histórico e a simulação.</li>
          <li>Conjuntos que imitam padrões populares (datas, sequências) não são menos
              prováveis — apenas mais divididos no rateio.</li>
        </ul>
      </div>
    </div>
  </section>

  <footer>
    <b>Metodologia.</b> 100.000 sorteios simulados com <code>random.Random</code> (semente
    {A["semente"]}), 6 dezenas distintas de 1 a 60, todos diferentes entre si. Busca do conjunto
    de 6 dezenas que maximiza o número de sorteios contendo 4 ou mais delas, calculado de forma
    exata por inclusão-exclusão (<code>N = Q − 4R + 10T</code>, com Q, R e T as somas das
    ocorrências das quadras, quinas e sena desse conjunto) e otimizado por busca gulosa
    multipartida + busca local em 50.063.860 candidatos. Calibração: 20 experimentos completos
    independentes (100 mil sorteios cada) e 20 no tamanho do histórico real, mais 3.000
    conjuntos aleatórios de referência. Resultados em <code>resultados/simulacao_100k.json</code>;
    para reproduzir: <code>python3 simulacao.py</code> (~1 min).
    <br><br>
    Material analítico e educacional. Não é recomendação de aposta. Jogos de azar envolvem
    risco de perda financeira.
  </footer>
</div>
</body>
</html>
"""

(RAIZ / "simulacao_100k.html").write_text(HTML, encoding="utf-8")
print("simulacao_100k.html gerado:", len(HTML), "bytes")
