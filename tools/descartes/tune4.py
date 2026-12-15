"""Tune the four-output model's penalties (margin order, engine.FOUR).

    python tune4.py [data dir] [--stage pairs|ksh|joint]

Levels are trained once (train.py pipeline, slot set '4out'); every candidate
set of penalties is then recalibrated (calibrate.py, so hits per bar stay on
MAX_HITS_4) and measured with perc_metrics over a 9 x 9 map grid, at 100 %
density scales (MAX_HITS defines a 100 % output; the density knobs sit on
top), with the amount axis calibrated to 255 only (the first 17 points, all a
100 % output uses). Values are held to 0..255, what the C++ stores. The
parameters not being fitted stay at engine.FOUR's values.

Error terms:
  pairs   sum over the six output pairs of (model - corpus)^2 same-step rate,
          at Ratio 255 (full amount: hits per bar match the corpus medians,
          so the rates are density-matched)
  shares  over the typical settings (Ratio 128/192/255 x Density 64/128/192):
          sum of (model - corpus)^2 of SHAKER's on-snare, on-hat and
          off-K/S/H shares
  size    1e-6 x sum of the penalties, so the smallest win ties

Stages (integer coordinate descent from engine.FOUR's values):
  strict  the INTERPLAY strict targets (STRICT KS, STRICT PAIR; STRICT H =
          STRICT KS / 2): at I = 200 (penalties = the strict targets),
          Ratio 255, the share of all percussion hits off K/S/H steps should
          be OFF_ALL_TARGET and the mean pair same-step rate half the
          corpus's; minimising the two squared errors
  pairs   the six symmetric pair penalties (outputs decided highest margin
          first; an output loses pair[i][j] for each output j already fired),
          minimising pairs + 10 x the old one-sided SHAKER term (off-K/S/H
          share at least the corpus's, inside-hat bar share no higher)
  ksh     SHAKER vs S and SHAKER vs H, pairs held, minimising shares
  joint   all eight, minimising pairs + shares

History: 2026-12-14 fixed-order fit (pairs + SHAKER vs S/H) -> PAIR_4_FIXED,
KSH_4 79/48. 2026-12-15 margin order, stage pairs -> 57/38/23/17/10/12.
2026-12-15 stage ksh -> SHAKER vs S 73, H 0; joint; pairs again with K/S/H held -> 74/22/30/1/11/18, SHAKER vs S 69, H 0. 2026-12-15 stage strict -> STRICT_4 69/34/46. The chosen values are copied by
hand into engine.FOUR, the C++ Tuning defaults and the expander, then
`train.py ... --model 4out` writes tables4.npz and PercTables.cpp.
"""
import os
import sys

import numpy as np

import calibrate
import engine
import model
import perc_metrics as pm
import train

PAIRS = [('pair', 0, 1), ('pair', 0, 2), ('pair', 0, 3), ('pair', 1, 2), ('pair', 1, 3), ('pair', 2, 3)]
KSH = [('ksh', 3, 1), ('ksh', 3, 2)]    # SHAKER vs S, vs H
STAGES = {'pairs': PAIRS, 'ksh': KSH, 'joint': PAIRS + KSH}
SHARES = ('on_s', 'on_h', 'off')
FIT_POINTS = 17           # amount points calibrated per candidate (0..255)
OFF_ALL_TARGET = 0.67
BASE = engine.FOUR.with_density((100,) * 4)
LO, HI = 0, 255          # the C++ Tuning and the expander's knobs hold 0..255
STEPS = (32, 16, 8, 4, 2, 1)
W_SHAKER = 10.0


def config_from(params, v, base=BASE):
    pair = base.pair.copy()
    ksh = base.ksh.copy()
    for (kind, a, b), x in zip(params, v):
        if kind == 'pair':
            pair[a, b] = pair[b, a] = x
        else:
            ksh[a, b] = x
    return base.with_penalties(pair, ksh)


def start_values(params, base=BASE):
    return [int((base.pair if kind == 'pair' else base.ksh)[a, b]) for kind, a, b in params]


class Objective:
    def __init__(self, levels, corpus, stage, params):
        self.levels = levels
        self.c = corpus
        self.stage = stage
        self.params = params
        self.cache = {}

    def measure(self, v, cfg=None):
        key = tuple(int(x) for x in v) if cfg is None else cfg.name
        if key not in self.cache:
            cfg = config_from(self.params, key) if cfg is None else cfg
            th = calibrate.calibrate(self.levels, cfg, points=FIT_POINTS)
            full = pm.model(self.levels, th, cfg, settings=pm.FULL)
            typ = pm.model(self.levels, th, cfg, settings=pm.SETTINGS)
            iu = np.triu_indices(4, 1)
            e_pair = float(((full['pair'][iu] - self.c['pair'][iu]) ** 2).sum())
            e_old = (max(0.0, self.c['off'] - typ['off']) ** 2 + max(0.0, typ['inside'] - self.c['inside']) ** 2)
            e_share = float(sum((typ[k] - self.c[k]) ** 2 for k in SHARES))
            size = 1e-6 * (np.abs(cfg.pair).sum() / 2 + np.abs(cfg.ksh).sum())
            if self.stage == 'pairs':
                j = e_pair + W_SHAKER * e_old + size
            elif self.stage == 'ksh':
                j = e_share + size
            else:
                j = e_pair + e_share + size
            self.cache[key] = (j, e_pair, e_share, full, typ, th)
        return self.cache[key]

    def __call__(self, v):
        return self.measure(v)[0]


class StrictObjective:
    """Stage strict: v = (STRICT KS, STRICT PAIR), STRICT H = KS // 2."""

    def __init__(self, levels, corpus):
        self.levels = levels
        iu = np.triu_indices(4, 1)
        self.pair_target = float(np.nanmean(corpus['pair'][iu])) / 2
        self.cache = {}

    @staticmethod
    def strict(v):
        return (int(v[0]), int(v[0]) // 2, int(v[1]))

    def measure(self, v):
        key = tuple(int(x) for x in v)
        if key not in self.cache:
            cfg = BASE.with_strict(self.strict(key)).at_interplay(200)
            th = calibrate.calibrate(self.levels, cfg, points=FIT_POINTS)
            full = pm.model(self.levels, th, cfg, settings=pm.FULL)
            iu = np.triu_indices(4, 1)
            mean_pair = float(np.nanmean(full['pair'][iu]))
            e = (full['off_all'] - OFF_ALL_TARGET) ** 2 + (mean_pair - self.pair_target) ** 2
            self.cache[key] = (e + 1e-7 * sum(key), full['off_all'], mean_pair, full, th)
        return self.cache[key]

    def __call__(self, v):
        return self.measure(v)[0]


def fit_strict(levels, corpus):
    f = StrictObjective(levels, corpus)
    base_th = calibrate.calibrate(levels, BASE, points=FIT_POINTS)
    at100 = pm.model(levels, base_th, BASE, settings=pm.FULL)
    iu = np.triu_indices(4, 1)
    print('I = 100: off-K/S/H share of all hits %.3f, mean pair rate %.3f (corpus %.3f)'
          % (at100['off_all'], np.nanmean(at100['pair'][iu]), np.nanmean(corpus['pair'][iu])))
    print('targets at I = 200: off share %.3f, mean pair rate %.3f' % (OFF_ALL_TARGET, f.pair_target))
    start = [128, 128]
    v = descend(f, start)
    j, off, mp, full, th = f.measure(v)
    print('\nresult: STRICT KS %d, STRICT H %d, STRICT PAIR %d' % f.strict(v))
    print('at I = 200: off share %.3f, mean pair rate %.3f, pair rates %s, hits/bar %s  (%d candidates)'
          % (off, mp, np.round(full['pair'][iu], 3), np.round(full['hits'], 2), len(f.cache)))


def descend(f, v):
    v = list(v)
    best = f(v)
    for step in STEPS:
        improved = True
        while improved:
            improved = False
            for i in range(len(v)):
                for dv in (step, -step):
                    w = list(v)
                    w[i] = int(np.clip(w[i] + dv, LO, HI))
                    j = f(w)
                    if j < best - 1e-12:
                        v, best, improved = w, j, True
        print('step %3d  J %.5f  %s' % (step, best, v), flush=True)
    return v


def main():
    args = [x for x in sys.argv[1:] if not x.startswith('--')]
    stage = sys.argv[sys.argv.index('--stage') + 1] if '--stage' in sys.argv else 'pairs'
    args = [x for x in args if x != stage]
    data = args[0] if args else os.path.expanduser('~/Dev/RobotBoy/local/descartes/data')
    d = model.load(data, slots='4out')
    levels, _, _ = train.train_levels(d)
    corpus = pm.corpus(d, 3)
    if stage == 'strict':
        fit_strict(levels, corpus)
        return
    params = STAGES[stage]
    f = Objective(levels, corpus, stage, params)
    start = start_values(params)
    j0, ep0, es0, full0, typ0, _ = f.measure(start)
    print('stage %s, start %s (engine.FOUR): J %.5f  pairs %.5f  shares %.5f' % (stage, start, j0, ep0, es0))
    v = descend(f, start)
    j, ep, es, full, typ, _ = f.measure(v)
    cfg = config_from(params, v)
    print('\nresult:', cfg.describe())
    print('J %.5f  pairs %.5f  shares %.5f  (%d candidates evaluated)' % (j, ep, es, len(f.cache)))
    names = cfg.slots
    print('\npair same-step rate   corpus  start     result  (Ratio 255)')
    for a in range(4):
        for b in range(a + 1, 4):
            print('  %-8s %-8s     %.3f   %.3f     %.3f' % (names[a], names[b], corpus['pair'][a, b],
                                                        full0['pair'][a, b], full['pair'][a, b]))
    print('\nSHAKER (typical settings)  corpus  start     result')
    for k, lab in (('off', 'off-K/S/H share'), ('inside', 'inside-hat bars'), ('on_h', 'on hat steps'),
                   ('on_s', 'on snare steps')):
        print('  %-24s  %.3f   %.3f     %.3f' % (lab, corpus[k], typ0[k], typ[k]))
    print('hits/bar at Ratio 255: result', np.round(full['hits'], 2), ' start', np.round(full0['hits'], 2),
          ' MAX_HITS', engine.MAX_HITS_4)
    print('hits/bar typical: result', np.round(typ['hits'], 2), ' start', np.round(typ0['hits'], 2))
    if stage != 'pairs':
        # How far the on-hat share can go: SHAKER vs H at 0, the rest as fitted
        z = list(v)
        z[params.index(('ksh', 3, 2))] = 0
        _, _, _, _, tz, _ = f.measure(z)
        print('with SHAKER vs H = 0: on hat %.3f, on snare %.3f, off %.3f' % (tz['on_h'], tz['on_s'], tz['off']))


if __name__ == '__main__':
    main()
