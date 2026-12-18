#!/usr/bin/env python3
"""Assembles a self-contained Kaggle kernel script from the ets2ai package.

The kernel trains the exact same policy (same seed) and writes
model-weights.json + metrics.json to the kernel output directory, so GitHub
Actions can download it via `kaggle kernels output` and run the same quality
gates as the local training job.
"""
import re
from pathlib import Path

HERE = Path(__file__).resolve().parent
PKG = HERE.parent / "ets2ai"
MODULES = ["contract.py", "sim.py", "model.py", "data.py", "train.py",
           "vector_gen.py"]

FOOTER = """

# ---------------------------------------------------------------------------
# Kaggle runner footer (appended by build_kernel.py — do not edit here)
# v0.4.4: treino em FLUXO com o simulador vetorizado — orcamento de AMOSTRAS
# (1 bilhao por padrao, FP32 nas T4; FP64 via ETS2AI_F64=1 com orcamento menor)
# ---------------------------------------------------------------------------
import json as _json
import math as _math
import os as _os
import time as _time
import hashlib as _hashlib

_OUT = _os.environ.get("KAGGLE_WORKING_DIR", ".")
_F64 = _os.environ.get("ETS2AI_F64") == "1"
_DTYPE = np.float64 if _F64 else np.float32
_SAMPLES = int(_os.environ.get("ETS2AI_SAMPLES", "1000000000"))
_MAX_SEC = float(_os.environ.get("ETS2AI_MAX_SECONDS", "10800"))
_BATCH = int(_os.environ.get("ETS2AI_BATCH", "16384" if not _F64 else "1024"))
_EPOCHS = int(_os.environ.get("ETS2AI_EPOCHS", "60"))
_t0k = _time.time()   # orcamento conta do INICIO do processo (setup incluso)
_n_params = (N_IN * HIDDEN[0] + HIDDEN[0]
             + sum(HIDDEN[i] * HIDDEN[i + 1] + HIDDEN[i + 1] for i in range(len(HIDDEN) - 1))
             + HIDDEN[-1] * N_OUT + N_OUT)
print(f"[kaggle] arquitetura {N_IN}-{'-'.join(str(_h) for _h in HIDDEN)}-{N_OUT} "
      f"({_n_params:,} params) | dtype {_DTYPE.__name__} | batch {_BATCH}")
print(f"[kaggle] orcamento: {_SAMPLES:,} amostras em fluxo (unicas) | "
      f"teto {_MAX_SEC/3600:.1f} h")

# ---- AMOSTRAS REAIS (injetadas pelo build) ----
# _REAL_B64 entra aqui (gzip+base64 das colheitas da demo OFICIAL do ETS2).
_real_xy = None
_real_used = 0
try:
    if "_REAL_B64" in dir():
        import base64 as _b64, gzip as _gzip
        _txt = _gzip.decompress(_b64.b64decode(_REAL_B64)).decode("utf-8")
        _rx, _ry = [], []
        for _ln in _txt.splitlines():
            _p = [float(v) for v in _ln.split(",")]
            if len(_p) >= 16:
                _rx.append(_p[:13])
                _ry.append(_p[13:16])
        if _rx:
            _real_xy = (np.asarray(_rx, dtype=np.float32),
                        np.asarray(_ry, dtype=np.float32))
            print(f"[kaggle] AMOSTRAS REAIS do ETS2 demo em uso: "
                  f"{len(_rx):,} linhas (1 lote real a cada 50)")
except Exception as _e:
    print("[kaggle] amostras reais indisponiveis:", _e)

_gpus = []
_TRAIN_GPU = False
try:
    import tensorflow as _tf
    _gpus = _tf.config.list_physical_devices("GPU")
except Exception:
    _tf = None

# ---- cadeia: retoma do checkpoint do dataset ets2ai-checkpoint ----
_cum_prev = 0
_resume_w = None
if _os.environ.get("ETS2AI_RESUME", "1") not in ("0", "false", "0"):
    try:
        print("[kaggle] inputs anexados:", _os.listdir("/kaggle/input"))
    except Exception:
        pass
    import glob as _glob
    _cands = sorted(_glob.glob("/kaggle/input/**/model-weights.json",
                               recursive=True)) \
        + [".cache/checkpoint/model-weights.json"]
    for _w in _cands:
        if _os.path.exists(_w):
            try:
                _m = _json.load(open(_w, encoding="utf-8"))["meta"]
                _cum_prev = int(_m.get("samples", 0) or 0)
                _resume_w = _w
            except Exception:
                pass
            if _resume_w:
                break
if _resume_w:
    print(f"[kaggle] CHECKPOINT: {_resume_w} — retomando de "
          f"{_cum_prev:,} amostras acumuladas")
else:
    # O dataset de checkpoint NAO esta montando (provado por sonda: input
    # vazio) — baixa o checkpoint da release do GitHub. As sessoes da cadeia
    # retomam de onde pararam; se nem isso der, comeca do zero (dados novos
    # de qualquer forma, seed = SEED+1+acumulado).
    try:
        import urllib.request as _urlreq
        _os.makedirs(".cache/checkpoint", exist_ok=True)
        _dst = ".cache/checkpoint/model-weights.json"
        print("[kaggle] baixando checkpoint da release do GitHub...", flush=True)
        _urlreq.urlretrieve(
            "https://github.com/Enzo-cyber2025/5/releases/download/"
            "ets2-ai-v0.4.6/checkpoint-chain.json", _dst)
        _m = _json.load(open(_dst, encoding="utf-8"))["meta"]
        _cum_prev = int(_m.get("samples", 0) or 0)
        _resume_w = _dst
        print(f"[kaggle] CHECKPOINT REMOTO OK: retomando de "
              f"{_cum_prev:,} amostras acumuladas")
    except Exception as _e:
        print(f"[kaggle] sem checkpoint remoto ({_e.__class__.__name__}) "
              f"— comecando do zero (seed fixa do repo)")

if _tf is not None and len(_gpus) >= 1:
    # ---------------- GPU PATH (2x T4, MirroredStrategy, fluxo) ----------------
    if _DTYPE == np.float64:
        _tf.keras.backend.set_floatx("float64")
    print(f"[kaggle] GPU detectada: {len(_gpus)}x {_gpus[0][1]} — "
          f"tf.distribute.MirroredStrategy (todas as GPUs), {_DTYPE.__name__}")
    _total_steps = max(1, _SAMPLES // _BATCH)
    _pi = _tf.constant(_math.pi, _tf.float32)

    class _CosineFloor(_tf.keras.optimizers.schedules.LearningRateSchedule):
        def __init__(self, base, total):
            super().__init__()
            self.base = base
            self.total = total
        def __call__(self, step):
            f = _tf.minimum(_tf.cast(step, _tf.float32) / self.total, 1.0)
            return self.base * (0.05 + 0.95 * 0.5 * (1.0 + _tf.cos(_pi * f)))

    _strategy = _tf.distribute.MirroredStrategy()
    with _strategy.scope():
        _model = _tf.keras.Sequential()
        _model.add(_tf.keras.Input(shape=(N_IN,)))
        for _h in HIDDEN:
            _model.add(_tf.keras.layers.Dense(
                _h, activation="tanh", kernel_initializer="he_normal"))
        _model.add(_tf.keras.layers.Dense(
            N_OUT, activation="linear", kernel_initializer="he_normal"))
        _model.compile(_tf.keras.optimizers.Adam(learning_rate=5e-4), loss="mse")
        # v43: LR agora e atribuido por TEMPO a cada bloco de val (abaixo) —
        # o cosine antigo (_CosineFloor escalado por _SAMPLES=30 bi) nunca
        # anelava porque a sessao e limitada por TEMPO (~11 bi em 11,5 h):
        # o val estacionava acima do resume, o best-val caia na zona de
        # perturbacao do warm restart e o closed-loop colapsava (0% rotas).
        if _resume_w is not None:
            _rl, _rmeta = load_weights(_resume_w)
            for _i, _l in enumerate(_model.layers):
                _l.set_weights((np.asarray(_rl[_i][0], dtype=_DTYPE),
                                np.asarray(_rl[_i][1], dtype=_DTYPE)))
            print(f"[kaggle] pesos restaurados (val anterior "
                  f"{_rmeta.get('final_loss', float('nan')):.5f}); Adam "
                  f"renovado com cosine 5e-4 — warm restart padrao")
    _xva, _yva = val_set(seed=999)
    _t0 = _t0k   # (era _time.time(): nao contava o setup)
    _consumed = 0
    _best_val = float("inf")
    _best_w = None
    _best_key = None       # v43: chave de DIRECAO (finish+dock+faixa)
    _last_val = 0
    _last_probe = -1       # v43: cadencia da sonda closed-loop
    _probe_n = 0
    # +1 fecha o furo do caso-limite: com checkpoint vazio (cum=0) a sessao
    # usaria SEED puro — os MESMOS dados do treino ORIGINAL (v0.4.4). Com
    # SEED+1+cum nenhuma sessao da cadeia jamais colide, nem a primeira.
    _data_seed = SEED + 1 + _cum_prev
    if _resume_w is not None:
        print(f"[kaggle] seed de dados desta sessao: {_data_seed} "
              f"(estradas/caminhoes novos; validacao fixa p/ comparabilidade)")
    _fp = None   # impressao digital do 1o lote: prova que os dados sao novos
    # PIPELINE (opcional, ETS2AI_PIPELINE=1): a CPU gera o proximo lote
    # enquanto a GPU treina. DESLIGADO por padrao — a sessao 3 (pipeline)
    # rendeu 468M contra 11,5B da sessao 2 (sequencial); sequencial e o
    # caminho comprovado ate um canario provar o contrario.
    if _os.environ.get("ETS2AI_PIPELINE", "0") == "1":
        import queue as _queue
        import threading as _threading
        _q = _queue.Queue(maxsize=2)
        _ERR = object()

        def _produce():
            try:
                for _cx, _cy in stream(_data_seed, n_trucks=3072):
                    _q.put((_cx, _cy))
                _q.put(None)
            except BaseException as _e:
                _q.put((_ERR, _e))

        _threading.Thread(target=_produce, daemon=True).start()

        def _chunks():
            while True:
                _item = _q.get()
                if _item is None:
                    return
                if isinstance(_item, tuple) and len(_item) == 2 \
                        and _item[0] is _ERR:
                    raise _item[1]
                yield _item
        print("[kaggle] gerando dados em fluxo e treinando (pipelined)...")
    else:
        def _chunks():
            yield from stream(_data_seed, n_trucks=3072)
        print("[kaggle] gerando dados em fluxo e treinando (sequencial)...")
    _chunk_n = 0
    for _x, _y in _chunks():
        if _consumed >= _SAMPLES or (_time.time() - _t0) > max(60.0, _MAX_SEC - 480):
            break
        _chunk_n += 1
        if _real_xy is not None and _chunk_n % 50 == 0:
            # LOTE REAL: dados colhidos do ETS2 demo OFICIAL (jogo de verdade)
            _idx = np.random.randint(0, len(_real_xy[0]),
                                     size=min(_BATCH, len(_real_xy[0])))
            _model.train_on_batch(_real_xy[0][_idx].astype(_DTYPE),
                                  _real_xy[1][_idx].astype(_DTYPE))
            _real_used += len(_idx)
        if _fp is None:
            _fp = _hashlib.sha256(
                np.ascontiguousarray(_x[:512]).tobytes()
                + np.ascontiguousarray(_y[:512]).tobytes()).hexdigest()[:16]
        for _s0 in range(0, len(_x), _BATCH):
            _mb_x = _x[_s0:_s0 + _BATCH]
            _mb_y = _y[_s0:_s0 + _BATCH]
            if len(_mb_x) < 64:
                continue
            _model.train_on_batch(_mb_x.astype(_DTYPE), _mb_y.astype(_DTYPE))
            _consumed += len(_mb_x)
            if _consumed >= _SAMPLES or (_time.time() - _t0) > max(60.0, _MAX_SEC - 480):
                break
        if _consumed - _last_val >= 20_000_000 or _consumed >= _SAMPLES \
                or (_time.time() - _t0) > max(60.0, _MAX_SEC - 480):
            # v43: cosine pelo TEMPO — de 5e-4 ate 5% ao longo do orcamento
            # REAL (a sessao acaba anelada, o loss fecha e o val volta a
            # baixar do valor do resume).
            _frac = min(max((_time.time() - _t0) / max(60.0, _MAX_SEC), 0.0), 1.0)
            _lr_now = 5e-4 * (0.05 + 0.95 * 0.5 * (1.0 + _math.cos(_math.pi * _frac)))
            try:
                _model.optimizer.learning_rate.assign(_lr_now)
            except Exception:
                try:
                    _model.optimizer.lr = _lr_now
                except Exception:
                    pass
            _va = float(_model.evaluate(_xva.astype(_DTYPE), _yva.astype(_DTYPE),
                                        verbose=0, batch_size=8192))
            if _va < _best_val:
                _best_val = _va
            # v43: SONDA DE DIRECAO — o gate da cadeia e a DIRECAO, nao o
            # MSE. Escolher o checkpoint so pelo val guardava pontos de
            # MSE-ok com politica colapsada (0% rotas, 8 dias de loop).
            # Sondamos o closed-loop na 1a val e a cada 200M e guardamos os
            # pesos com a melhor pontuacao de direcao (empate: menor val).
            if _probe_n == 0 or _consumed - _last_probe >= 200_000_000:
                _w_now = _model.get_weights()
                _lay_now = [(np.asarray(_w_now[2 * i], dtype=_DTYPE),
                             np.asarray(_w_now[2 * i + 1], dtype=_DTYPE))
                            for i in range(len(_w_now) // 2)]
                _agg_p, _ = closed_loop_eval(_lay_now, n_roads=5)
                _key = (round(_agg_p["finish_rate"] + _agg_p["dock_rate"]
                              + _agg_p["in_lane_pct"], 3), -_va)
                if _best_key is None or _key > _best_key:
                    _best_key = _key
                    _best_w = _model.get_weights()
                print(f"[kaggle] sonda: {_agg_p['finish_rate']*100:.0f}% rotas | "
                      f"{_agg_p['in_lane_pct']*100:.1f}% faixa | "
                      f"{_agg_p['dock_rate']*100:.0f}% dock | "
                      f"chave {_key[0]:.3f} (melhor "
                      f"{(_best_key[0] if _best_key else 0):.3f})", flush=True)
                _last_probe = _consumed
                _probe_n += 1
            _h_elapsed = (_time.time() - _t0) / 3600
            print(f"[kaggle] {_consumed:,} amostras | val {_va:.5f} "
                  f"(melhor {_best_val:.5f}) | lr {_lr_now:.2e} | "
                  f"{_h_elapsed:.2f} h", flush=True)
            _last_val = _consumed
    if _best_w is not None:
        _model.set_weights(_best_w)          # restaura os melhores pesos
    _w = _model.get_weights()
    _layers = [(np.asarray(_w[2 * i], dtype=_DTYPE),
                np.asarray(_w[2 * i + 1], dtype=_DTYPE))
               for i in range(len(_w) // 2)]
    _TRAIN_GPU = True
    _loss_tr = None
    _loss_va = _best_val
else:
    # ---------------- CPU fallback (FLUXO: dados novos, mesma regra de seed) ----------------
    # Quando a cota de GPU do Kaggle acaba, a cadeia empurra sessoes CPU:
    # mesmas sementes/impressao digital, dados 100% novos — so mais lentos.
    print(f"[kaggle] sem GPU — treinando em numpy (CPU, {_DTYPE.__name__}, "
          f"dados em fluxo)")
    _data_seed = SEED + 1 + _cum_prev
    _fp = None
    _t0c = _time.time()
    _xs, _ys = [], []
    _n_rows = 0
    # TETO DE RAM: 40M linhas ~ 5 GB de pico (Kaggle CPU ~ 15 GB). O cap
    # antigo estava INVERTIDO e pedia bilhoes de linhas — matava a sessao
    # em ~13 min (crash-loop de 9 empurros na noite 04/10).
    _gen_cap = min(int(_SAMPLES), 40_000_000)
    for _x, _y in stream(_data_seed, n_trucks=3072):
        if _fp is None:
            _fp = _hashlib.sha256(
                np.ascontiguousarray(_x[:512]).tobytes()
                + np.ascontiguousarray(_y[:512]).tobytes()).hexdigest()[:16]
        _xs.append(np.asarray(_x, dtype=_DTYPE))
        _ys.append(np.asarray(_y, dtype=_DTYPE))
        _n_rows += len(_x)
        if _n_rows >= _gen_cap or (_time.time() - _t0k) > _MAX_SEC * 0.45:
            break
    _xall = np.concatenate(_xs); _yall = np.concatenate(_ys)
    del _xs, _ys
    _nva = max(200, int(0.15 * len(_xall)))
    _xtr, _ytr = _xall[:-_nva], _yall[:-_nva]
    _xva, _yva = _xall[-_nva:], _yall[-_nva:]
    print(f"[kaggle] treino {_xtr.shape} | val {_xva.shape} | "
          f"geracao {(_time.time() - _t0c)/60:.1f} min")
    _ep_cpu = max(3, _EPOCHS // 10)   # CPU: 6 epocas bastam (fallback)
    _train_budget = max(60.0, _MAX_SEC - (_time.time() - _t0k) - 480)
    print(f"[kaggle] treino CPU com teto de {_train_budget/60:.0f} min "
          f"(restante do orcamento)")
    _layers, _hist = train(_xtr, _ytr, epochs=_ep_cpu, x_val=_xva, y_val=_yva,
                           dtype=_DTYPE, max_sec=_train_budget)
    _consumed = int(len(_xall))
    _loss_tr = mse(forward(_xtr, _layers), _ytr)
    _loss_va = mse(forward(_xva, _layers), _yva)

print(f"[kaggle] MSE validacao {_loss_va:.5f} (meta <= {LOSS_TARGET}) | "
      f"amostras consumidas: {_consumed:,}")

_agg, _rows = closed_loop_eval(_layers, n_roads=5)
print(f"[kaggle] circuito fechado: {_agg['finish_rate']*100:.0f}% rotas, "
      f"{_agg['in_lane_pct']*100:.0f}% faixa, {_agg['avg_speed_kmh']:.0f} km/h, "
      f"{_agg['radar_compliance']*100:.0f}% radares, {_agg['dock_rate']*100:.0f}% dock")

_cum_total = _cum_prev + int(_consumed)
save_weights(_os.path.join(_OUT, "model-weights.json"), _layers,
             model_meta(epochs=None, samples=_cum_total, loss=_loss_va,
                        dtype="float64" if _DTYPE == np.float64 else None))
with open(_os.path.join(_OUT, "metrics.json"), "w", encoding="utf-8") as _f:
    _mw = model_meta(epochs=None, samples=_cum_total, loss=_loss_va,
                     dtype="float64" if _DTYPE == np.float64 else None)
    _json.dump({"mse_train": _loss_tr, "mse_val": _loss_va,
                "loss_target": LOSS_TARGET, "closed_loop": _agg,
                "target_met": bool(_loss_va <= LOSS_TARGET),
                "weights_source": "kaggle-chain", "meta": _mw,
                "trained_on_gpu": _TRAIN_GPU, "n_gpus": len(_gpus),
                "samples_consumed": int(_consumed),
                "cumulative_samples": _cum_total,
                "resumed_from": _cum_prev,
                "data_seed": int(_data_seed),
                "data_fingerprint": _fp or "",
                "dtype": _DTYPE.__name__,
                "streaming": bool(_TRAIN_GPU)}, _f, indent=2)
if _real_used:
    print(f"[kaggle] lotes REAIS treinados: {_real_used:,} amostras do jogo")
print(f"[kaggle] saida: model-weights.json + metrics.json (gpu={_TRAIN_GPU}, "
      f"ngpus={len(_gpus)}, dtype={_DTYPE.__name__}, "
      f"sessao={_consumed:,}, ACUMULADO={_cum_total:,}, streaming={_TRAIN_GPU})")
"""


def real_samples_b64(limit_b=400_000):
    """Amostras REAIS do ETS2 demo (ets2ai/dados/demo-real/*.csv) embutidas
    no script do kernel como gzip+base64 (limite do Kaggle: ~1 MB de script;
    cap em ~400 KB b64). Retorna "" se ainda nao houver colheita."""
    import base64
    import gzip
    csvs = sorted((PKG / "dados" / "demo-real").glob("*.csv"))
    if not csvs:
        return ""
    rows = []
    for f in csvs:
        for ln in f.read_text(encoding="utf-8", errors="replace").splitlines():
            p = ln.strip().split(",")
            if len(p) == 18:            # 13 feat + 3 cmd + override + src
                try:
                    rows.append(",".join(v for v in p[:17]))
                except Exception:
                    pass
    if not rows:
        return ""
    blob = ("\n".join(rows)).encode("utf-8")
    b64 = base64.b64encode(gzip.compress(blob, 9)).decode("ascii")
    while len(b64) > limit_b and rows:   # corta as mais antigas
        rows = rows[len(rows) // 4:]
        blob = ("\n".join(rows)).encode("utf-8")
        b64 = base64.b64encode(gzip.compress(blob, 9)).decode("ascii")
    print(f"[build_kernel] AMOSTRAS REAIS embutidas: {len(rows)} linhas "
          f"({len(b64) / 1024:.0f} KB b64) de {len(csvs)} colheitas")
    return b64


def strip_local_imports(src):
    """Remove intra-package imports (including multi-line/parenthesised);
    concatenation order provides the names."""
    out = []
    skipping = False
    depth = 0
    for line in src.splitlines():
        if skipping:
            depth += line.count("(") - line.count(")")
            if depth <= 0:
                skipping = False
            continue
        if re.match(r"^(from \.|from ets2ai|import ets2ai)", line):
            depth = line.count("(") - line.count(")")
            if depth > 0:
                skipping = True
            continue
        out.append(line)
    return "\n".join(out)


def build() -> str:
    parts = [
        "# ETS2-AI training kernel (auto-generated by ets2-ai/kaggle/build_kernel.py)\n"
        "# Same code, same seed as the repo — output is validated by GitHub Actions.\n"
    ]
    for name in MODULES:
        body = (PKG / name).read_text(encoding="utf-8")
        body = body.split('if __name__ == "__main__":')[0]  # drop CLI mains
        parts.append(f"# ===== ets2ai/{name} =====\n" + strip_local_imports(body))
        if name == "sim.py":
            # train.py does `from . import sim` — provide a module shim with
            # every name train.py touches through `sim.`.
            parts.append(
                "import types as _types\n"
                "sim = _types.SimpleNamespace(\n"
                "    features=features, Road=Road, Truck=Truck, expert=expert,\n"
                "    run_episode=run_episode, wrap_angle=wrap_angle,\n"
                "    LOOKAHEAD=LOOKAHEAD, SPEED_LIMIT_MPS=SPEED_LIMIT_MPS,\n"
                "    REFUEL_BELOW=REFUEL_BELOW, SLEEP_ABOVE=SLEEP_ABOVE,\n"
                "    ROAD_HALF=ROAD_HALF, LANE_HALF=LANE_HALF, DT=DT,\n"
                ")\n")
    parts.append(FOOTER)
    out = "\n".join(parts)
    rb64 = real_samples_b64()
    if rb64:
        out = out.replace("# ---- AMOSTRAS REAIS (injetadas pelo build) ----",
                          "_REAL_B64 = \"" + rb64 + "\"")
    return out


if __name__ == "__main__":
    print(build())
