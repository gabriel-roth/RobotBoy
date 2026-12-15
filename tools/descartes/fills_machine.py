"""Machine-style fills: rules applied to the pattern that's already playing.
No corpus.  python fills_machine.py <local/descartes dir> -> report-fills-machine/index.html

Patterns are (voices, ticks), 96 ticks a bar (24 PPQN), so ratchets and triplets fit.
"""
import base64
import html
import os
import subprocess
import sys
import numpy as np

import engine
import gridsmap
import render

R = sys.argv[1]; OUT = R + '/report-fills-machine'; os.makedirs(OUT, exist_ok=True)
SR = render.SR; BPM = 126; TICK = 60 / BPM / 24; T16 = 6; BAR = 96
t4 = np.load(R + '/data/tables4.npz')
ROWS = ['K', 'S', 'H', 'HAND HI', 'HAND LO', 'BELL', 'SHAKER']
K, S, H, HI, LO, BE, SH = range(7)
DENS = (128, 128, 128)


# ---- sounds: plain drum machine voices
def env(n, tau): return np.exp(-np.arange(n) / (tau * SR))
def noise(n, seed): return np.random.RandomState(seed).randn(n)
def hp(x, k=1):
    for _ in range(k): x = np.diff(x, prepend=0) / 1.4
    return x
def sine(f, n): return np.sin(2 * np.pi * np.cumsum(np.broadcast_to(f, n)) / SR)


def voices():
    n = int(.4 * SR); t = np.arange(n) / SR
    kick = sine(48 + 190 * np.exp(-t / .018), n) * env(n, .13) + .25 * hp(noise(n, 1)) * env(n, .002)
    m = int(.25 * SR); tm = np.arange(m) / SR
    clap = sum(np.roll(hp(noise(m, 2)) * env(m, .006), int(d * SR)) * (np.arange(m) >= int(d * SR)) for d in (0, .011, .022)) + hp(noise(m, 3)) * env(m, .06) * .6
    snare = .5 * clap + .45 * sine(190 + 60 * np.exp(-tm / .01), m) * env(m, .045)
    hat = hp(noise(int(.09 * SR), 4), 3) * env(int(.09 * SR), .016)
    drum = lambda f: sine(f * (1 + .6 * np.exp(-tm / .02)), m) * env(m, .07)
    sq = lambda f: np.sign(np.sin(2 * np.pi * f * tm))
    bell = (sq(540) + sq(800)) * env(m, .05)
    sh = hp(noise(int(.05 * SR), 5), 2) * env(int(.05 * SR), .012)
    return [.95 * kick, .5 * snare, .22 * hat, .4 * drum(330), .45 * drum(165), .09 * bell, .2 * sh]


V = voices()


def groove(x, y, nbars, ratio, dens=DENS):
    e = engine.Engine(t4['levels'], t4['thresholds'], config=engine.FOUR)
    g = np.zeros((7, BAR * nbars))
    for s in range(16 * nbars):
        t, a = e.tick(x, y, 0, dens, ratio)
        for i in range(7): g[i, s * T16] = t[i] * (1 if i < 3 and a[i] else .7)
    return g


# ---- the rules. Each edits bar `b` from sixteenth `st` to its end, in place.
def win(b, st): return b * BAR + st * T16, (b + 1) * BAR


def repeat(g, b, st, n=2):
    """Beat repeat: the first n sixteenths of the fill over and over."""
    a, z = win(b, st); c = g[:, a:a + n * T16].copy()
    if not c[:2].any(): c[K, 0] = .7
    for i in range(a, z): g[:, i] = c[:, (i - a) % (n * T16)]


def halve(g, b, st):
    """Beat repeat whose loop halves: the closing rush."""
    a, z = win(b, st); src = g[:, b * BAR:(b + 1) * BAR].copy()
    p, n = a, (z - a) // 2
    while p < z:
        n = max(n, 3); c = src[:, :n].copy(); c[K, 0] = max(c[K, 0], .7)
        for _ in range(2 if n == 3 else 1):
            w = min(n, z - p)
            if w > 0: g[:, p:p + w] = c[:, :w]
            p += n
        n //= 2


def ratchet(g, b, st, parts=(S, H), div=(2, 2, 3, 4)):
    """Hits already there retrigger, faster toward the end."""
    a, z = win(b, st); q = (z - a) / len(div)
    for v in parts:
        for i in np.nonzero(g[v, a:z])[0] + a:
            d = div[int((i - a) // q)]
            for j in range(1, d): g[v, i + j * T16 // d] = .55


def roll(g, b, st):
    """Snare roll that rises: eighths or sixteenths, then 32nds for the last quarter."""
    a, z = win(b, st); g[S, a:z] = 0
    L = z - a; p = a
    while p < z:
        u = (p - a) / L
        g[S, p] = .3 + .7 * u
        p += T16 if u < .75 else T16 // 2


def drop(g, b, st, parts=(K,)):
    """Parts fall silent, so their return is the landing."""
    a, z = win(b, st)
    for v in parts: g[v, a:z] = 0


def threes(g, b, st):
    """Snare and kick trade in threes against the bar."""
    a, z = win(b, st); n = (z - a) // T16; g[:2, a:z] = 0
    for i in range(n):
        j = i % 3 if n > 4 else i
        if j == 0: g[S, a + i * T16] = 1
        elif j == 2 or (n <= 4 and j == 3): g[K, a + i * T16] = .7


def swap(g, b, st):
    """The hat's rhythm moves to the snare and the hands, the kick's to the bell."""
    a, z = win(b, st); c = g[:, a:z].copy(); g[:, a:z] = 0
    h = np.nonzero(c[H] + c[SH])[0]
    for i, p in enumerate(h): g[(S, HI, LO)[i % 3], a + p] = .8
    g[BE, a:z] = c[K]; g[K, a] = .7


def dropcut(g, b, st):
    """Everything stops but one snare on the last sixteenths."""
    a, z = win(b, st); g[:, a:z] = 0
    g[S, z - 2 * T16] = .6; g[S, z - T16] = 1


# Fills that add: the groove plays on and hits land on top. One level throughout,
# since the module's outputs are plain triggers.
def put(g, v, t, gain=.75):
    if not g[v, t]: g[v, t] = gain


def double(g, b, st):
    """The stretch leading into the bar line again at twice the speed, over the groove."""
    a, z = win(b, st); n = min(2 * (z - a), BAR); c = g[:, z - n:z].copy()
    for v in range(7):
        for t in np.nonzero(c[v])[0]:
            for o in range(a, z, n // 2): put(g, v, o + t // 2)


def gaps(g, b, st):
    """Hands play every sixteenth the kick and snare leave empty, high high low."""
    a, z = win(b, st); i = 0
    for t in range(a, z, T16):
        if not g[K, t] and not g[S, t]:
            put(g, (HI, HI, LO)[i % 3], t); i += 1


def echo(g, b, st):
    """Snare, hands and bell repeat three and six sixteenths later."""
    a, z = win(b, st); c = g.copy()
    for v in (S, HI, LO, BE):
        for t in range(a, z, T16):
            if any(t - d * T16 >= 0 and c[v, t - d * T16] for d in (3, 6)): put(g, v, t)


def build(g, b, st):
    """Parts join one at a time in sixteenths: hat, low hand, snare, kick."""
    a, z = win(b, st); q = (z - a) // 4
    for i, v in enumerate((H, LO, S, K)):
        for t in range(a + i * q, z, T16): put(g, v, t)


def room(f, parts):
    """In a busy groove (over BUSY hits a beat in all) `parts`, which aren't the fill's own,
    drop out, first listed first, until those left play no more than ROOM a beat."""
    def go(g, b, st):
        a, z = win(b, st); left = [int((g[v, a:z] > 0).sum()) for v in parts]
        for i, v in enumerate(parts if (g[:, a:z] > 0).sum() > BUSY * (16 - st) // 4 else ()):
            if sum(left[i:]) <= ROOM * (16 - st) // 4: break
            g[v, a:z] = 0
        f(g, b, st)
    return go


BUSY, ROOM = 4, 1
def dr(g, b, st): drop(g, b, st); roll(g, b, st)
def dt(g, b, st): drop(g, b, st); ratchet(g, b, st, (S, H, SH), (2, 2, 4, 4))


RULES = [('repeat', 'Repeat', repeat, 'The first eighth of the fill loops.'),
         ('halve', 'Rush', halve, 'The loop halves each time, down to 32nds.'),
         ('ratchet', 'Ratchet', ratchet, 'Snare and hat hits retrigger, up to four per step.'),
         ('roll', 'Roll', dr, 'Snare sixteenths rising to 32nds over no kick.'),
         ('threes', 'Threes', threes, 'Snare and kick trade in threes against the bar.'),
         ('swap', 'Swap', swap, 'The hat rhythm moves to snare and hands, the kick to bell.'),
         ('cut', 'Cut', dropcut, 'Silence, then two snares.')]


DENSER = [('double', 'Double', double, 'The whole bar squeezed to twice the speed, over the groove.'),
          ('gaps', 'Gaps', gaps, 'Hands play every sixteenth that kick and snare leave empty.'),
          ('echo', 'Echo', echo, 'Snare, hands and bell repeat three and six steps later.'),
          ('build', 'Build', build, 'Sixteenths pile up: hat, then low hand, snare and kick.')]


# The fills that get lost in a busy groove, with room made for them
ROOMY = {'Threes': room(threes, (SH, BE, HI, LO, H)), 'Echo': room(echo, (SH, H)), 'Gaps': room(gaps, (SH, BE, H)),
         'Ratchet': room(ratchet, (SH, BE, HI, LO)), 'Roll': room(dr, (SH, BE, HI, LO, H)), 'Build': room(build, (SH, BE, HI))}


def spots():
    """Map positions with contrasting grooves at noon densities."""
    best = {}
    for x, y in gridsmap.position_grid(16):
        f = gridsmap.fires(gridsmap.levels(x, y), DENS)[:, ::2]
        k, s, h = f
        four = -10 * (~k[[0, 4, 8, 12]]).sum() - 2 * k.sum() + 2 * h[[2, 6, 10, 14]].sum() + 3 * s[[4, 12]].sum()
        brk = 4 * s[[4, 12]].sum() + 3 * k[0] + 2 * k[[3, 6, 7, 10, 11, 14]].sum() - 4 * k[[4, 12]].sum() - abs(int(h.sum()) - 8)
        for n, v in (('Straight', four), ('Broken', brk)):
            if n not in best or v > best[n][0]: best[n] = (v, x, y)
    return {n: (x, y) for n, (_, x, y) in best.items()}


def synth(g):
    n = int(g.shape[1] * TICK * SR); o = np.zeros(n + SR)
    for v in range(7):
        ts = np.nonzero(g[v])[0]
        for j, t in enumerate(ts):
            p = int(round(t * TICK * SR)); w = V[v]
            if j + 1 < len(ts): w = w[:int((ts[j + 1] - t) * TICK * SR) + 60]   # a retrigger cuts the last hit
            o[p:p + len(w)] += w * g[v, t]
    return np.tanh(o[:n])


COL = ['#e8785a', '#e8c15a', '#8fc77f', '#6fb7d6', '#5a86d6', '#c98fd6', '#b0a890']


def svg(g, fills):
    n = g.shape[1]; a = max(0, n - 2 * BAR) if n <= 5 * BAR else 0; cw = 700 / (n - a); rh = 12
    s = [f'<svg viewBox="0 0 750 {7 * rh}" role="img" aria-label="step grid">']
    for f0, f1 in fills: s.append(f'<rect x="{50 + (f0 - a) * cw:.1f}" width="{(f1 - f0) * cw:.1f}" height="{7 * rh}" fill="#fff" opacity=".12"/>')
    for i, r in enumerate(ROWS):
        s.append(f'<text y="{i * rh + 9}" font-size="9" fill="#bbb">{r}</text>')
        ts = np.nonzero(g[i, a:])[0]
        for j, c in enumerate(ts):
            w = min(T16, ts[j + 1] - c if j + 1 < len(ts) else T16) * cw - .8
            s.append(f'<rect x="{50 + c * cw:.1f}" y="{i * rh + 1.5}" width="{max(w, 1):.1f}" height="{rh - 3}" fill="{COL[i]}" opacity="{.35 + .65 * g[i, a + c]:.2f}"/>')
    for c in range(0, n - a + 1, BAR): s.append(f'<path d="M{50 + c * cw:.1f} 0v{7 * rh}" stroke="#888" stroke-width=".7"/>')
    return ''.join(s) + '</svg>'


def main():
    sp = spots(); sections = []
    hits = lambda g: int((g[:, 2 * BAR + 48:3 * BAR] > 0).sum())
    for kind, rules in (('Denser fills', DENSER), ('First seven', RULES)):
        for name, (x, y) in sp.items():
            g = groove(x, y, 4, 110); ex = [('No fill', f'{hits(g)} hits in the two beats.', g, [])]
            print(f'{kind}, {name}: groove {hits(g)}', end='')
            for _, t, f, note in rules:
                g = groove(x, y, 4, 110); f(g, 2, 8); ex.append((t, f'{note} {hits(g)} hits.', g, [(2 * BAR + 48, 3 * BAR)]))
                print(f', {t} {hits(g)}', end='')
            print()
            sections.append((f'{kind}: {name.lower()} groove', 'Two bars, a bar ending in a two-beat fill, then a bar of groove.', ex))
        if rules is DENSER:
            run = []
            for name, (x, y) in sp.items():
                g = groove(x, y, 9, 110); fl = []
                for i, st in enumerate((8, 8, 4, 0)):
                    DENSER[i][2](g, 2 * i + 1, st); fl.append(((2 * i + 1) * BAR + st * T16, (2 * i + 2) * BAR))
                run.append((f'{name}: all four', 'Two beats, two beats, three beats, then a whole bar.', g, fl))
            sections.append(('A run of the denser fills', 'One every two bars.', run))
    seq = []
    for name, (x, y) in sp.items():
        g = groove(x, y, 15, 110); fl = []
        for i, (r, st) in enumerate(zip((2, 0, 3, 4, 6, 5, 1), (8, 8, 8, 8, 12, 8, 0))):
            b = 2 * i + 1; RULES[r][2](g, b, st); fl.append((b * BAR + st * T16, (b + 1) * BAR))
        seq.append((f'{name}: all seven', '', g, fl))
    sections.append(('A run of the first seven', 'One every two bars, from one beat to a whole bar long.', seq))
    h = []; peak = 0; au = []
    for s in sections:
        for e in s[2]:
            a = synth(e[2]); assert a.std() > .01; peak = max(peak, abs(a).max()); au.append(a)
    it = iter(au)
    for i, (title, note, ex) in enumerate(sections):
        h.append(f'<h2>{title}</h2><p>{note}</p><div class="g">')
        for j, (t, nt, g, fl) in enumerate(ex):
            fn = f'{OUT}/{i + 1}_{j}_{"".join(c if c.isalnum() else "_" for c in t)}'
            render.write_wav(fn + '.wav', next(it) / peak * .89)
            subprocess.run(['afconvert', '-f', 'm4af', '-d', 'aac', '-b', '96000', fn + '.wav', fn + '.m4a'], check=True)
            b = base64.b64encode(open(fn + '.m4a', 'rb').read()).decode()
            h.append(f'<figure><figcaption>{html.escape(t)}</figcaption><small>{html.escape(nt)}</small>{svg(g, fl)}<audio controls preload="none" src="data:audio/mp4;base64,{b}"></audio></figure>')
        h.append('</div>')
    page = '''<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Descartes machine fills</title><meta name="claude:search" content="Listening page of drum machine style fills made by rules: repeat, rush, ratchet, kick out, roll, threes, swap and cut. Each example has a step grid and an audio player. Dark gray page.">
<style>*{box-sizing:border-box}body{background:#2e2e2e;color:#e8e8e8;font:16px/1.45 -apple-system,sans-serif;margin:24px auto;max-width:1150px;padding:0 16px}h1{font-size:26px}h2{font-size:19px;margin:32px 0 4px}p{margin:0 0 12px;color:#c4c4c4;max-width:70ch}.g{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,460px),1fr));gap:14px}figure{margin:0;background:#3d3d3d;border-radius:6px;padding:10px;min-width:0}figcaption{font-weight:600}small{display:block;font-size:14px;color:#c4c4c4;min-height:1.45em;margin-bottom:6px}svg{width:100%;display:block}audio{width:100%;height:40px;margin-top:8px}</style></head><body>
<h1>Descartes machine fills</h1><p>These are rules that bend the pattern already playing. Nothing here is learned from recordings. 126 BPM, all densities at noon. The shaded part is the fill.</p>''' + ''.join(h) + '</body></html>'
    open(OUT + '/index.html', 'w').write(page)
    print(sp, len(au), 'examples', len(page) // 1024, 'KB')


if __name__ == '__main__':
    main()
