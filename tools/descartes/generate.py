"""Generate percussion from tables the way the module will, vectorised over bars.

Levels are compared with a per-slot threshold, step by step, so the
prev_self context uses the generated previous step (wrapping from the
last step of the previous cycle; generation runs two cycles and keeps the
second, which is the steady state the module plays).
"""
import numpy as np

import model


def ctx_ids(ksh_step, step, prev_self, extra=0):
    return ksh_step + 8 * step + 128 * prev_self + 256 * extra


def blend(table_p, rw, ids):
    """table_p: (R, nctx); rw: (N, R); ids: (N,) -> (N,)"""
    return (rw * table_p[:, ids].T).sum(1)


def run(levels_fn, ksh, n_slots, thresholds, method='independent', cap=2, chaos=None, penalty=0.0):
    """levels_fn(slot, step, prev_self(N,), same_step_hits(N, n_slots)) -> (N,) levels.
    thresholds: (n_slots,) or (N, n_slots). Returns hits (N, n_slots, 16)."""
    N = ksh.shape[0]
    thr = np.broadcast_to(np.asarray(thresholds, float), (N, n_slots))
    out = np.zeros((N, n_slots, 16), bool)
    prev = np.zeros((N, n_slots), int)
    for cycle in range(2):
        for step in range(16):
            cur = np.zeros((N, n_slots), bool)
            margin = np.full((N, n_slots), -np.inf)
            for s in range(n_slots):
                lv = levels_fn(s, step, prev[:, s], cur)
                if chaos is not None:
                    lv = lv + chaos[:, s, step]
                m = lv - thr[:, s]
                if method == 'penalty' and s > 0:
                    m = m - penalty * cur[:, :s].sum(1)
                margin[:, s] = m
                fire = m > 0
                if method == 'sequential':
                    cur[:, s] = fire      # later slots see it
                else:
                    cur[:, s] = fire
            if method == 'single':
                best = margin.argmax(1)
                ok = margin.max(1) > 0
                cur = np.zeros_like(cur)
                cur[np.arange(N)[ok], best[ok]] = True
            elif method == 'cap':
                order = np.argsort(-margin, 1)
                keep = np.zeros_like(cur)
                for k in range(cap):
                    idx = order[:, k]
                    keep[np.arange(N), idx] = margin[np.arange(N), idx] > 0
                cur = keep
            out[:, :, step] = cur
            prev = cur.astype(int)
    return out
