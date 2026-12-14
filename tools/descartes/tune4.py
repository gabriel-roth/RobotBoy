"""Tune the four-output model's penalties (not shipped).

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

Free parameters: the six pair penalties (later slot loses pair[j][s] when
slot j fired; order HAND HI, HAND LO, BELL, SHAKER) and SHAKER-vs-S,
SHAKER-vs-H. Negative values (a bonus) are allowed but were not needed.
Prints the trajectory and the result; the chosen values are copied by hand
into engine.FOUR, then `train.py ... --model 4out` writes tables4.npz.
"""
import os
import sys

import numpy as np

import calibrate
import engine
import model
import perc_metrics as pm
import train

PARAMS = [('pair', 0, 1), ('pair', 0, 2), ('pair', 1, 2), ('pair', 0, 3), ('pair', 1, 3), ('pair', 2, 3),
          ('ksh', 3, 1), ('ksh', 3, 2)]
LO, HI = -40, 200
STEPS = (32, 16, 8, 4, 2, 1)
W_SHAKER = 10.0


def config_from(v):
    pair = np.zeros((4, 4), int)
    ksh = np.zeros((4, 3), int)
    for (kind, a, b), x in zip(PARAMS, v):
        (pair if kind == 'pair' else ksh)[a, b] = x
    return engine.FOUR.with_penalties(pair, ksh)


class Objective:
    def __init__(self, levels, corpus):
        self.levels = levels
        self.c = corpus
        self.cache = {}

    def measure(self, v):
        key = tuple(int(x) for x in v)
        if key not in self.cache:
            cfg = config_from(key)
            th = calibrate.calibrate(self.levels, cfg)
            full = pm.model(self.levels, th, cfg, settings=pm.FULL)
            typ = pm.model(self.levels, th, cfg, settings=pm.SETTINGS)
            iu = np.triu_indices(4, 1)
            e_pair = float(((full['pair'][iu] - self.c['pair'][iu]) ** 2).sum())
            e_sh = (max(0.0, self.c['off'] - typ['off']) ** 2 + max(0.0, typ['inside'] - self.c['inside']) ** 2)
            j = e_pair + W_SHAKER * e_sh + 1e-6 * np.abs(key).sum()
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
    start = [0] * len(PARAMS)
    j0, ep0, es0, full0, typ0, _ = f.measure(start)
    print('zero penalties: J %.5f  pairs %.5f  shaker %.5f' % (j0, ep0, es0))
    v = descend(f, start)
    j, ep, es, full, typ, _ = f.measure(v)
    cfg = config_from(v)
    print('\nresult:', cfg.describe())
    print('J %.5f  pairs %.5f  shaker %.5f  (%d candidates evaluated)' % (j, ep, es, len(f.cache)))
    names = cfg.slots
    print('\npair same-step rate   corpus  zero-pen  tuned   (Ratio 255)')
    for a in range(4):
        for b in range(a + 1, 4):
            print('  %-8s %-8s     %.3f   %.3f     %.3f' % (names[a], names[b], corpus['pair'][a, b],
                                                        full0['pair'][a, b], full['pair'][a, b]))
    print('\nSHAKER (typical settings)  corpus  zero-pen  tuned')
    for k, lab in (('off', 'off-K/S/H share'), ('inside', 'inside-hat bars'), ('on_h', 'on hat steps'),
                   ('on_s', 'on snare steps')):
        print('  %-24s  %.3f   %.3f     %.3f' % (lab, corpus[k], typ0[k], typ[k]))
    print('hits/bar at Ratio 255:', np.round(full['hits'], 2), ' typical:', np.round(typ['hits'], 2))


if __name__ == '__main__':
    main()
