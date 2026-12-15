"""Percussion metrics shared by tune4.py and render4.py, for the corpus and the model.

Definitions (the same for corpus bars and generated bars):
  hits/bar   mean hits per bar of an output, over bars where it plays
  pair rate  same-step rate of two outputs: steps where both hit / steps
             where either hits, over bars where both play
  off-KSH    share of the shaker output's hits on steps where none of K/S/H fires
  in-hat     share of bars (where the shaker plays) in which every shaker
             hit is on a hat step

Generated bars come from a vectorised copy of the engine's percussion
(calibrate.simulate) at Chaos 0, checked against engine.Engine by check().
"""
import numpy as np

import calibrate
import engine

GRID9 = [int(v) for v in np.linspace(0, 255, 9)]
POSITIONS = [(x, y) for x in GRID9 for y in GRID9]
# Typical knob settings: Ratio x Density (all three fills equal).
SETTINGS = [(r, dv) for r in (128, 192, 255) for dv in (64, 128, 192)]
FULL = [(255, 128)]                  # full amount: densities match the calibration targets


def shaker_index(config):
    return config.n - 1


def metrics(perc, K, S, H, shaker):
    """perc (N, n, 16) bool; K/S/H (N, 16) bool. Returns a dict."""
    n = perc.shape[1]
    act = perc.any(2)
    hits = np.array([perc[act[:, s], s].sum(1).mean() if act[:, s].any() else 0.0 for s in range(n)])
    pair = np.full((n, n), np.nan)
    for a in range(n):
        for b in range(a + 1, n):
            sel = act[:, a] & act[:, b]
            A, B = perc[sel, a], perc[sel, b]
            either = (A | B).sum()
            pair[a, b] = pair[b, a] = (A & B).sum() / either if either else np.nan
    X = perc[:, shaker]
    a = act[:, shaker]
    X, k, s_, h = X[a], K[a], S[a], H[a]
    nx = X.sum()
    off = (X & ~(k | s_ | h)).sum() / nx if nx else np.nan
    inside = (~(X & ~h)).all(1).mean() if a.any() else np.nan
    on_h = (X & h).sum() / nx if nx else np.nan
    on_s = (X & s_).sum() / nx if nx else np.nan
    return dict(hits=hits, pair=pair, off=off, inside=inside, on_h=on_h, on_s=on_s, bars=len(perc),
                active=act.mean(0))


def corpus(d, shaker):
    return metrics(d['P'], d['K'], d['S'], d['H'], shaker)


def generate(levels, thresholds, config, positions=POSITIONS, settings=SETTINGS, interplay=100):
    """Chaos-0 bars for every position x setting at INTERPLAY `interplay`.
    Returns perc (N, n, 16), K, S, H (N, 16)."""
    blend = calibrate.blended_tables(levels, positions)
    cfg_i = config.at_interplay(interplay)
    out, Ks, Ss, Hs = [], [], [], []
    for ratio, dv in settings:
        dens = (dv,) * 3
        ksh = calibrate.skeleton(positions, dens, ratio)
        amount = engine.perc_amount(ratio, dens)
        fill = sum(engine.effective_fill(dv, engine.SPARSE_FLOOR[i], ratio) for i in range(3)) // 3
        amounts = [amount * config.density[s] // 100 for s in range(config.n)]
        if amount == 0:
            perc = np.zeros((len(positions), config.n, 16), bool)
        else:
            thr = np.array([[engine.perc_threshold(thresholds, s, fill, amounts[s], x, y, interplay)
                             for s in range(config.n)] for x, y in positions])
            active = np.array([a > 0 for a in amounts])[None, :]
            perc = calibrate.simulate(blend, ksh, thr, cfg_i, active=active)
        out.append(perc)
        Ks.append((ksh & 1) > 0); Ss.append((ksh & 2) > 0); Hs.append((ksh & 4) > 0)
    return np.concatenate(out), np.concatenate(Ks), np.concatenate(Ss), np.concatenate(Hs)


def model(levels, thresholds, config, positions=POSITIONS, settings=SETTINGS, interplay=100):
    perc, K, S, H = generate(levels, thresholds, config, positions, settings, interplay)
    m = metrics(perc, K, S, H, shaker_index(config))
    # Share of all percussion hits (every output) on steps where no K/S/H fires
    any_ksh = (K | S | H)[:, None, :]
    total = perc.sum()
    m['off_all'] = (perc & ~any_ksh).sum() / total if total else np.nan
    return m


def check(levels, thresholds, config, cases=((16, 16, 128, 128), (128, 128, 255, 128), (240, 240, 192, 64),
                                             (64, 200, 128, 64), (200, 40, 255, 200)), interplay=100):
    """Vectorised bars equal engine.Engine bars at Chaos 0 (raises otherwise)."""
    for x, y, ratio, dv in cases:
        e = engine.Engine(levels, thresholds, config=config)
        bar = e.bar(x, y, 0, (dv,) * 3, ratio, interplay)
        perc, K, S, H = generate(levels, thresholds, config, [(x, y)], [(ratio, dv)], interplay)
        if not (np.array_equal(bar[3:], perc[0]) and np.array_equal(bar[0], K[0])
                and np.array_equal(bar[1], S[0]) and np.array_equal(bar[2], H[0])):
            raise AssertionError('perc_metrics.generate differs from engine at %s' % ((x, y, ratio, dv),))
    return True
