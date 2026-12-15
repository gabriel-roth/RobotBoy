"""Experiment: how levels are made (lift, quantile calibration) vs pattern quality.

Runs the reference engine over a 9 x 9 grid of map positions at several
Ratio/Density settings and reports, per variant:
  hits     mean percussion hits per bar per slot
  variety  mean pairwise Hamming distance between positions' percussion (48 steps)
  sync     share of percussion hits off the quarter-note grid
  near     mean distance from each generated K/S/H + slot bar to the nearest
           corpus bar with that slot (lower = more like real music)
"""
import itertools
import sys

import numpy as np

import engine
import levels as lv
import model
import train

SETTINGS = [(128, (64, 64, 64)), (128, (128, 128, 128)), (192, (96, 96, 96)), (255, (128, 128, 128))]
POS = [int(v) for v in np.linspace(0, 255, 9)]


def popcount64(a):
    return np.unpackbits(a.view(np.uint8).reshape(*a.shape, 8), axis=-1).sum(-1)


def corpus_keys(d, s):
    act = d['P'][:, s].any(1)
    p = (d['P'][act, s] * (1 << np.arange(16))).sum(1)
    return (d['k'][act].astype(np.uint64) | (d['s'][act].astype(np.uint64) << 16)
            | (d['h'][act].astype(np.uint64) << 32) | (p.astype(np.uint64) << 48))


def evaluate(d, tables, label, keys):
    res = {}
    for ratio, dens in SETTINGS:
        bars = []
        for x, y in itertools.product(POS, POS):
            e = engine.Engine(*tables)
            e.bar(x, y, 0, dens, ratio)
            bars.append(e.bar(x, y, 0, dens, ratio))
        bars = np.array(bars)                           # (81, 6, 16)
        perc = bars[:, 3:].reshape(len(bars), -1)
        hits = bars[:, 3:].sum(2).mean(0)
        dist = (perc[:, None, :] != perc[None, :, :]).sum(2)
        variety = dist[np.triu_indices(len(bars), 1)].mean()
        ph = bars[:, 3:]
        sync = ph[:, :, np.arange(16) % 4 != 0].sum() / max(ph.sum(), 1)
        near = []
        w = 1 << np.arange(16)
        for s in range(3):
            g = ((bars[:, 0] * w).sum(1).astype(np.uint64) | ((bars[:, 1] * w).sum(1).astype(np.uint64) << 16)
                 | ((bars[:, 2] * w).sum(1).astype(np.uint64) << 32) | ((bars[:, 3 + s] * w).sum(1).astype(np.uint64) << 48))
            has = bars[:, 3 + s].any(1)
            if has.any():
                dd = popcount64(g[has][:, None] ^ keys[s][None, :]).min(1)
                near.append(dd.mean())
            else:
                near.append(np.nan)
        spread = bars[:, 3:].sum((1, 2)).std()
        sat = (bars[:, 3:].sum(2) >= 15).mean()
        res[(ratio, dens[0])] = (hits, variety, sync, near, spread, sat)
        print('%-26s r %3d d %3d  hits %s  variety %5.1f  sync %.2f  near %s  spread %4.1f  saturated %.2f' % (
            label, ratio, dens[0], np.round(hits, 1), variety, sync, np.round(near, 1), spread, sat), flush=True)
    return res


if __name__ == '__main__':
    import calibrate
    d = model.load(sys.argv[1])
    keys = [corpus_keys(d, s) for s in range(3)]
    for feature in ('prev_self', 'base'):
        _, probs, _ = train.train_tables(d, feature=feature)
        for lift in (0.5, 1.0):
            tl = lv.make_levels(d, probs, lift, per_region=True, feature=feature)
            th = calibrate.calibrate(tl)
            evaluate(d, (tl, th), '%s lift %.1f' % (feature, lift), keys)
