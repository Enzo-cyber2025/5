#!/usr/bin/env python3
"""Gera relatorio.html (autocontido) a partir de resultados/resumo.json."""
from __future__ import annotations

import html
import json
from pathlib import Path

RAIZ = Path(__file__).resolve().parent


def br(valor, casas=0):
    """Formata número no padrão brasileiro (vírgula decimal, ponto de milhar)."""
    txt = f"{valor:,.{casas}f}"
    return txt.replace(",", "\x00").replace(".", ",").replace("\x00", ".")

d = json.loads((RAIZ / "resultados" / "resumo.json").read_text(encoding="utf-8"))

freq = d["frequencia"]
dezenas = freq["dezenas"]
N = freq["total_sorteios"]
esperado = freq["esperado_por_dezena"]
combo = d["combinacao_top"]
subs = d["subconjuntos"]
pad = d["padroes"]
est = d["estabilidade"]
bt = d["backtest_estrategias"]
mc = d["monte_carlo"]
prem = d["premios"]
temporal = d["temporal"]

por_num = {r["dezena"]: r for r in dezenas}
ranking = sorted(dezenas, key=lambda r: -r["frequencia"])
top6 = combo["combinacao"]
top6_set = set(top6)

# --------------------------------------------------------------------------- #
# gráfico de barras das 60 dezenas
# --------------------------------------------------------------------------- #
W, H = 1060, 330
LARG = 13
GAP = (W - 60 * LARG) / 61
minv = min(r["frequencia"] for r in dezenas)
maxv = max(r["frequencia"] for r in dezenas)
base = H - 34
altura_max = base - 46
TOPO_EIXO = 400  # eixo começa em zero; 400 dá folga acima do recorde de 365
to_y = lambda v: base - v / TOPO_EIXO * (altura_max - 10)

barras = []
for i, r in enumerate(sorted(dezenas, key=lambda r: r["dezena"])):
    x = GAP + i * (LARG + GAP)
    y = to_y(r["frequencia"])
    h = base - y
    emfoco = r["dezena"] in top6_set
    cor = "#00d97e" if emfoco else "#1f6f52"
    barras.append(
        f'<g><rect x="{x:.1f}" y="{y:.1f}" width="{LARG}" height="{h:.1f}" rx="2" fill="{cor}"/>'
        f'<text x="{x + LARG/2:.1f}" y="{base + 13}" font-size="8.5" fill="#7d8f86" '
        f'transform="rotate(-90 {x + LARG/2:.1f} {base + 13})" '
        f'text-anchor="end">{r["dezena"]:02d}</text></g>'
    )
y_exp = to_y(esperado)
linha_esperado = (
    f'<line x1="0" x2="{W}" y1="{y_exp:.1f}" y2="{y_exp:.1f}" stroke="#ffd166" '
    f'stroke-width="1.4" stroke-dasharray="6 5"/>'
    f'<text x="{W - 4}" y="{y_exp - 7:.1f}" font-size="11" fill="#ffd166" text-anchor="end">'
    f'esperado por sorteio justo: {br(esperado, 1)}</text>'
)
svg_barras = (
    f'<svg viewBox="0 0 {W} {H}" class="chart" role="img" '
    f'aria-label="Frequência de cada dezena em 3.099 sorteios">{linha_esperado}{"".join(barras)}</svg>'
)

# --------------------------------------------------------------------------- #
# heatmap 1..60
# --------------------------------------------------------------------------- #
celulas = []
for n in range(1, 61):
    r = por_num[n]
    t = (r["frequencia"] - minv) / (maxv - minv)
    # verde quente para alta frequência, azul frio para baixa
    if t >= 0.5:
        k = (t - 0.5) / 0.5
        fundo = f"rgba(0,217,126,{0.10 + 0.55 * k:.2f})"
    else:
        k = (0.5 - t) / 0.5
        fundo = f"rgba(90,140,255,{0.08 + 0.30 * k:.2f})"
    borda = "1px solid rgba(0,217,126,.9)" if n in top6_set else "1px solid rgba(255,255,255,.07)"
    celulas.append(
        f'<div class="cel" style="background:{fundo};border:{borda}">'
        f'<span class="cel-n">{n:02d}</span>'
        f'<span class="cel-v">{r["frequencia"]}</span>'
        f'<span class="cel-z">z {br(r["z"], 2)}</span></div>'
    )

# --------------------------------------------------------------------------- #
# tabelas
# --------------------------------------------------------------------------- #
def tabela_freq(lista, titulo):
    linhas = "".join(
        f'<tr><td class="mono">{r["dezena"]:02d}</td><td class="mono">{r["frequencia"]}</td>'
        f'<td class="mono">{br(r["percentual"], 2)}%</td>'
        f'<td class="mono {"pos" if r["z"] > 0 else "neg"}">{("+" if r["z"] > 0 else "") + br(r["z"], 2)}</td>'
        f'<td class="mono">{br(r["p_bilateral"], 4)}</td>'
        f'<td class="mono">{r["atraso_atual"]}</td>'
        f'<td class="mono">{r["maior_atraso"]}</td></tr>'
        for r in lista
    )
    return (
        f'<table><caption>{titulo}</caption><thead><tr><th>Dezena</th><th>Vezes</th>'
        f"<th>% do total</th><th>z</th><th>p (bilateral)</th><th>Atraso atual</th>"
        f"<th>Maior atraso</th></tr></thead><tbody>{linhas}</tbody></table>"
    )


tabela_top = tabela_freq(ranking[:12], "As 12 dezenas mais sorteadas")
tabela_bottom = tabela_freq(ranking[-12:], "As 12 dezenas menos sorteadas")


def linhas_subconjunto(k, nome):
    dados = subs[str(k)]
    tops = "".join(
        f'<span class="pill">{"-".join(f"{x:02d}" for x in item["dezenas"])}'
        f'<b>{item["ocorrencias"]}×</b></span>'
        for item in dados["top"][:5]
    )
    return f"""
    <tr>
      <td>{nome}</td>
      <td class="mono">{br(dados["combinacoes_observadas"])}</td>
      <td class="mono">{dados["maximo_ocorrencias"]}×</td>
      <td class="mono">{dados["qtd_empatadas_no_maximo"]}</td>
      <td class="mono">{br(dados["ocorrencias_esperadas_por_combinacao"], 4 if dados["ocorrencias_esperadas_por_combinacao"] < 0.01 else 2)}</td>
      <td class="mono">{br(dados["qtd_esperada_com_essa_contagem_por_azar"], 1)}</td>
      <td><div class="pills">{tops}</div></td>
    </tr>"""


tabela_combos = "".join(
    [
        linhas_subconjunto(2, "Pares"),
        linhas_subconjunto(3, "Ternos"),
        linhas_subconjunto(4, "Quadras"),
        linhas_subconjunto(5, "Quinas"),
    ]
)

acertos_combo = "".join(
    f'<div class="mini"><b>{qtd}</b><span>sorteios com {k} acerto{"s" if k != 1 else ""}</span></div>'
    for k, qtd in combo["distribuicao_de_acertos_se_jogada_em_todos_os_concursos"]
)

mc_rows = "".join(
    f'<tr><td>{nome}</td><td class="mono">{mc[str(k)]["observado"]}×</td>'
    f'<td class="mono">{br(mc[str(k)]["media_simulada"], 2)}×</td>'
    f'<td class="mono">{mc[str(k)]["p95_simulado"]}×</td>'
    f'<td class="mono {"pos" if mc[str(k)]["p_valor"] > 0.05 else "neg"}">'
    f'{br(mc[str(k)]["p_valor"], 3)}</td></tr>'
    for k, nome in ((2, "Par mais repetido"), (3, "Terno mais repetido"), (4, "Quadra mais repetida"))
)

bt_rows = "".join(
    f'<tr><td>{nome.replace("_", " ").replace("6 ", "6 ").capitalize()}</td>'
    f'<td class="mono">{br(v["media_acertos"], 4)}</td>'
    f'<td class="mono">0,6000</td>'
    f'<td class="mono {"pos" if v["z"] > 0 else "neg"}">{br(v["z"], 2)}</td>'
    f'<td class="mono">{v["melhor_resultado"]} acerto{"s" if v["melhor_resultado"] != 1 else ""}</td></tr>'
    for nome, v in bt.items()
)

lideres = " ".join(f'<span class="pill">{l:02d}</span>' for l in est["lider_de_cada_bloco_de_500"])

blocos_html = "".join(
    f'<tr><td>{b["de"]} → {b["ate"]}</td><td class="mono">{br(b["n"])}</td>'
    f'<td class="mono"><span class="pill">{b["lider"]:02d}<b>{b["contagens_top6"][0]}×</b></span></td>'
    f'<td><div class="pills">'
    + "".join(f'<span class="pill">{d:02d}</span>' for d in b["top6"])
    + f'</div></td></tr>'
    for b in temporal["blocos_de_500"]
)

# histograma da soma
hist = pad["soma"]["histograma"]
hmax = max(v for _, v in hist)
barras_soma = "".join(
    f'<div class="hb"><div class="hb-bar" style="height:{v / hmax * 100:.1f}%" '
    f'title="{k}–{k+19}: {v} sorteios"></div><span>{k}</span></div>'
    for k, v in hist
)

stats_padroes = [
    ("Soma média das 6 dezenas", f'{br(pad["soma"]["media"], 1)}', f'esperado {pad["soma"]["esperado_uniforme"]:.0f}'),
    ("Soma mediana", f'{br(pad["soma"]["mediana"], 0)}', "50% dos sorteios entre 155 e 211"),
    ("Amplitude média (maior − menor)", f'{br(pad["amplitude"]["media"], 1)}', f'mínima {pad["amplitude"]["min"]}, máxima {pad["amplitude"]["max"]}'),
    ("Sorteios com par consecutivo", f'42,01%', f'{br(pad["consecutivos"]["sorteios_com_ao_menos_um_par_consecutivo"])} de {br(N)}'),
    ("Média de dezenas pares", f'{br(pad["pares_impares"]["media_pares"], 2)}', "esperado 3,00"),
    ("Média de dezenas ≤ 31", f'{br(pad["dezenas_ate_31"]["media"], 2)}', "esperado 3,10"),
    ("Sorteios repetindo dezena do anterior", f'{br(pad["repeticao_do_sorteio_anterior"]["media"], 2)} dezenas', "esperado 0,60"),
    ("Sorteios com final repetido (ex.: 12 e 42)", f'80,9%', f'{br(pad["mesmo_final"]["sorteios_com_final_repetido"])} sorteios'),
]
padroes_html = "".join(
    f'<div class="stat"><span class="stat-lab">{lab}</span><b>{val}</b><small>{obs}</small></div>'
    for lab, val, obs in stats_padroes
)

dist_pares = "".join(
    f'<div class="hb"><div class="hb-bar" style="height:{v / max(x for _, x in pad["pares_impares"]["distribuicao"]) * 100:.1f}%"></div>'
    f'<span>{k}</span></div>'
    for k, v in pad["pares_impares"]["distribuicao"]
)

quentes = " ".join(
    f'<span class="pill">{n:02d}<b>{c}×</b></span>' for n, c in combo["quentes_ultimos_100"][:6]
)
frias = " ".join(
    f'<span class="pill">{n:02d}<b>{c}×</b></span>' for n, c in combo["frias_ultimos_100"][:6]
)

combo_str = " · ".join(f"{n:02d}" for n in top6)

HTML = f"""<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Mega-Sena — análise de todos os 3.099 sorteios</title>
<style>
  :root {{
    --bg:#0a1210; --bg2:#0f1b17; --card:#101f1a; --line:rgba(255,255,255,.08);
    --txt:#e8f2ed; --dim:#8ba396; --verde:#00d97e; --verde2:#1f6f52;
    --ouro:#ffd166; --azul:#5a8cff; --verm:#ff6b6b;
  }}
  * {{ box-sizing:border-box; }}
  body {{
    margin:0; background:
      radial-gradient(1100px 600px at 12% -10%, #123326 0%, transparent 60%),
      radial-gradient(900px 500px at 100% 0%, #14283a 0%, transparent 55%),
      var(--bg);
    color:var(--txt); font-family:"Inter",-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;
    line-height:1.55; -webkit-font-smoothing:antialiased;
  }}
  .wrap {{ max-width:1180px; margin:0 auto; padding:56px 24px 90px; }}
  .kicker {{ color:var(--verde); font-size:12.5px; letter-spacing:.16em; text-transform:uppercase; font-weight:600; }}
  h1 {{ font-size:clamp(30px,4.6vw,52px); line-height:1.08; margin:14px 0 12px; letter-spacing:-.02em; }}
  h1 em {{ color:var(--verde); font-style:normal; }}
  .sub {{ color:var(--dim); font-size:17px; max-width:760px; }}
  .chips {{ display:flex; flex-wrap:wrap; gap:10px; margin-top:24px; }}
  .chip {{ background:rgba(255,255,255,.05); border:1px solid var(--line); border-radius:999px;
           padding:8px 14px; font-size:13px; color:var(--dim); }}
  .chip b {{ color:var(--txt); }}
  section {{ margin-top:64px; }}
  h2 {{ font-size:24px; letter-spacing:-.01em; margin:0 0 6px; }}
  h2 .num {{ color:var(--verde); font-variant-numeric:tabular-nums; margin-right:10px; }}
  .lead {{ color:var(--dim); margin:0 0 22px; max-width:840px; }}
  .card {{ background:linear-gradient(180deg,rgba(255,255,255,.045),rgba(255,255,255,.015));
           border:1px solid var(--line); border-radius:18px; padding:26px; }}
  .hero {{ border-color:rgba(0,217,126,.35);
           background:linear-gradient(160deg,rgba(0,217,126,.10),rgba(0,217,126,.02) 55%,transparent); }}
  .hero .combo {{ display:flex; flex-wrap:wrap; gap:12px; margin:20px 0 8px; }}
  .ball {{ width:62px; height:62px; border-radius:50%; display:grid; place-items:center;
           font-size:22px; font-weight:700; font-variant-numeric:tabular-nums;
           background:radial-gradient(circle at 32% 26%, #38f5a6, #00a862 62%, #046e43);
           color:#04170f; box-shadow:0 10px 26px rgba(0,217,126,.24), inset 0 -3px 8px rgba(0,0,0,.25); }}
  .hero p {{ color:var(--dim); margin:6px 0 0; }}
  .grid2 {{ display:grid; grid-template-columns:1fr 1fr; gap:18px; }}
  .grid3 {{ display:grid; grid-template-columns:repeat(3,1fr); gap:14px; }}
  .stat {{ background:rgba(255,255,255,.035); border:1px solid var(--line); border-radius:14px; padding:16px; }}
  .stat-lab {{ display:block; color:var(--dim); font-size:12.5px; }}
  .stat b {{ display:block; font-size:24px; margin:6px 0 2px; font-variant-numeric:tabular-nums; }}
  .stat small {{ color:#6f8478; font-size:12px; }}
  table {{ width:100%; border-collapse:collapse; font-size:14px; }}
  caption {{ text-align:left; color:var(--dim); font-size:13px; padding-bottom:10px; }}
  th {{ text-align:right; font-weight:600; font-size:12px; text-transform:uppercase;
        letter-spacing:.06em; color:#7f978c; padding:8px 10px; border-bottom:1px solid var(--line); }}
  th:first-child, td:first-child {{ text-align:left; }}
  td {{ padding:9px 10px; border-bottom:1px solid rgba(255,255,255,.05); text-align:right; }}
  tbody tr:hover {{ background:rgba(255,255,255,.03); }}
  .mono {{ font-variant-numeric:tabular-nums; font-family:ui-monospace,"SF Mono",Menlo,monospace; }}
  .pos {{ color:var(--verde); }} .neg {{ color:var(--verm); }}
  .chart {{ width:100%; height:auto; display:block; }}
  .heat {{ display:grid; grid-template-columns:repeat(10,1fr); gap:7px; }}
  .cel {{ border-radius:11px; padding:9px 8px; display:flex; flex-direction:column; gap:1px; }}
  .cel-n {{ font-size:12px; color:#a9c2b5; font-family:ui-monospace,monospace; }}
  .cel-v {{ font-size:19px; font-weight:700; font-variant-numeric:tabular-nums; }}
  .cel-z {{ font-size:10.5px; color:#8fb0a0; font-family:ui-monospace,monospace; }}
  .pills {{ display:flex; flex-wrap:wrap; gap:6px; justify-content:flex-start; }}
  .pill {{ display:inline-flex; align-items:center; gap:7px; background:rgba(255,255,255,.05);
           border:1px solid var(--line); border-radius:8px; padding:5px 9px; font-size:12.5px;
           font-family:ui-monospace,monospace; }}
  .pill b {{ color:var(--verde); font-weight:700; }}
  .mini {{ background:rgba(255,255,255,.035); border:1px solid var(--line); border-radius:12px;
           padding:12px 14px; }}
  .mini b {{ font-size:22px; font-variant-numeric:tabular-nums; display:block; }}
  .mini span {{ color:var(--dim); font-size:12.5px; }}
  .callout {{ border-left:3px solid var(--ouro); background:rgba(255,209,102,.07);
              border-radius:0 12px 12px 0; padding:16px 20px; color:#e9e2cf; }}
  .callout strong {{ color:var(--ouro); }}
  .risk {{ border-left-color:var(--verm); background:rgba(255,107,107,.07); }}
  .risk strong {{ color:var(--verm); }}
  .hb-row {{ display:flex; align-items:flex-end; gap:8px; height:110px; margin-top:14px; }}
  .hb {{ flex:1; display:flex; flex-direction:column; justify-content:flex-end; height:100%; }}
  .hb-bar {{ background:linear-gradient(180deg,var(--verde),rgba(0,217,126,.22)); border-radius:4px 4px 0 0; }}
  .hb span {{ font-size:10px; color:#6f8478; text-align:center; margin-top:5px; font-family:ui-monospace,monospace; }}
  footer {{ margin-top:70px; padding-top:24px; border-top:1px solid var(--line); color:#6f8478; font-size:12.5px; }}
  ul {{ color:var(--dim); padding-left:20px; }}
  li {{ margin:5px 0; }}
  code {{ background:rgba(255,255,255,.07); padding:1px 6px; border-radius:5px; font-size:13px; }}
  @media (max-width:860px) {{
    .grid2, .grid3 {{ grid-template-columns:1fr; }}
    .heat {{ grid-template-columns:repeat(6,1fr); }}
    .wrap {{ padding:34px 16px 60px; }}
  }}
</style>
</head>
<body>
<div class="wrap">

  <div class="kicker">Mega-Sena · histórico completo</div>
  <h1>O que <em>3.099 sorteios</em> dizem sobre<br>os números que mais saem</h1>
  <p class="sub">Análise de todos os concursos da Mega-Sena, do nº 1 (11/03/1996) ao nº 3.099
  (15/12/2026): 18.594 dezenas sorteadas. Frequências, combinações repetidas, padrões
  estruturais e — o mais importante — quanto disso é apenas azar.</p>
  <div class="chips">
    <div class="chip"><b>3.099</b> concursos</div>
    <div class="chip"><b>18.594</b> dezenas</div>
    <div class="chip"><b>3.099</b> combinações exatas, <b>nenhuma repetida</b></div>
    <div class="chip">dados validados em <b>2 fontes independentes</b></div>
  </div>

  <section>
    <h2><span class="num">01</span>A combinação que mais apareceu</h2>
    <p class="lead">Somando as seis dezenas mais frequentes de todo o histórico, a “combinação
    dos números que mais saem” é esta. Ela reúne <b>11,06% de todas as bolas sorteadas</b>
    (o esperado por sorteio justo seria 10%).</p>
    <div class="card hero">
      <div class="combo">
        {"".join(f'<div class="ball">{n:02d}</div>' for n in top6)}
      </div>
      <p>05 sai em média 1 a cada 9,2 sorteios, 27 a cada 9,3 e 10 a cada 8,5.</p>
      <div class="grid3" style="margin-top:22px">
        <div class="stat"><span class="stat-lab">Vezes que estas 6 saíram juntas</span><b>0</b>
          <small>em 3.099 concursos</small></div>
        <div class="stat"><span class="stat-lab">Acertos por sorteio se você jogasse sempre ela</span>
          <b>{br(combo["acertos_esperados_por_sorteio_por_azar"], 3)}</b><small>o azar entrega 0,600</small></div>
        <div class="stat"><span class="stat-lab">Chance dela sair em cada sorteio</span>
          <b>1 em 50.063.860</b><small>a mesma de qualquer outra combinação</small></div>
      </div>
      <div style="margin-top:22px">
        <div class="stat-lab" style="margin-bottom:10px">Desempenho histórico real desta combinação, concurso por concurso:</div>
        <div class="grid3">{acertos_combo}</div>
      </div>
      <p style="margin-top:18px">Ou seja: em 3.099 sorteios ela deu no máximo <b>3 acertos</b>
      (52 vezes) e nunca chegou a 4. Uma combinação aleatória teria o mesmo destino.</p>
    </div>
  </section>

  <section>
    <h2><span class="num">02</span>Frequência de cada dezena</h2>
    <p class="lead">Cada dezena deveria sair 309,9 vezes. A dezena <b>10</b> lidera com 365
    (+55), e a <b>26</b> é a lanterninha com 250 (−60). A linha amarela é o valor esperado
    num sorteio perfeitamente justo.</p>
    <div class="card">
      {svg_barras}
      <p style="color:#6f8478;font-size:12.5px;margin:12px 0 0">
        Eixo vertical começando em zero — de propósito. As barras parecem quase iguais porque
        as frequências quase são: a dezena mais sorteada saiu 46% mais vezes que a menos sorteada,
        num universo de 60 dezenas.</p>
    </div>
    <div class="card" style="margin-top:18px">
      <div class="heat">{"".join(celulas)}</div>
      <p style="color:#6f8478;font-size:12.5px;margin:14px 0 0">
        Mapa das 60 dezenas — verde = acima da média, azul = abaixo. Borda destacada: as 6 do topo.</p>
    </div>
    <div class="grid2" style="margin-top:18px">
      <div class="card">{tabela_top}</div>
      <div class="card">{tabela_bottom}</div>
    </div>
    <div class="callout" style="margin-top:18px">
      <strong>Cuidado com o ranking.</strong> A dezena 10 tem z = +3,30 — mas são 60 dezenas
      testadas ao mesmo tempo, e a chance de ao menos uma delas passar de z = 3,3 por puro azar
      é alta. Depois de corrigir por essas 60 comparações, nenhuma dezena é estatisticamente
      anômala. E o teste que importa: as líderes de cada bloco de 500 sorteios foram
      {lideres} — ninguém se repete de forma consistente.
    </div>
  </section>

  <section>
    <h2><span class="num">03</span>As combinações que mais se repetiram</h2>
    <p class="lead">A pergunta “qual combinação saiu mais vezes” tem três respostas possíveis.
    Nenhuma delas é 6 dezenas: <b>nenhuma combinação completa se repetiu em 3.099 sorteios</b>.
    O que se repete são pedaços.</p>
    <div class="card">
      <table>
        <thead><tr><th>Tamanho</th><th>Combinações vistas</th><th>Máximo</th><th>Empatadas no máximo</th>
        <th>Esperado por combinação</th><th>Quantas se esperaria com esse máximo (azar)</th><th>As mais repetidas</th></tr></thead>
        <tbody>{tabela_combos}</tbody>
      </table>
    </div>
    <div class="callout" style="margin-top:18px">
      <strong>As campeãs:</strong> os pares <b>05-27</b> e <b>36-53</b> saíram 43 vezes cada;
      os ternos <b>04-17-52</b>, <b>04-27-52</b>, <b>04-28-30</b>, <b>09-41-49</b> e outros dez
      saíram 8 vezes; e as quadras <b>02-13-41-53</b>, <b>04-18-21-38</b>, <b>08-09-25-41</b>,
      <b>30-38-46-59</b> e <b>36-53-55-60</b> saíram 4 vezes. Em todos os casos, houve
      empate — e o número de combinações empatadas é exatamente o que o azar produz.
    </div>
    <div class="card" style="margin-top:18px">
      <table>
        <caption>Simulação de 4.000 históricos falsos de 3.099 sorteios: qual seria o máximo por azar?</caption>
        <thead><tr><th>Estatística</th><th>Observado</th><th>Média simulada</th><th>Percentil 95</th><th>p-valor</th></tr></thead>
        <tbody>{mc_rows}</tbody>
      </table>
      <p style="color:#6d8a7b;font-size:13px;margin:14px 0 0">
        O “par mais repetido” da história (43×) é <b>menos</b> repetido que a média simulada
        (45,2×). Não há excesso de repetição em nenhum nível — apenas a repetição esperada.</p>
    </div>
  </section>

  <section>
    <h2><span class="num">04</span>Padrões estruturais dos sorteios</h2>
    <p class="lead">Soma, paridade, primos, números consecutivos, repetição do sorteio anterior.
    Tudo dentro do previsto por um sorteio uniforme.</p>
    <div class="grid3">{padroes_html}</div>
    <div class="grid2" style="margin-top:18px">
      <div class="card">
        <caption style="font-size:13px;color:var(--dim)">Distribuição da soma das 6 dezenas (em faixas de 20)</caption>
        <div class="hb-row">{barras_soma}</div>
      </div>
      <div class="card">
        <caption style="font-size:13px;color:var(--dim)">Quantidade de dezenas pares por sorteio</caption>
        <div class="hb-row">{dist_pares}</div>
      </div>
    </div>
  </section>

  <section>
    <h2><span class="num">05</span>Isso serve para prever o próximo sorteio?</h2>
    <p class="lead">Teste direto: apostar nas 6 mais quentes, nas 6 mais frias e nas 6 mais
    atrasadas, janela móvel de 500 sorteios, avaliadas nos últimos 2.599 concursos.</p>
    <div class="card">
      <table>
        <thead><tr><th>Estratégia</th><th>Média de acertos</th><th>Azar puro</th><th>z</th><th>Melhor resultado</th></tr></thead>
        <tbody>{bt_rows}</tbody>
      </table>
      <p style="color:#6d8a7b;font-size:13px;margin:14px 0 0">
        As “quentes” entregam 0,6014 acerto por sorteio — indistinguível dos 0,6000 do azar.
        As “atrasadas” ficam <i>abaixo</i>: a falácia do apostador cobra o preço.</p>
    </div>
    <div class="card" style="margin-top:18px">
      <table>
        <caption>As líderes de cada bloco de 500 sorteios — o topo muda de dono o tempo todo</caption>
        <thead><tr><th>Período</th><th>Sorteios</th><th>Mais sorteada</th><th>As 6 mais sorteadas do bloco</th></tr></thead>
        <tbody>{blocos_html}</tbody>
      </table>
    </div>
    <div class="callout risk" style="margin-top:18px">
      <strong>O desvio existe, mas não persiste.</strong> O qui-quadrado geral é 85,7
      (p ≈ 0,002 em simulação) — o histórico é um pouco mais desigual que o esperado.
      Só que a correlação entre as frequências da 1ª e da 2ª metade é de apenas
      <b>{br(est["correlacao_entre_metades"], 3)}</b> (erro-padrão {br(est["correlacao_erro_padrao"], 2)}),
      ou seja, zero: quem foi quente numa época não tende a continuar quente na seguinte.
      Desvio sem persistência é ruído, e ruído não é previsão.
    </div>
  </section>

  <section>
    <h2><span class="num">06</span>Contexto dos prêmios</h2>
    <div class="grid3">
      <div class="stat"><span class="stat-lab">Concursos sem ganhador da sena</span>
        <b>{br(prem["concursos_sem_ganhador_da_sena"])}</b><small>{br(prem["percentual"], 2)}% do total</small></div>
      <div class="stat"><span class="stat-lab">Média de ganhadores quando há</span>
        <b>{br(prem["media_ganhadores_quando_ha"], 2)}</b><small>por concurso premiado</small></div>
      <div class="stat"><span class="stat-lab">Recorde de ganhadores</span>
        <b>{prem["max_ganhadores"]}</b><small>concurso {br(prem["concurso_com_mais_ganhadores"])}</small></div>
    </div>
    <p class="lead" style="margin-top:18px">Nos últimos 100 sorteios, as mais sorteadas foram
    {quentes} e as menos sorteadas, {frias}. Em 100 sorteios, diferenças assim são normais —
    e não antecipam nada sobre os próximos.</p>
  </section>

  <section>
    <h2><span class="num">07</span>O que fazer com tudo isso</h2>
    <div class="grid2">
      <div class="card">
        <h3 style="margin:0 0 10px;font-size:16px">O que a análise mostra</h3>
        <ul>
          <li>Todo sorteio é independente: a chance é sempre 1 em 50.063.860.</li>
          <li>Nenhuma combinação de 6 dezenas se repetiu em 3.099 concursos.</li>
          <li>Pares/ternos/quadras mais repetidos estão na média — ou abaixo dela.</li>
          <li>A única “vantagem” real de uma combinação é <b>menos gente jogando nela</b>:
              isso muda quanto você divide, não se você ganha.</li>
        </ul>
      </div>
      <div class="card">
        <h3 style="margin:0 0 10px;font-size:16px">Se quiser jogar</h3>
        <ul>
          <li>Evite padrões populares (1-2-3-4-5-6, datas, sequências) — não pioram a chance,
              mas aumentam o rateio.</li>
          <li>Jogar sempre a mesma combinação não aumenta a probabilidade.</li>
          <li>Números “atrasados” não estão “devendo” sair.</li>
          <li>Trate como entretenimento com orçamento fixo, nunca como investimento.</li>
        </ul>
      </div>
    </div>
  </section>

  <footer>
    <b>Metodologia.</b> Base: 3.099 concursos (11/03/1996 a 15/12/2026), compilação do
    histórico oficial da Caixa pelo projeto Mundo das Loterias (CC BY 4.0) e conferida
    concurso a concurso contra o projeto senalytics — 3.090 concursos comparados,
    zero divergências. Testes: qui-quadrado de aderência, binomial exato por dezena com
    correção de multiplicidade, análise de subconjuntos (2 a 6 dezenas), simulação Monte Carlo
    de 4.000 históricos falsos, teste de estabilidade entre metades e backtest walk-forward.
    Script reprodutível: <code>analise.py</code> · dados em <code>dados/</code> ·
    tabelas em <code>resultados/</code>.
    <br><br>
    Mega-Sena é operada pela Caixa Econômica Federal. Este material é analítico e educacional,
    não é recomendação de aposta. Jogos de azar envolvem risco de perda financeira.
  </footer>
</div>
</body>
</html>
"""

(RAIZ / "relatorio.html").write_text(HTML, encoding="utf-8")
print("relatorio.html gerado:", len(HTML), "bytes")
