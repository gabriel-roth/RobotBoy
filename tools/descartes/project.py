"""Assign each corpus bar a position on the Grids map.

For every candidate position the map gives three 16-step level vectors. A
bar's K/S/H fit at that position is the Hamming distance between its hits
and what the map would fire at the best fill for each part (any fill: the
match is about which steps matter most, not how many). Steps at level 0
can never fire, whatever the fill. The bar goes to the position with the
smallest total distance; ties go to the centroid of the tied positions.
"""
import numpy as np

import gridsmap
from dataset import bits


def part_costs(levels, patterns):
    """levels: (P, 16) for one part; patterns: (U, 16) bool.
    Returns (U, P) min Hamming distance over reachable fills."""
    P = levels.shape[0]
    U = patterns.shape[0]
    hits = patterns.sum(1)
    out = np.empty((U, P), np.int16)
    for p in range(P):
        lv = levels[p]
        order = np.argsort(-lv, kind='stable')
        sl = lv[order]
        # valid cut points k: all steps above the cut fire; ties fire together;
        # level-0 steps never fire.
        valid = np.zeros(17, bool)
        valid[0] = True
        for k in range(1, 17):
            if sl[k - 1] > 0 and (k == 16 or sl[k] < sl[k - 1]):
                valid[k] = True
        cum = np.concatenate([np.zeros((U, 1), np.int16), np.cumsum(patterns[:, order], 1, dtype=np.int16)], 1)
        k = np.arange(17)
        cost = k[None, :] + hits[:, None] - 2 * cum
        cost[:, ~valid] = 99
        out[:, p] = cost.min(1)
    return out


def project(d, step=8):
    positions = gridsmap.position_grid(step)
    lv = gridsmap.sixteenth_levels(positions)            # (P, 3, 16)
    P = len(positions)
    cost = np.zeros((len(d['k']), P), np.int16)
    for part, key in enumerate(('k', 's', 'h')):
        uniq, inv = np.unique(d[key], return_inverse=True)
        c = part_costs(lv[:, part, :], bits(uniq))
        cost += c[inv]
    pos = np.array(positions, float)
    best = cost.min(1)
    # ties (often a contiguous patch of the map): the bar goes to their centroid
    tied = (cost == best[:, None]).astype(float)
    nties = tied.sum(1)
    xy = tied @ pos / nties[:, None]
    return xy, best, nties.astype(int)


if __name__ == '__main__':
    import sys
    d = dict(np.load(sys.argv[1]))
    xy, best, nties = project(d)
    np.savez_compressed(sys.argv[2], xy=xy, cost=best, nties=nties)
    ksh = bits(d['k']).sum(1) + bits(d['s']).sum(1) + bits(d['h']).sum(1)
    print('bars', len(best), 'mean cost', best.mean(), 'cost/ksh-hits', (best / np.maximum(ksh, 1)).mean())
    print('cost histogram', np.bincount(best)[:20])
    print('ties median', np.median(nties))
