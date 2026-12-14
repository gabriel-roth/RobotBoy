"""Experiment: context features x number of regions.

For each slot, train on bars (train songs) where the slot plays, test on
held-out songs. Reports held-out log-loss (bits/step, lower is better),
rank AUC (which steps the threshold picks first; higher is better) and
sparsity (share of test steps whose dominant region cell saw < 10 cases).
"""
import sys

import numpy as np

import model

FEATURES = ['metric', 'base', 'next_snare', 'accent', 'prev_ksh', 'prev_self', 'neighbours']
REGIONS = [1, 2, 3, 5]          # 1, 4, 9, 25 regions


def run(d, out):
    rows = []
    for s, (sname, _) in enumerate(model.SLOTS):
        act = d['P'][:, s].any(1)
        tr = act & ~d['test']
        te = act & d['test']
        y_tr, y_te = d['P'][tr, s], d['P'][te, s]
        base_rate = y_tr.mean()
        ll0 = model.logloss(np.full(y_te.shape, base_rate), y_te)
        for feat in FEATURES:
            c, nc, b, nb = model.ctx_features(d, feat, slot=s)
            for n in REGIONS:
                rw = model.region_weights(d['xy'], n)
                t = model.Table(c[tr], nc, b[tr], nb, y_tr, rw[tr])
                p = t.predict(c[te], rw[te])
                row = (sname, feat, n * n, model.logloss(p, y_te), ll0, model.auc(p, y_te),
                       t.coverage(c[te], rw[te]))
                rows.append(row)
                print('%-8s %-11s R=%2d  ll %.4f (base %.4f)  AUC %.4f  sparse %.3f' % row, flush=True)
    np.save(out, np.array(rows, dtype=object), allow_pickle=True)


if __name__ == '__main__':
    d = model.load(sys.argv[1])
    print('bars', len(d['k']), 'test share', d['test'].mean())
    for s, (sname, _) in enumerate(model.SLOTS):
        print(sname, 'active bars', d['P'][:, s].any(1).sum())
    run(d, sys.argv[2])
