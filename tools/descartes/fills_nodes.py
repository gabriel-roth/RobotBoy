"""Fit the fill shapes that would go in a module and describe them.
   python fills_nodes.py <data dir> [K]     -> fill_nodes.npz"""
import sys
import numpy as np
import fills_model as fm

data = sys.argv[1]; K = int(sys.argv[2]) if len(sys.argv) > 2 else 50
d = fm.load(data)
X, M, w, st, G = d['X'], d['M'], d['w'], d['st'], d['G']
z = np.load(data + '/fills.npz')
f = z['fill'] > 0; h16 = f[:, :, ::2] | f[:, :, 1::2]

# 1. what the parts that aren't the fill do during it
for v, name in ((0, 'kick'), (2, 'hat'), (6, 'other percussion')):
    g = G[:, v] & M; has = g.sum(1) >= 2
    keep = (h16[:, v] & g).sum(1)[has] / g.sum(1)[has]
    print(f'{name:<17} of the groove\'s hits kept per fill: none {np.mean(keep < .1):.0%}, some {np.mean((keep >= .1) & (keep <= .9)):.0%}, all {np.mean(keep > .9):.0%}  ({has.sum()} fills)')
beat = np.arange(16) % 4 == 0
for nm, m in (('on beats', beat), ('off beats', ~beat)):
    g = G[:, 0] & M & m
    print(f'kick kept {nm}: {(X[:, 0] & g).sum() / g.sum():.0%}')

# 2. shapes from all songs (restarts; best fit kept), with loudness
best = None
for seed in range(6):
    P, pi, R = fm.mixture(X, M, w, K, seed=seed, it=120)
    L = fm.mix_ll(X.astype(float), M.astype(float), P) + np.log(pi)
    m = L.max(1); ll = (w * (m + np.log(np.exp(L - m[:, None]).sum(1)))).sum()
    if best is None or ll > best[0]: best = (ll, P, pi, R)
_, P, pi, R = best
V = d['V'].astype(float); vmax = np.maximum(V.max((1, 2), keepdims=True), 1)
XM = X * M[:, None]
vel = np.einsum('nk,nvs->kvs', R, V / vmax * XM) / np.maximum(np.einsum('nk,nvs->kvs', R, XM.astype(float)), 1e-3)
top = R.argmax(1)
nf = np.bincount(top, minlength=K); ns = np.array([len(set(d['song'][top == k])) for k in range(K)])
print(f'{K} shapes; fills behind each: min {nf.min()} median {int(np.median(nf))}; songs: min {ns.min()} median {int(np.median(ns))}')
# does thresholding a shape give back one corpus fill exactly?
print('hits per one-bar fill (S+toms) as the threshold moves:', {t: round(float((P[:, [1, 3, 4]] > t).sum((1, 2)).mean()), 1) for t in (.9, .75, .5, .35, .2, .1)})
for n in (4, 8, 12, 16):
    e = [(P[k, [1, 3, 4], 16 - n:] > .5).sum() for k in range(K)]
    print(f'  last {n:>2} sixteenths: S+tom hits at .5  mean {np.mean(e):.1f}, shapes with fewer than 2: {sum(x < 2 for x in e)}')
order = np.argsort(-(P[:, 3:5].sum((1, 2)) / P[:, [1, 3, 4]].sum((1, 2))))
P, pi, vel, nf, ns = P[order], pi[order], vel[order], nf[order], ns[order]
np.savez_compressed(data + '/fill_nodes.npz', level=np.round(P * 255).astype(np.uint8), vel=vel, weight=pi, fills=nf, songs=ns)
for k in range(0, K, max(K // 8, 1)):
    print(f'\nshape {k}: {nf[k]} fills, {ns[k]} songs')
    for v in range(5):
        print(f'  {"K S H TH TL".split()[v]:>2} ' + ''.join(('X' if p > .5 else 'o' if p > .25 else '.') + (' ' if i % 4 == 3 else '') for i, p in enumerate(P[k, v])))
