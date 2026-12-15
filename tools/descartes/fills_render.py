"""Listening page for the fills study.  python fills_render.py <local/descartes dir>
Grooves come from the reference engine; fills are laid over them from fill_nodes.npz."""
import base64
import html
import os
import subprocess
import sys
import numpy as np

import engine
import render4
import render

R = sys.argv[1]; OUT = R + '/report-fills'; os.makedirs(OUT, exist_ok=True)
SR = render.SR; BPM = 112; STEP = 60 / BPM / 4
t4 = np.load(R + '/data/tables4.npz'); N = np.load(R + '/data/fill_nodes.npz')
LV, VEL, W, NF = N['level'] / 255., N['vel'], N['weight'], N['fills']
TAB = [k for k in t4.files if t4[k].ndim == 3][0]; THR = [k for k in t4.files if t4[k].ndim >= 4][0]
ROWS = ['K', 'S', 'H', 'HAND HI', 'HAND LO', 'BELL', 'SHAKER', 'CRASH']
POS = {'A': (16, 16), 'B': (128, 128), 'C': (240, 240)}
RATIO = 128
BASE = (128, 128, 128)


def tom(f0, tau):
    n = int(.5 * SR); t = np.arange(n) / SR
    return .6 * np.sin(2 * np.pi * np.cumsum(f0 * (1 + .5 * np.exp(-t / .03))) / SR) * np.exp(-t / tau)


def crash():
    n = int(1.4 * SR); x = np.diff(np.random.RandomState(5).randn(n + 1))
    return .16 * x * np.exp(-np.arange(n) / (.4 * SR))


VOICE = {r: render4.make_voice(r) for r in ROWS[:7]}; VOICE['CRASH'] = crash()
TOMS = {**VOICE, 'HAND HI': tom(170, .14), 'HAND LO': tom(95, .2)}


def groove(x, y, nbars, dens=None, chaos=None, ratio=RATIO):
    """(8, 16 nbars) gains: .65 for a hit, 1 for an accent."""
    e = engine.Engine(t4[TAB], t4[THR], config=engine.FOUR); g = np.zeros((8, 16 * nbars))
    for s in range(16 * nbars):
        d = dens(s) if dens else BASE
        t, a = e.tick(x, y, chaos(s) if chaos else 0, d, ratio)
        for i in range(7):
            g[i, s] = t[i] * (1.0 if i < 3 and a[i] else .65 if i < 3 else .8)
    return g


def pick(start, rng, style=None, dens=.5):
    """A shape with something to play from `start` on, by how common it is."""
    hits = (LV[:, [1, 3, 4], start:] > dens).sum((1, 2))
    ok = hits >= max(2, (16 - start) // 2)
    tomshare = LV[:, 3:5].sum((1, 2)) / LV[:, [1, 3, 4]].sum((1, 2))
    if style == 'tom': ok &= tomshare > .45
    if style == 'snare': ok &= tomshare < .15
    p = W * ok
    return rng.choice(len(W), p=p / p.sum())


def lay(g, bar, start, k, dens=.5, fold=False, toms=True, end=True):
    """Lay shape k over bar's last steps. Snare and hands take the shape; kick and
    hat stay where the groove has them if the shape keeps them; the rest carry on."""
    for s in range(start, 16):
        c = bar * 16 + s
        on = LV[k, :, s] > dens; v = np.where(VEL[k, :, s] > .8, 1.0, .65)
        g[0, c] *= LV[k, 0, start:].mean() > .12 and (s % 4 == 0 or on[0])
        g[2, c] *= LV[k, 2, start:].mean() > .25
        g[1, c] = on[1] * v[1]
        if fold:
            g[1, c] = max(g[1, c], *(on[3:5] * v[3:5]))
        else:
            g[3, c], g[4, c] = on[3] * v[3], on[4] * v[4]
    if end:
        g[0, bar * 16 + 16] = 1.0
        g[7, bar * 16 + 16] = 1.0
    return g


def wav(name, g, voices=VOICE):
    n = int(g.shape[1] * STEP * SR); out = np.zeros(n + 2 * SR)
    for i, r in enumerate(ROWS):
        w = voices[r]
        for s in np.nonzero(g[i])[0]:
            p = int(round(s * STEP * SR)); out[p:p + len(w)] += w * g[i, s]
    out = out[:n]; return name, out


sections = []


def section(title, note): sections.append((title, note, []))


def add(name, g, fills=(), voices=VOICE):
    sections[-1][2].append((name, g, fills, wav(name, g, voices)[1]))


NB = 5     # four bars, then the bar the fill leads into
rng = np.random.RandomState(12)
section('1. Learned fill against a density push', 'Four bars, with the last one filling, then one bar back in the groove. The density push is what you can already patch: K/S/H density up and Chaos up for the last two beats.')
for p, (x, y) in POS.items():
    add(f'{p}: no fill', groove(x, y, NB))
    f = range(56, 64)
    add(f'{p}: density push', groove(x, y, NB, lambda s: (215,) * 3 if s in f else BASE, lambda s: 200 if s in f else 0), [(56, 64)])
    add(f'{p}: learned, 2 beats', lay(groove(x, y, NB), 3, 8, pick(8, rng)), [(56, 64)])
    add(f'{p}: learned, whole bar', lay(groove(x, y, NB), 3, 0, pick(0, rng)), [(48, 64)])
x, y = POS['B']
section('2. Variety', 'Eight different 2-beat fills in a row at position B, one every two bars.')
g = groove(x, y, 17)
for i in range(8): lay(g, 2 * i + 1, 8, pick(8, rng))
add('B: eight fills', g, [(32 * i + 24, 32 * i + 32) for i in range(8)])
section('3. Length', 'One shape entered later and later.')
k = int(np.argmax([min((LV[j, [1, 3, 4], s:] > .5).sum() / (16 - s) for s in (0, 8, 12)) * LV[j, 3:5].any() * (LV[j, 3:5] > .5).sum(1).min().clip(0, 1) for j in range(len(W))]))
for b in (1, 2, 4): add(f'{b} beat{"s" if b > 1 else ""}', lay(groove(x, y, NB), 3, 16 - 4 * b, k), [(64 - 4 * b, 64)])
section('4. Fill density', 'One shape with its threshold moved, as the density knobs do for the groove.')
for n, t in (('sparse', .75), ('medium', .5), ('busy', .25)): add(n, lay(groove(x, y, NB), 3, 0, k, t), [(48, 64)])
section('5. Where the toms go', 'The same tom-heavy fill three ways.')
kt = pick(0, np.random.RandomState(3), 'tom')
add('on HANDS, hand drums patched', lay(groove(x, y, NB), 3, 0, kt), [(48, 64)])
add('on HANDS, toms patched', lay(groove(x, y, NB), 3, 0, kt), [(48, 64)], TOMS)
add('folded into SNARE', lay(groove(x, y, NB), 3, 0, kt, fold=True), [(48, 64)])

COL = ['#e8785a', '#e8c15a', '#8fc77f', '#6fb7d6', '#5a86d6', '#c98fd6', '#b0a890', '#ffffff']


def svg(g, fills):
    n = g.shape[1]; a = max(0, n - 48) if n <= 80 else 0; cw = 14 if n <= 80 else 3.4; rh = 11
    s = [f'<svg viewBox="0 0 {64 + (n - a) * cw:.0f} {8 * rh}" role="img" aria-label="step grid">']
    for f0, f1 in fills: s.append(f'<rect x="{64 + (f0 - a) * cw}" y="0" width="{(f1 - f0) * cw}" height="{8 * rh}" fill="#fff" opacity=".1"/>')
    for i, r in enumerate(ROWS):
        s.append(f'<text x="0" y="{i * rh + 9}" font-size="8.5" fill="#aaa">{r}</text>')
        for c in range(a, n):
            if g[i, c]: s.append(f'<rect x="{64 + (c - a) * cw + .5}" y="{i * rh + 1.5}" width="{cw - 1}" height="{rh - 3}" rx="1" fill="{COL[i]}" opacity="{1 if g[i, c] > .9 else .65}"/>')
    for c in range(a, n + 1, 16): s.append(f'<line x1="{64 + (c - a) * cw}" x2="{64 + (c - a) * cw}" y1="0" y2="{8 * rh}" stroke="#777" stroke-width=".7"/>')
    return ''.join(s) + '</svg>'


peak = max(abs(x[3]).max() for s in sections for x in s[2])
h = []
for title, note, ex in sections:
    h.append(f'<h2>{title}</h2><p>{note}</p><div class="g">')
    for name, g, fills, a in ex:
        fn = ''.join(c if c.isalnum() else '_' for c in title[:2] + name)
        assert a.std() > .005
        render.write_wav(f'{OUT}/{fn}.wav', a / peak * .89)
        subprocess.run(['afconvert', '-f', 'm4af', '-d', 'aac', '-b', '96000', f'{OUT}/{fn}.wav', f'{OUT}/{fn}.m4a'], check=True)
        b = base64.b64encode(open(f'{OUT}/{fn}.m4a', 'rb').read()).decode()
        h.append(f'<figure><figcaption>{html.escape(name)}</figcaption>{svg(g, fills)}<audio controls preload="none" src="data:audio/mp4;base64,{b}"></audio></figure>')
    h.append('</div>')
open(OUT + '/index.html', 'w').write('''<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Descartes fills: listening page</title><meta name="claude:search" content="Listening page of short drum loop examples, each with a step grid and an audio player. Compares learned drum fills with no fill and with a density push, then shows variety, length, density and where the toms play. Dark gray page.">
<style>body{background:#2e2e2e;color:#e8e8e8;font:15px/1.45 -apple-system,sans-serif;margin:24px auto;max-width:1150px;box-sizing:border-box;padding:0 16px}h1{font-size:24px}h2{font-size:18px;margin:32px 0 4px}p{margin:0 0 12px;color:#c4c4c4;max-width:75ch}.g{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,480px),1fr));gap:14px}figure{margin:0;background:#3d3d3d;border-radius:6px;padding:10px}figcaption{font-weight:600;margin-bottom:6px}svg{width:100%;display:block}audio{width:100%;height:32px;margin-top:8px}</style></head><body>
<h1>Descartes fills: listening page</h1><p>112 BPM, Ratio 50%, all densities at noon. Map positions A (16,16), B (128,128), C (240,240). Shaded = the fill. Grids show the last three bars. The crash is a stand-in for whatever you would patch to the fill gate.</p>''' + ''.join(h) + '</body></html>')
print(sum(len(s[2]) for s in sections), 'examples', os.path.getsize(OUT + '/index.html') // 1024, 'KB', 'shape', k, 'tom shape', kt, TAB, THR)
