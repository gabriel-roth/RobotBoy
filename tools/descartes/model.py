"""Conditional percussion tables: P(slot hits on a step | context, map region).

A slot's table is learned from the bars in which that slot plays at all, so
it describes the shape of the part, not whether a song has congas. How much
of it plays is the module's threshold, set by Ratio and Density.
"""
import zlib

import numpy as np

from dataset import bits, PERC

# Slot definitions (see the design doc for the profiles that motivated them).
# '3out' is the shipped model (role clusters); '4out' learns each output from
# its own instruments' hits (design doc, "Four percussion outputs"). The order
# is the evaluation order: collision penalties apply to later slots.
SLOT_SETS = {
    '3out': [
        ('drums', [60, 61, 62, 63, 64, 65, 66]),                    # bongos, congas, timbales
        ('accents', [37, 39, 53, 56, 67, 68, 75, 76, 77, 81]),       # rim, clap, bells, wood, claves, agogo, open tri
        ('shakers', [54, 69, 70, 73, 74, 80, 82]),                   # tambourine, cabasa, maracas, guiro, mute tri, shaker
    ],
    '4out': [
        ('HAND HI', [60, 62, 63, 65]),                               # hi bongo, mute/open hi conga, hi timbale
        ('HAND LO', [61, 64, 66]),                                   # lo bongo, low conga, lo timbale
        ('BELL', [56, 67, 68, 75, 76, 77]),                          # cowbell, agogos, claves, wood blocks
        ('SHAKER', [54, 69, 70, 82, 73, 74, 80, 81]),                # tambourine, cabasa, maracas, shaker, guiros, triangles
    ],
}
SLOTS = SLOT_SETS['3out']

METRIC = np.array([0, 3, 2, 3, 1, 3, 2, 3, 1, 3, 2, 3, 1, 3, 2, 3])   # downbeat, beat, 8th, 16th
METRIC5 = np.array([0, 4, 3, 4, 2, 4, 3, 4, 1, 4, 3, 4, 2, 4, 3, 4])  # bar, half, beat, 8th, 16th


def load(data_dir, slots='3out'):
    """Corpus bars with d['P'] (N, n_slots, 16) for the named slot set."""
    d = dict(np.load(data_dir + '/bars.npz'))
    p = np.load(data_dir + '/proj.npz')
    d['xy'] = p['xy']
    d['fit'] = p['cost']
    K, S, H = bits(d['k']), bits(d['s']), bits(d['h'])
    d['K'], d['S'], d['H'] = K, S, H
    col = {c: i for i, c in enumerate(PERC)}
    masks = []
    for _, notes in SLOT_SETS[slots]:
        m = np.zeros(len(K), np.int64)
        for c in notes:
            m |= d['perc'][:, col[c]]
        masks.append(bits(m))
    d['P'] = np.stack(masks, 1)                       # (N, n_slots, 16)
    d['slot_names'] = [n for n, _ in SLOT_SETS[slots]]
    # accent: the step's K/S/H hit is among that part's loudest in the bar
    acc = np.zeros_like(K)
    for part, v in (('K', d['kv']), ('S', d['sv']), ('H', d['hv'])):
        hit = d[part]
        vmax = v.max(1, keepdims=True).astype(int)
        acc |= hit & (v.astype(int) >= vmax - 8) & (vmax > 0)
    d['A'] = acc
    # song-level split, stable across runs
    songs = d['song']
    h = np.array([zlib.crc32(str(int(s)).encode()) % 5 for s in range(songs.max() + 1)])
    d['test'] = h[songs] == 0
    return d


# ---------------------------------------------------------------- contexts

def ksh(d):
    return d['K'] * 1 + d['S'] * 2 + d['H'] * 4                       # (N, 16) 0..7


def ctx_features(d, name, slot=None, prev_slots=None):
    """Context ids (N, 16) and their count, plus a backoff context for smoothing."""
    c = ksh(d)
    pos = np.arange(16)[None, :]
    N = len(c)
    if name == 'metric':
        full, nf = c + 8 * METRIC5[None, :], 40
        back, nb = METRIC5[None, :].repeat(N, 0), 5
        return full, nf, back, nb
    base = c + 8 * pos                                               # 128
    back = (c + 8 * METRIC5[None, :])                                # 40
    nb = 40
    if name == 'base':
        return base, 128, back, nb
    if name == 'next_snare':
        nxt = np.roll(d['S'], -1, 1).astype(int)
        return base + 128 * nxt, 256, back, nb
    if name == 'accent':
        return base + 128 * d['A'].astype(int), 256, back, nb
    if name == 'prev_ksh':
        prev = np.roll(c, 1, 1)
        return base + 128 * prev, 1024, back, nb
    if name == 'neighbours':
        prev, nxt = np.roll(c, 1, 1), np.roll(c, -1, 1)
        return base + 128 * (prev + 8 * nxt), 8192, back, nb
    if name == 'prev_self':
        prev = np.roll(d['P'][:, slot], 1, 1).astype(int)
        return base + 128 * prev, 256, back, nb
    if name == 'sequential':
        # condition on the lower-numbered slots on this step
        extra = np.zeros_like(c)
        for i, s in enumerate(prev_slots or []):
            extra += d['P'][:, s].astype(int) << i
        n = 1 << len(prev_slots or [])
        return base + 128 * extra, 128 * n, back, nb
    raise ValueError(name)


# ---------------------------------------------------------------- regions

def region_weights(xy, n):
    """Bilinear weights (N, n*n) over an n x n grid of regions spanning the map.
    The grid is node-aligned: n=5 puts one region on each Grids node."""
    N = len(xy)
    if n == 1:
        return np.ones((N, 1))
    g = xy / 256.0 * (n - 1)
    i0 = np.clip(np.floor(g).astype(int), 0, n - 2)
    f = g - i0
    w = np.zeros((N, n * n))
    for di in (0, 1):
        for dj in (0, 1):
            wi = f[:, 0] if di else 1 - f[:, 0]
            wj = f[:, 1] if dj else 1 - f[:, 1]
            w[np.arange(N), (i0[:, 0] + di) * n + (i0[:, 1] + dj)] += wi * wj
    return w


# ---------------------------------------------------------------- fitting

class Table:
    """Hierarchically smoothed P(hit | context, region)."""

    def __init__(self, ctx, nctx, back, nback, hit, rw, alpha=20.0, alpha_g=20.0):
        R = rw.shape[1]
        flat = ctx.ravel()
        hitf = hit.ravel().astype(float)
        bflat = back.ravel()
        # backoff level
        nb = np.bincount(bflat, minlength=nback).astype(float)
        hb = np.bincount(bflat, weights=hitf, minlength=nback)
        base_rate = hitf.mean()
        pb = (hb + 5 * base_rate) / (nb + 5)
        # map each full context to its backoff context (first occurrence)
        ctx_back = np.zeros(nctx, int)
        ctx_back[flat] = bflat
        # global level
        ng = np.bincount(flat, minlength=nctx).astype(float)
        hg = np.bincount(flat, weights=hitf, minlength=nctx)
        pg = (hg + alpha_g * pb[ctx_back]) / (ng + alpha_g)
        # regional level: each bar contributes to regions by its weights
        nr = np.zeros((R, nctx))
        hr = np.zeros((R, nctx))
        for r in range(R):
            wr = np.repeat(rw[:, r], ctx.shape[1])
            if wr.sum() == 0:
                continue
            nr[r] = np.bincount(flat, weights=wr, minlength=nctx)
            hr[r] = np.bincount(flat, weights=wr * hitf, minlength=nctx)
        self.p = (hr + alpha * pg[None, :]) / (nr + alpha)            # (R, nctx)
        self.n = nr
        self.pg = pg

    def predict(self, ctx, rw):
        """Blend regional tables by the bars' region weights: (N, 16)."""
        if rw.shape[1] == 1:
            return self.p[0][ctx]
        return np.einsum('nr,rns->ns', rw, self.p[:, ctx])

    def coverage(self, ctx, rw, k=10):
        """Fraction of steps whose dominant region has < k (weighted) training cases."""
        r = rw.argmax(1)
        return (self.n[r[:, None], ctx] < k).mean()


def auc(score, label):
    """Rank AUC (ties averaged)."""
    from scipy.stats import rankdata
    s = score.ravel(); l = label.ravel().astype(bool)
    r = rankdata(s)
    npos = l.sum(); nneg = len(l) - npos
    return (r[l].sum() - npos * (npos + 1) / 2) / (npos * nneg)


def logloss(p, y):
    p = np.clip(p.ravel(), 1e-6, 1 - 1e-6); y = y.ravel()
    return -(y * np.log2(p) + (1 - y) * np.log2(1 - p)).mean()
