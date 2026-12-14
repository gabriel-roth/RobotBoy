"""Experiment: collisions between the three percussion slots.

Methods: independent, sequential (each slot also conditions on whether any
lower-numbered slot hit on this step), single voice (at most one slot per
step: the one furthest above its threshold), cap (at most two per step).
Thresholds are calibrated so each slot's mean hits per bar match the
corpus. Measured on held-out songs' bars where all three slots play.
"""
import sys

import numpy as np

import generate
import model


def train(d, seq, n_regions=5):
    rw = model.region_weights(d['xy'], n_regions)
    tables = []
    for s in range(3):
        act = d['P'][:, s].any(1) & ~d['test']
        c, nc, b, nb = model.ctx_features(d, 'prev_self', slot=s)
        if seq and s > 0:
            lower_act = d['P'][:, :s].any(2).any(1)
            act = act & lower_act
            lower = d['P'][:, :s].any(1).astype(int)          # (N, 16)
            c = c + 256 * lower
            nc = 512
        t = model.Table(c[act], nc, b[act], nb, d['P'][act, s], rw[act])
        tables.append(t.p)
    return tables, rw


def simulate(d, sel, tables, rw, method, thr, penalty=0.0):
    ksh = model.ksh(d)[sel]
    rws = rw[sel]

    def lv(s, step, prev, cur):
        extra = 0
        if method == 'sequential' and s > 0:
            extra = cur[:, :s].any(1).astype(int)
        ids = ksh[:, step] + 8 * step + 128 * prev + 256 * extra
        return generate.blend(tables[s], rws, ids)

    return generate.run(lv, ksh, 3, thr, method=method, penalty=penalty)


def calibrate(d, sel, tables, rw, method, target, penalty=0.0):
    thr = np.array([0.3, 0.3, 0.3])
    lo, hi = np.zeros(3), np.ones(3)
    for _ in range(14):
        hits = simulate(d, sel, tables, rw, method, thr, penalty)
        rate = hits.sum(2).mean(0)
        for s in range(3):
            if rate[s] > target[s]:
                lo[s] = thr[s]
            else:
                hi[s] = thr[s]
        thr = (lo + hi) / 2
    return thr, hits


def report(name, hits, truth):
    any1 = hits.any(1)
    multi = hits.sum(1) >= 2
    coll = multi.sum() / max(any1.sum(), 1)
    f1 = []
    for s in range(3):
        tp = (hits[:, s] & truth[:, s]).sum()
        f1.append(2 * tp / (hits[:, s].sum() + truth[:, s].sum()))
    three = (hits.sum(1) == 3).sum() / max(any1.sum(), 1)
    print(f'{name:12s} collisions {coll:.3f}  triple {three:.3f}  hits/bar {hits.sum(2).mean(0).round(2)}  F1 {np.round(f1, 3)}')


def curve(hits, bins):
    tot = hits.sum((1, 2))
    any1 = hits.any(1); multi = hits.sum(1) >= 2
    out = []
    for lo, hi in bins:
        m = (tot >= lo) & (tot < hi)
        out.append(multi[m].sum() / max(any1[m].sum(), 1) if m.sum() > 20 else np.nan)
    return np.array(out)


if __name__ == '__main__':
    d = model.load(sys.argv[1])
    act = d['P'].any(2)
    sel = d['test'] & (act.sum(1) == 3)
    truth = d['P'][sel]
    target = truth.sum(2).mean(0)
    print('test bars with all 3 slots:', sel.sum(), ' corpus hits/bar', target.round(2))
    report('corpus', truth, truth)
    bins = [(0, 8), (8, 12), (12, 16), (16, 20), (20, 26), (26, 49)]
    print('collision rate by total hits/bar', bins)
    print('%-22s' % 'corpus', np.round(curve(truth, bins), 2))
    methods = [('independent', 0), ('sequential', 0), ('single', 0), ('cap', 0),
               ('penalty', 0.05), ('penalty', 0.1), ('penalty', 0.2)]
    for method, pen in methods:
        tables, rw = train(d, method == 'sequential')
        name = method + (' %.2f' % pen if pen else '')
        thr, hits = calibrate(d, sel, tables, rw, method, target, pen)
        report(name, hits, truth)
        pooled = []
        for scale in (0.25, 0.5, 0.75, 1.0):
            _, h = calibrate(d, sel, tables, rw, method, target * scale, pen)
            pooled.append(h)
        # collision curve across densities, pooled over the scalings
        allh = np.concatenate(pooled)
        print('%-22s' % ('  curve ' + name), np.round(curve(allh, bins), 2))
