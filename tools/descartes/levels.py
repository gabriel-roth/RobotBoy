"""From probability tables to 0..255 levels.

score = P * (P / base) ** lift, base = the slot's P(hit | metric class) over
the whole corpus: lift > 0 favours steps that are characteristic of this
context and region over steps that are common everywhere (the downbeat).

The score is then quantile-mapped per slot over the corpus distribution of
contexts, so a level means "fires in the top (255 - level) / 255 of
situations"; a per-slot scale keeps the corpus's relative densities
(shakers busier than accents).
"""
import numpy as np

import model


def metric_base(d, slot):
    act = d['P'][:, slot].any(1)
    y = d['P'][act, slot]
    m = np.broadcast_to(model.METRIC5[None, :], y.shape)
    n = np.bincount(m.ravel(), minlength=5)
    h = np.bincount(m.ravel(), weights=y.ravel(), minlength=5)
    return h / np.maximum(n, 1)


def context_weights(d, slot, n_regions=5, feature='base'):
    """How often each (region, context) occurs in the corpus bars where the slot plays."""
    rw = model.region_weights(d['xy'], n_regions)
    act = d['P'][:, slot].any(1)
    c, nc, _, _ = model.ctx_features(d, feature, slot=slot)
    w = np.zeros((rw.shape[1], nc))
    for r in range(rw.shape[1]):
        w[r] = np.bincount(c[act].ravel(), weights=np.repeat(rw[act, r], 16), minlength=nc)
    return w


def ctx_metric(nctx=256):
    six = (np.arange(nctx) // 8) % 16
    return model.METRIC5[six]


def make_levels(d, probs, lift=0.0, density_bias=True, per_region=False, feature='base'):
    """probs: (R, n_slots, nctx) -> uint8 levels of the same shape."""
    R = probs.shape[0]
    out = np.zeros(probs.shape, np.uint8)
    mc = ctx_metric(probs.shape[2])
    rates = []
    n_slots = probs.shape[1]
    for s in range(n_slots):
        base = metric_base(d, s)[mc]                                 # (256,)
        score = probs[:, s] * (probs[:, s] / base[None, :]) ** lift
        w = context_weights(d, s, feature=feature)
        # weighted quantile transform: over all regions together, or within
        # each region (every region then fires as often at a given threshold)
        groups = [np.arange(R)] if not per_region else [np.array([r]) for r in range(R)]
        for g in groups:
            flat, wf = score[g].ravel(), w[g].ravel() + 1e-6
            order = np.argsort(flat, kind='stable')
            cdf = np.cumsum(wf[order]); cdf /= cdf[-1]
            q = np.empty_like(cdf); q[order] = cdf
            out[g, s] = np.clip(np.round(255 * q.reshape(score[g].shape)), 0, 255).astype(np.uint8)
        act = d['P'][:, s].any(1)
        rates.append(d['P'][act, s].mean())
    if density_bias:
        # scale each slot's distance from the top by its corpus hit rate
        # relative to the busiest slot: at any threshold a slot fires on
        # rate_s / rate_max of the share the busiest slot does
        rates = np.array(rates)
        for s in range(n_slots):
            rho = rates[s] / rates.max()
            v = 255 - np.round((255 - out[:, s].astype(float)) / rho)
            out[:, s] = np.clip(v, 0, 255).astype(np.uint8)
    return out
