"""What the fills in fills.npz look like, and whether the detector agrees with
Groove MIDI's hand labels.   python fills_stats.py <data dir>"""
import sys
import numpy as np
from fills_corpus import VOICES

z = np.load(sys.argv[1] + '/fills.npz')
F = z['fill'] > 0; N = z['next'] > 0; G = z['groove']; st = z['start']; n = len(F)
pct = lambda a: f'{100 * np.mean(a):.0f}%'

def bar16(x): return x[:, :, ::2] | x[:, :, 1::2]

print('start (sixteenth):', dict(enumerate(np.bincount(st, minlength=16))))
L = 16 - st
print('length in beats  <=1:', pct(L <= 4), ' 1-2:', pct((L > 4) & (L <= 8)), ' 2-3:', pct((L > 8) & (L <= 12)), ' 3-4:', pct(L > 12))
print('followed by crash on the one:', pct(z['crash']), ' groove returns:', pct(z['back']))
print('fills with toms:', pct([F[i, 3:5, 2 * st[i]:].any() for i in range(n)]),
      ' with any true 32nds:', pct([F[i, 1:5, 2 * st[i] + 1::2].any() for i in range(n)]))
kt = [(F[i, 0, 2 * st[i]:].sum(), G[i, 0, st[i]:].sum()) for i in range(n)]
ht = [(F[i, 2, 2 * st[i]:].sum(), G[i, 2, st[i]:].sum()) for i in range(n)]
print('hits kept in the fill, share of the groove\'s there: kick %.2f  hat %.2f' % tuple(
    sum(a for a, _ in x) / sum(b for _, b in x) for x in (kt, ht)))
g = z['all_gaps']
c = np.bincount(g, minlength=33)[1:33] / len(g)
print('bars between fills:', {i + 1: f'{100 * v:.0f}%' for i, v in enumerate(c) if v > .015})
print('fill is last bar of a 2/4/8 counted from bar 1:', [pct((z['bar'] + 1) % k == 0) for k in (2, 4, 8)], 'chance', ['50%', '25%', '12%'])

# detector vs hand labels: train labelled fills vs ordinary bars, score detected fills vs the bar after
def feats(x):
    h = bar16(x)[:, :5].astype(float)
    q = h.reshape(len(h), 5, 4, 4).sum(3)
    return np.concatenate([q.reshape(len(h), -1), h.any(1).sum(1)[:, None]], 1)

def fit(X, y, it=3000, lr=.1):
    mu, sd = X.mean(0), X.std(0) + 1e-6
    X = np.c_[(X - mu) / sd, np.ones(len(X))]; w = np.zeros(X.shape[1])
    for _ in range(it):
        p = 1 / (1 + np.exp(-X @ w)); w -= lr * (X.T @ (p - y) / len(y) + 1e-3 * w)
    return lambda Z: np.c_[(Z - mu) / sd, np.ones(len(Z))] @ w

lab = z['labelled'] > 0
gm = np.load(sys.argv[1] + '/gmd.npz')
names = [str(s) for s in gm['style_names']]
from fills_corpus import _V
beat = np.array([not s.endswith('-fill') for s in names])[gm['bar_style']]
B = np.zeros((len(beat), 7, 32), bool)
for b, s, nt in zip(gm['ev_bar'], gm['ev_step'], gm['ev_note']):
    if nt in _V: B[b, _V[nt], 2 * s] = True
B = B[beat]
X = np.r_[feats(lab), feats(B)]; y = np.r_[np.ones(len(lab)), np.zeros(len(B))]
rng = np.random.RandomState(0); te = rng.rand(len(y)) < .3
w = np.where(y == 1, 1, len(lab) / len(B))
keep = rng.rand(len(y)) < np.where(y == 1, 1, 2 * len(lab) / len(B))
score = fit(X[~te & keep], y[~te & keep])
from model import auc
print('classifier on held-out hand labels, AUC %.2f' % auc(score(X[te]), y[te]))
print('same classifier, detected fills vs the bar after each, AUC %.2f' % auc(
    score(np.r_[feats(F), feats(N)]), np.r_[np.ones(n), np.zeros(n)]))
r = np.random.RandomState(4)
for i in r.choice(n, 10, replace=False):
    print(f'\n#{i} start {st[i]} crash {z["crash"][i]} x{z["count"][i]}')
    h = bar16(F[i:i + 1])[0]; nx = bar16(N[i:i + 1])[0]
    for v in range(7):
        if G[i, v].any() or h[v].any() or nx[v].any():
            f = lambda a: ''.join(('X' if q else '.') + (' ' if j % 4 == 3 else '') for j, q in enumerate(a))
            print(f'{VOICES[v]:>3} {f(G[i, v])} | {f(h[v])} | {f(nx[v])}')
