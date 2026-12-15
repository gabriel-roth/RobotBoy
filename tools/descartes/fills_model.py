"""Ways of generating fills, compared on held-out songs.
   python fills_model.py <data dir>      -> prints the comparison, writes fill_nodes.npz

A fill is 5 voices (K S H TH TL) x 16 sixteenths; steps before its start are
"not observed". Models:
  table    P(hit | voice, step): each voice and step on its own (how percussion works)
  +region  the same per Grids map node (5 x 5), where the groove before the fill sits
  nodes    a mixture of N whole-bar fill shapes, each a level map like a Grids node
  chain    P(this step's strokes | last step's strokes, step)
"""
import sys
import zlib
import numpy as np
from project import project

NVO = 5
LOG2 = np.log(2)


def load(data):
    z = np.load(data + '/fills.npz')
    f = z['fill'] > 0
    h = (f[:, :, ::2] | f[:, :, 1::2])
    X = h[:, :NVO]
    v = np.maximum(z['fill'][:, :, ::2], z['fill'][:, :, 1::2])[:, :NVO]
    st = z['start']
    M = np.arange(16)[None] >= st[:, None]
    G = z['groove']
    song = z['song']
    u = np.array([zlib.crc32(str(int(s)).encode()) % 5 for s in song]) == 0
    masks = {k: (G[:, i] * (1 << np.arange(16))).sum(1) for i, k in enumerate('ksh')}
    xy, cost, _ = project(masks)
    _, inv, cnt = np.unique(song, return_inverse=True, return_counts=True)
    w = 1 / np.sqrt(cnt[inv])                            # many-fill songs count less per fill
    return dict(X=X, V=v, M=M, G=G, st=st, xy=xy, test=u, w=w, crash=z['crash'], song=song)


def bern(X, P):
    P = np.clip(P, 1e-4, 1 - 1e-4)
    return np.where(X, np.log(P), np.log(1 - P))


def region(xy):
    return np.clip(np.round(xy / 64), 0, 4).astype(int) @ [5, 1]


def table(X, M, w, groups=None, ng=1, a=15):
    n = np.einsum('n,ns->s', w, M); h = np.einsum('n,nvs,ns->vs', w, X, M)
    P = (h + .5) / (n + 1)
    if groups is None:
        return P[None]
    out = []
    for g in range(ng):
        s = groups == g
        out.append((np.einsum('n,nvs,ns->vs', w[s], X[s], M[s]) + a * P) / (np.einsum('n,ns->s', w[s], M[s]) + a))
    return np.array(out)


def mixture(X, M, w, K, seed=0, it=80, a=1.0):
    """EM over Bernoulli shapes with the steps before each start missing."""
    rng = np.random.RandomState(seed)
    base = table(X, M, w)[0]
    R = rng.dirichlet(np.full(K, .1), len(X))
    Xf, Mf = X.astype(float), M.astype(float)
    for _ in range(it):
        Rw = R * w[:, None]
        n = Rw.T @ Mf                                    # K, 16
        h = np.einsum('nk,nvs,ns->kvs', Rw, Xf, Mf, optimize=True)
        P = (h + a * base) / (n[:, None] + a)
        pi = (Rw.sum(0) + .5); pi /= pi.sum()
        L = mix_ll(Xf, Mf, P) + np.log(pi)
        m = L.max(1, keepdims=True)
        R = np.exp(L - m); R /= R.sum(1, keepdims=True)
    return P, pi, R


def mix_ll(X, M, P):
    P = np.clip(P, 1e-3, 1 - 1e-3)
    lo, l1 = np.log(1 - P), np.log(P) - np.log(1 - P)
    XM = X * M[:, None]
    return np.einsum('nvs,kvs->nk', XM, l1, optimize=True) + np.einsum('ns,kvs->nk', M, lo, optimize=True)


def states(X):
    return np.einsum('nvs,v->ns', X, 1 << np.arange(NVO)).astype(int)


def chain(X, M, w, st, a=8):
    """P(state | prev state, step), backing off to P(state | prev) and P(state | step)."""
    S = states(X); n = 32
    c3 = np.zeros((17, n, n))
    prev = np.c_[np.full(len(S), 0), S[:, :-1]]
    for s in range(16):
        k = M[:, s]
        pv = np.where(st[k] == s, 0, prev[k, s])
        np.add.at(c3[s], (pv, S[k, s]), w[k])
    c2 = c3.sum(0); c1 = c3.sum(1)
    p1 = (c1 + .05) / (c1.sum(-1, keepdims=True) + .05 * n)
    p2 = (c2 + a * c1.sum(0) / c1.sum()) / (c2.sum(-1, keepdims=True) + a)
    mixd = .5 * p1[:, None] + .5 * p2[None]
    return (c3 + a * mixd) / (c3.sum(-1, keepdims=True) + a)


def stats(X, st):
    """Shape statistics over the steps inside the fill."""
    M = np.arange(16)[None] >= st[:, None]
    X = X & M[:, None]
    hand = X[:, 1] | X[:, 3] | X[:, 4]
    n = M.sum()
    run = (hand[:, 1:] & hand[:, :-1]).sum() / max(hand[:, :-1].sum(), 1)
    hi, lo = X[:, 3], X[:, 4]
    pos = np.arange(16)
    both = hi.any(1) & lo.any(1)
    mean = lambda a: (a * pos).sum(1) / np.maximum(a.sum(1), 1)
    fall = (mean(lo[both]) > mean(hi[both])).mean() if both.any() else 0
    return dict(hand=hand.sum() / n, snare=X[:, 1].sum() / n, toms=(hi.sum() + lo.sum()) / n, kick=X[:, 0].sum() / n,
                hat=X[:, 2].sum() / n, run=run, fall=fall)


def nearest(X, st, Y, Yst):
    """Mean share of a pattern's hits and gaps that differ from the closest real fill
    of at least that length, per hit."""
    out = []
    for x, s in zip(X, st):
        c = Y[Yst <= s][:, :, s:]
        d = (c != x[None, :, s:]).sum((1, 2)).min()
        out.append(d / max(x[:, s:].sum(), 1))
    return np.mean(out)


def main():
    data = sys.argv[1]
    d = load(data)
    tr, te = ~d['test'], d['test']
    X, M, w, st = d['X'], d['M'], d['w'], d['st']
    nstep = (M[te] * w[te, None]).sum()
    bits = lambda ll: -(ll * w[te]).sum() / nstep / LOG2
    reg = region(d['xy'])
    print(f'{tr.sum()} training fills, {te.sum()} held out;', 'fills per map node min/median', np.sort(np.bincount(reg[tr], minlength=25))[[0, 12]])
    s_ll = lambda P: (bern(X[te], P) * M[te][:, None]).sum((1, 2))
    print('bits per step on held-out fills (lower is better)')
    P0 = table(X[tr], M[tr], w[tr]); print('  table            %.3f' % bits(s_ll(P0[0][None])))
    P1 = table(X[tr], M[tr], w[tr], reg[tr], 25); print('  table + region   %.3f' % bits(s_ll(P1[reg[te]])))
    # kick and hat given the groove's own hit there
    k = {}
    for v, name in ((0, 'kick'), (1, 'snare'), (2, 'hat')):
        g = d['G'][:, v]
        a = [(X[tr][:, v] & M[tr] & (g[tr] == q)).sum() / (M[tr] & (g[tr] == q)).sum() for q in (True, False)]
        k[name] = a
    print('  P(hit in fill | groove hits / rests there):', {n: [round(float(x), 2) for x in a] for n, a in k.items()})
    mixes = {}
    for K in (8, 16, 25, 50, 100):
        P, pi, R = mixture(X[tr], M[tr], w[tr], K)
        L = mix_ll(X[te].astype(float), M[te].astype(float), P) + np.log(pi)
        m = L.max(1); ll = m + np.log(np.exp(L - m[:, None]).sum(1))
        # does the groove's map position say which shape?
        Rr = np.array([(R * w[tr, None])[reg[tr] == r].sum(0) for r in range(25)]) + 10 * pi
        pr = Rr / Rr.sum(1, keepdims=True)
        L2 = mix_ll(X[te].astype(float), M[te].astype(float), P) + np.log(pr[reg[te]])
        m2 = L2.max(1); ll2 = m2 + np.log(np.exp(L2 - m2[:, None]).sum(1))
        print('  %3d nodes        %.3f   picked by region %.3f' % (K, bits(ll), bits(ll2)))
        mixes[K] = (P, pi, pr)
    T = chain(X[tr], M[tr], w[tr], st[tr])
    S = states(X); prev = np.c_[np.zeros(len(S), int), S[:, :-1]]
    ll = np.zeros(len(S))
    for s in range(16):
        pv = np.where(st == s, 0, prev[:, s])
        ll += np.where(M[:, s], np.log(T[s, pv, S[:, s]]), 0)
    print('  chain            %.3f' % bits(ll[te]))

    # what the module would play: deterministic, at the real fills' mean hit count per voice
    rng = np.random.RandomState(1)
    n = 600
    pick = rng.choice(np.nonzero(te)[0], n)
    sts, regs = st[pick], reg[pick]
    real = X[pick]
    rate = np.array([(X[tr][:, v] & M[tr]).sum() / M[tr].sum() for v in range(NVO)])

    def threshold(P):
        """Per-voice threshold that plays `rate` of steps over the set."""
        A = np.stack([P[i] for i in range(len(P))]); out = np.zeros_like(A, bool)
        mk = np.arange(16)[None] >= sts[:, None]
        for v in range(NVO):
            vals = np.sort(A[:, v][mk])[::-1]
            out[:, v] = A[:, v] >= max(vals[min(int(rate[v] * len(vals)), len(vals) - 1)], 1e-9)
        return out
    gen = {'real (held out)': real, 'table': threshold(np.repeat(P0, n, 0)), 'table + region': threshold(P1[regs])}
    for K in (25, 50):
        P, pi, pr = mixes[K]
        gen[f'{K} nodes'] = threshold(P[[rng.choice(K, p=pr[r]) for r in regs]])
    c = np.zeros((n, NVO, 16), bool)
    for i in range(n):
        pv = 0
        for s in range(sts[i], 16):
            pv = rng.choice(32, p=T[s, pv]); c[i, :, s] = (pv >> np.arange(NVO)) & 1
    gen['chain (random)'] = c
    gen['coin flips at table odds'] = rng.rand(n, NVO, 16) < P0
    print('\npatterns as played   ' + ''.join(f'{k:>7}' for k in stats(real, sts)) + '  distance  distinct')
    for name, g in gen.items():
        s = stats(g, sts)
        m = np.arange(16)[None] >= sts[:, None]
        print(f'{name:<25}' + ''.join(f'{v:7.2f}' for v in s.values()) +
              f'{nearest(g, sts, X[tr], st[tr]):8.2f}{len(set(np.packbits(g & m[:, None], axis=None).reshape(n, -1).tobytes()[i*10:i*10+10] for i in range(n))):10d}')
    return d, mixes, T


if __name__ == '__main__':
    main()
