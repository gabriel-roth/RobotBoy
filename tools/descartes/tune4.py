"""Tune the four-output model's pair penalties.

    python tune4.py [data dir]

Levels are trained once (train.py pipeline, slot set '4out'); every candidate
set of penalties is then recalibrated (calibrate.py, so hits per bar stay on
MAX_HITS_4) and measured with perc_metrics over a 9 x 9 map grid.

Objective, minimised by integer coordinate descent:
  pairs   sum over the six output pairs of (model - corpus)^2 same-step rate,
          at Ratio 255 (full amount: hits per bar match the corpus medians,
          so the rates are density-matched)
  shaker  over the typical settings (Ratio 128/192/255 x Density 64/128/192):
          SHAKER's off-K/S/H share must be at least the corpus's and its
          inside-hat bar share no higher; shortfalls are squared and
          weighted x 10
  size    1e-6 x sum of |penalty|, so the smallest penalties win ties

Free parameters: the six symmetric pair penalties of the margin-order model
(engine.FOUR: outputs decided highest margin first; an output loses pair[i][j]
for each output j already fired on the step). The K/S/H penalties are held at
engine.KSH_4 (SHAKER vs S 79, vs H 48, the rest 0). Fitted at 100 % density
scales (MAX_HITS defines a 100 % output; the density knobs sit on top), with
the amount axis calibrated to 255 only (the first 17 points, all a 100 %
output uses). Values are held to 0..255, what the C++ stores.

History: the first fit (2026-12-14) was for the fixed-order model and also
freed SHAKER vs S/H; it gave PAIR_4_FIXED and KSH_4 (engine.py).
Prints the trajectory, the result, and the fixed-order model alongside; the
chosen values are copied by hand into engine.FOUR (and the C++ Tuning
defaults), then `train.py ... --model 4out` writes tables4.npz and
PercTables.cpp.
"""
import os
import sys

import numpy as np

import calibrate
import engine
import model
import perc_metrics as pm
import train

PARAMS = [(0, 1), (0, 2), (0, 3), (1, 2), (1, 3), (2, 3)]    # HI-LO, HI-BELL, HI-SHK, LO-BELL, LO-SHK, BELL-SHK
FIT_POINTS = 17           # amount points calibrated per candidate (0..255)
BASE = engine.FOUR.with_density((100,) * 4)
LO, HI = 0, 255          # the C++ Tuning and the expander's knobs hold 0..255
STEPS = (32, 16, 8, 4, 2, 1)
W_SHAKER = 10.0


def config_from(v):
    pair = np.zeros((4, 4), int)
    for (a, b), x in zip(PARAMS, v):
        pair[a, b] = pair[b, a] = x
    return BASE.with_penalties(pair)


class Objective:
    def __init__(self, levels, corpus):
        self.levels = levels
        self.c = corpus
        self.cache = {}

    def measure(self, v, cfg=None):
        key = tuple(int(x) for x in v) if cfg is None else cfg.name
        if key not in self.cache:
            cfg = config_from(key) if cfg is None else cfg
            th = calibrate.calibrate(self.levels, cfg, points=FIT_POINTS)
            full = pm.model(self.levels, th, cfg, settings=pm.FULL)
            typ = pm.model(self.levels, th, cfg, settings=pm.SETTINGS)
            iu = np.triu_indices(4, 1)
            e_pair = float(((full['pair'][iu] - self.c['pair'][iu]) ** 2).sum())
            e_sh = (max(0.0, self.c['off'] - typ['off']) ** 2 + max(0.0, typ['inside'] - self.c['inside']) ** 2)
            j = e_pair + W_SHAKER * e_sh + 1e-6 * np.abs(cfg.pair).sum() / 2
            self.cache[key] = (j, e_pair, e_sh, full, typ, th)
        return self.cache[key]

    def __call__(self, v):
        return self.measure(v)[0]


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
    data = sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser('~/Dev/RobotBoy/local/descartes/data')
    d = model.load(data, slots='4out')
    levels, _, _ = train.train_levels(d)
    corpus = pm.corpus(d, 3)
    f = Objective(levels, corpus)
    fixed = engine.FOUR_FIXED.with_density((100,) * 4)
    j0, ep0, es0, full0, typ0, _ = f.measure(None, fixed)
    print('fixed order (old): J %.5f  pairs %.5f  shaker %.5f' % (j0, ep0, es0))
    start = [int(engine.PAIR_4_FIXED[a][b]) for a, b in PARAMS]
    js, eps, ess, _, _, _ = f.measure(start)
    print('margin order, old values as start: J %.5f  pairs %.5f  shaker %.5f' % (js, eps, ess))
    v = descend(f, start)
    j, ep, es, full, typ, _ = f.measure(v)
    cfg = config_from(v)
    print('\nresult:', cfg.describe())
    print('J %.5f  pairs %.5f  shaker %.5f  (%d candidates evaluated)' % (j, ep, es, len(f.cache)))
    names = cfg.slots
    print('\npair same-step rate   corpus  fixed     margin  (Ratio 255)')
    for a in range(4):
        for b in range(a + 1, 4):
            print('  %-8s %-8s     %.3f   %.3f     %.3f' % (names[a], names[b], corpus['pair'][a, b],
                                                        full0['pair'][a, b], full['pair'][a, b]))
    print('\nSHAKER (typical settings)  corpus  fixed     margin')
    for k, lab in (('off', 'off-K/S/H share'), ('inside', 'inside-hat bars'), ('on_h', 'on hat steps'),
                   ('on_s', 'on snare steps')):
        print('  %-24s  %.3f   %.3f     %.3f' % (lab, corpus[k], typ0[k], typ[k]))
    print('hits/bar at Ratio 255: margin', np.round(full['hits'], 2), ' fixed', np.round(full0['hits'], 2),
          ' MAX_HITS', engine.MAX_HITS_4)
    print('hits/bar typical: margin', np.round(typ['hits'], 2), ' fixed', np.round(typ0['hits'], 2))


if __name__ == '__main__':
    main()
