"""Listening examples for Descartes: WAVs, step-grid images and index.html.

Renders offline from the reference engine (engine.py, the model the C++ is
checked against) with deliberately simple synthesized drums. It is for
judging patterns, not sound design.

    python render.py [--out DIR] [--data DIR]

Examples (all 120 BPM, 16th-note steps, 44.1 kHz mono):
  a  collision methods at Ratio 255, Density 128, three map positions
  b  1 region vs 25 regions (final tables) at Ratio 128
  c  Ratio sweep 0 -> 255 over 8 bars
  d  Chaos 0 vs 160 at Ratio 128

Code paths:
  ENGINE  engine.Engine with the shipped tables and calibrated thresholds
          (collision penalty 60). Used for everything marked "final model".
  CUSTOM  alternative collision methods and the 1-region tables are not in
          the engine, so K/S/H still come from engine.Engine and the
          percussion is computed here from in-memory tables, with
          thresholds re-calibrated by bisection on the 3 x 3 patch around the
          rendered position so every method plays the same hits per bar
          as the final model's calibration targets (amount / 255 * MAX_HITS).
Nothing under src/ or local/descartes/data is written.
"""
import argparse
import functools
import html
import os
import wave

import numpy as np

import calibrate
import engine
import levels as lv
import model

HERE = os.path.dirname(os.path.abspath(__file__))
HOME = os.path.expanduser('~/Dev/RobotBoy/local/descartes')
SR = 44100
BPM = 120
STEP_S = 60.0 / BPM / 4                  # sixteenth
BAR_S = 16 * STEP_S                      # 2.0 s
POSITIONS = [(16, 16), (128, 128), (240, 240)]
POS_NAMES = ['A (16,16)', 'B (128,128)', 'C (240,240)']
DENS = (128, 128, 128)
VOICES = ['K', 'S', 'H', 'P1', 'P2', 'P3']
SEQ_ALPHA = 20.0


# ------------------------------------------------------------------ synthesis

def _env(n, tau):
    return np.exp(-np.arange(n) / (tau * SR))


def make_voice(name, parity=0):
    rng = np.random.RandomState(7)
    if name == 'K':
        n = int(0.30 * SR); t = np.arange(n) / SR
        f = 45 + 110 * np.exp(-t / 0.035)
        return 0.9 * np.sin(2 * np.pi * np.cumsum(f) / SR) * _env(n, 0.09)
    if name == 'S':
        n = int(0.22 * SR); t = np.arange(n) / SR
        return 0.45 * rng.randn(n) * _env(n, 0.05) + 0.35 * np.sin(2 * np.pi * 190 * t) * _env(n, 0.04)
    if name == 'H':
        n = int(0.08 * SR)
        x = np.diff(rng.randn(n + 2), 2)
        return 0.22 * x / 2 * _env(n, 0.012)
    if name == 'P1':
        n = int(0.25 * SR); t = np.arange(n) / SR
        f0 = (330.0, 247.0)[parity]
        f = f0 * (1 + 0.25 * np.exp(-t / 0.02))
        return 0.45 * np.sin(2 * np.pi * np.cumsum(f) / SR) * _env(n, 0.07)
    if name == 'P2':
        n = int(0.06 * SR)
        x = np.convolve(rng.randn(n + 3), np.ones(4) / 4, 'valid')[:n]
        burst = 1.0 + 0.7 * (np.arange(n) > int(0.012 * SR))
        return 0.5 * x * _env(n, 0.012) * burst
    if name == 'P3':
        n = int(0.025 * SR)
        x = np.diff(rng.randn(n + 1))
        return 0.3 * x * _env(n, 0.006)
    raise ValueError(name)


_VOICE_CACHE = {}


def voice(name, parity=0):
    key = (name, parity)
    if key not in _VOICE_CACHE:
        _VOICE_CACHE[key] = make_voice(name, parity)
    return _VOICE_CACHE[key]


def synth(trig):
    """trig: (6, 16 * nbars) bool -> unnormalized float audio, exactly nbars * 2 s."""
    n_steps = trig.shape[1]
    total = int(round(n_steps * STEP_S * SR))
    out = np.zeros(total + SR)
    for v, name in enumerate(VOICES):
        for k in np.nonzero(trig[v])[0]:
            w = voice(name, (k % 2) if name == 'P1' else 0)
            i = int(round(k * STEP_S * SR))
            out[i:i + len(w)] += w
    return out[:total]


def write_wav(path, x):
    with wave.open(path, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((x * 32767).astype('<i2').tobytes())


# ------------------------------------------------------------ engine rendering

def engine_run(tables, thresholds, x, y, chaos, ratios, seed=0x21, perc_seed=0x5A5A):
    """One entry of `ratios` per bar. Returns trig (6, 16 * nbars) bool."""
    eng = engine.Engine(tables, thresholds, seed, perc_seed)
    cols = []
    for r in ratios:
        for _ in range(16):
            t, _ = eng.tick(x, y, chaos, DENS, int(r))
            cols.append(t)
    return np.array(cols, bool).T


# ---------------------------------------------------- custom collision methods

def blend_one(tables, x, y):
    """(3, nctx) levels at one position, like ReadDrumMap."""
    return calibrate.blended_tables(tables, [(x, y)])[0]


def sim_bar(blend, ksh, thr, method):
    """blend (P, 3, nctx), ksh (P, 16), thr (P, 3) -> (P, 3, 16) bool."""
    P = blend.shape[0]
    rows = np.arange(P)
    out = np.zeros((P, 3, 16), bool)
    for k in range(16):
        ctx0 = ksh[:, k] + 8 * k
        cur = np.zeros((P, 3), bool)
        margin = np.zeros((P, 3))
        for s in range(3):
            ctx = ctx0.copy()
            if method == 'sequential':
                low = sum(cur[:, j].astype(int) << j for j in range(s)) if s else 0
                ctx = ctx + 128 * low
            level = blend[rows, s, ctx].astype(float)
            if method == 'penalty':
                level = level - engine.PERC_PENALTY * cur[:, :s].sum(1)
            margin[:, s] = level - thr[:, s]
            cur[:, s] = margin[:, s] > 0
        if method == 'single':
            best = margin.argmax(1)
            ok = margin.max(1) > 0
            cur = np.zeros_like(cur)
            cur[rows[ok], best[ok]] = True
        elif method == 'cap2':
            order = np.argsort(-margin, 1)
            keep = np.zeros_like(cur)
            for j in range(2):
                idx = order[:, j]
                keep[rows, idx] = margin[rows, idx] > 0
            cur = keep
        out[:, :, k] = cur
    return out


def patch_positions(x, y):
    return [(int(np.clip(x + dx, 0, 255)), int(np.clip(y + dy, 0, 255)))
            for dx in (-16, 0, 16) for dy in (-16, 0, 16)]


def custom_perc(tables, x, y, ratio, method):
    """Per-position calibrated thresholds, then one bar of K/S/H-conditioned
    percussion at (x, y). Returns (hits (3, 16), thresholds (3,))."""
    pos = patch_positions(x, y)
    blend = calibrate.blended_tables(tables, pos)
    ksh = calibrate.skeleton(pos, DENS, ratio)
    amount = engine.perc_amount(ratio, list(DENS))
    target = np.array(engine.MAX_HITS) * amount / 255
    lo, hi = np.zeros(3), np.full(3, 255.0)
    for _ in range(16):
        mid = (lo + hi) / 2
        hits = sim_bar(blend, ksh, np.tile(mid, (len(pos), 1)), method).sum(2).mean(0)
        above = hits > target
        lo = np.where(above, mid, lo); hi = np.where(above, hi, mid)
    thr = (lo + hi) / 2
    centre = pos.index((x, y))
    h = sim_bar(blend[centre:centre + 1], ksh[centre:centre + 1], thr[None, :], method)[0]
    return h, thr


def ksh_trig(tables, thresholds, x, y, ratio, nbars):
    """K/S/H rows from the engine (percussion rows discarded)."""
    return engine_run(tables, thresholds, x, y, 0, [ratio] * nbars)[:3]


def custom_run(tables, thresholds, x, y, ratio, method, nbars, perc_tables=None):
    t = np.zeros((6, 16 * nbars), bool)
    t[:3] = ksh_trig(tables, thresholds, x, y, ratio, nbars)
    h, thr = custom_perc(perc_tables if perc_tables is not None else tables, x, y, ratio, method)
    t[3:] = np.tile(h, nbars)
    return t, thr


# ------------------------------------------- in-memory tables (1 region, seq.)

def train_inmemory(d, n_regions, sequential):
    """Same pipeline as train.py (Table -> make_levels), but with n_regions per
    side (1: one table for the whole map, tiled to 25 nodes) or with the
    lower slots' hits on the step added to the context (sequential)."""
    rw = model.region_weights(d['xy'], n_regions)
    R = rw.shape[1]
    nctx = 512 if sequential else 128
    probs = np.zeros((R, 3, nctx))
    ctxs = {}
    for s in range(3):
        act = d['P'][:, s].any(1)
        if sequential:
            c, nc, b, nb = model.ctx_features(d, 'sequential', prev_slots=list(range(s)))
        else:
            c, nc, b, nb = model.ctx_features(d, 'base', slot=s)
        ctxs[s] = (c, nc)
        t = model.Table(c[act], nc, b[act], nb, d['P'][act, s], rw[act], alpha=SEQ_ALPHA)
        probs[:, s, :nc] = t.p

    def weights(d_, slot, n_regions_=5, feature='base'):
        c, nc = ctxs[slot]
        act = d_['P'][:, slot].any(1)
        w = np.zeros((R, nctx))
        for r in range(R):
            w[r, :nc] = np.bincount(c[act].ravel(), weights=np.repeat(rw[act, r], 16), minlength=nc)
        return w

    saved = lv.context_weights
    lv.context_weights = weights
    try:
        levels = lv.make_levels(d, probs, 1.0, per_region=True)
    finally:
        lv.context_weights = saved
    if R == 1:
        levels = np.tile(levels, (25, 1, 1))
    return levels


# ------------------------------------------------------------------ reporting

def stats(trig):
    nb = trig.shape[1] // 16
    perc = trig[3:].reshape(3, nb, 16)
    per_bar = perc.sum((0, 2)).mean()
    slot = perc.sum(2).mean(1)
    any1 = perc.any(0).sum()
    multi = (perc.sum(0) >= 2).sum()
    return dict(perc_bar=per_bar, slot_bar=slot, coll=(multi / any1 if any1 else 0.0),
                ksh_bar=trig[:3].reshape(3, nb, 16).sum((0, 2)).mean())


def ascii_grid(trig, bars=None):
    nb = trig.shape[1] // 16
    bars = range(nb) if bars is None else bars
    lines = []
    for v, name in enumerate(VOICES):
        row = []
        for b in bars:
            row.append(''.join('x' if trig[v, b * 16 + k] else '.' for k in range(16)))
        lines.append('%-2s %s' % (name, ' | '.join(row)))
    return '\n'.join(lines)


def grid_png(path, trig, title):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    n = trig.shape[1]
    fig, ax = plt.subplots(figsize=(max(6, n / 6), 2.4), dpi=90)
    ax.imshow(trig, aspect='auto', cmap='Greys', interpolation='nearest', vmin=0, vmax=1.4)
    ax.set_yticks(range(6)); ax.set_yticklabels(VOICES)
    ax.set_xticks(np.arange(-0.5, n, 4), minor=True)
    for b in range(0, n, 16):
        ax.axvline(b - 0.5, color='tab:red', lw=1)
    ax.set_xticks([b * 16 + 7.5 for b in range(n // 16)])
    ax.set_xticklabels(['bar %d' % (b + 1) for b in range(n // 16)], fontsize=7)
    ax.grid(which='minor', axis='x', color='0.8', lw=0.4)
    ax.set_title(title, fontsize=8)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


# ------------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out', default=os.path.join(HOME, 'report'))
    ap.add_argument('--data', default=os.path.join(HOME, 'data'))
    ap.add_argument('--verify-only', action='store_true', help='only check the WAVs already in --out')
    args = ap.parse_args()
    if args.verify_only:
        raise SystemExit(0 if verify(args.out) else 1)
    os.makedirs(args.out, exist_ok=True)

    z = np.load(os.path.join(args.data, 'tables.npz'))
    tables, thresholds = z['levels'], z['thresholds']
    d = model.load(args.data)
    print('training in-memory tables (1 region, sequential)...')
    tab_one = train_inmemory(d, 1, False)
    tab_seq = train_inmemory(d, 5, True)

    sections = []     # (title, intro, [items]); item = dict(name, trig, settings, note)

    def add(sec, name, trig, settings, note=''):
        sec['items'].append(dict(name=name, trig=trig, settings=settings, note=note))

    # (a) collisions
    RA = 255
    sec = dict(id='a', title='a. Collision methods', items=[], intro=(
        'Same K/S/H and the same hits per bar for every method (thresholds re-calibrated per method at each position, so only the collision rule differs). '
        'Rendered at Ratio %d (the maximum, ≈%d percussion hits per bar) because at Ratio 128 only about 5 hits fall in a bar and collisions barely occur. '
        'Corpus collision rate for 12-26 percussion hits per bar: 0.35-0.53 (higher with more hits).' % (RA, sum(engine.MAX_HITS))))
    methods = [
        ('independent', 'independent', 'CUSTOM, final tables, no interaction between slots'),
        ('sequential', 'sequential', 'CUSTOM, tables retrained in memory with the lower slots\' hits on the step as context (train.py pipeline, 512 contexts), no penalty'),
        ('single', 'single voice', 'CUSTOM, final tables, at most one slot per step (the one furthest above its threshold)'),
        ('cap2', 'cap 2', 'CUSTOM, final tables, at most two slots per step (the two furthest above threshold)'),
        ('penalty', 'penalty 60 (shipped)', 'ENGINE path, final tables and shipped calibration LUT; level − 60 per lower slot already firing'),
    ]
    for pi, (x, y) in enumerate(POSITIONS):
        for key, label, note in methods:
            settings = 'map (%d,%d), Ratio %d, Density 128/128/128, Chaos 0, collision: %s' % (x, y, RA, label)
            if key == 'penalty':
                trig = engine_run(tables, thresholds, x, y, 0, [RA] * 4)
            else:
                trig, _ = custom_run(tables, thresholds, x, y, RA, key, 4,
                                     perc_tables=tab_seq if key == 'sequential' else tables)
            add(sec, 'a_%s_%s' % (key, 'ABC'[pi]), trig, settings, note + '. Position ' + POS_NAMES[pi])
    sections.append(sec)

    # (b) regions
    RB = 128
    sec = dict(id='b', title='b. 1 region vs 25 regions', items=[], intro=(
        'The same pipeline trained with one region for the whole map vs 25 regions (one per Grids node, shipped). '
        'Both rows are CUSTOM (penalty 60, thresholds re-calibrated at the rendered position) so they play the same number of hits; '
        'the 25-region table is also the shipped one in the engine (see the ENGINE penalty rows in section a and the sweeps in c). '
        'Ratio %d, Density 128 gives only about 5 percussion hits per bar.' % RB))
    for pi, (x, y) in enumerate(POSITIONS):
        for key, label, tab in (('r1', '1 region', tab_one), ('r25', '25 regions', tables)):
            settings = 'map (%d,%d), Ratio %d, Density 128/128/128, Chaos 0, %s, collision penalty 60' % (x, y, RB, label)
            trig, _ = custom_run(tables, thresholds, x, y, RB, 'penalty', 4, perc_tables=tab)
            add(sec, 'b_%s_%s' % (key, 'ABC'[pi]), trig, settings,
                'CUSTOM path, ' + label + '. Position ' + POS_NAMES[pi])
    sections.append(sec)

    # (c) ratio sweep
    ratios = [int(round(255 * b / 7)) for b in range(8)]
    sec = dict(id='c', title='c. Ratio sweep', items=[], intro=(
        'Ratio steps 0 → 255 over 8 bars (%s), one value per bar. ENGINE path, final model. Bar 1 is exact Grids (no percussion).' % ', '.join(map(str, ratios))))
    for pi, (x, y) in enumerate(POSITIONS):
        settings = 'map (%d,%d), Ratio per bar %s, Density 128/128/128, Chaos 0' % (x, y, ratios)
        add(sec, 'c_sweep_%s' % 'ABC'[pi], engine_run(tables, thresholds, x, y, 0, ratios), settings,
            'ENGINE path. Position ' + POS_NAMES[pi])
    sections.append(sec)

    # (d) chaos
    sec = dict(id='d', title='d. Chaos 0 vs 160', items=[], intro=(
        'Chaos 0 repeats the same bar; Chaos 160 re-rolls K/S/H and the percussion jitter every bar. ENGINE path, final model, '
        'seeds 0x21 / 0x5A5A. Ratio 128, Density 128.'))
    for pi, (x, y) in enumerate(POSITIONS):
        for chaos in (0, 160):
            settings = 'map (%d,%d), Ratio 128, Density 128/128/128, Chaos %d' % (x, y, chaos)
            add(sec, 'd_chaos%d_%s' % (chaos, 'ABC'[pi]), engine_run(tables, thresholds, x, y, chaos, [128] * 4),
                settings, 'ENGINE path. Position ' + POS_NAMES[pi])
    sections.append(sec)

    # write
    for sec in sections:
        # one gain per section, so levels stay comparable within a comparison;
        # the loudest example peaks at -1 dBFS
        audio = [synth(it['trig']) for it in sec['items']]
        gain = 10 ** (-1 / 20) / max(np.abs(a).max() for a in audio)
        for it, a in zip(sec['items'], audio):
            it['wav'] = it['name'] + '.wav'
            it['png'] = it['name'] + '.png'
            write_wav(os.path.join(args.out, it['wav']), a * gain)
            grid_png(os.path.join(args.out, it['png']), it['trig'], it['name'] + ': ' + it['settings'])
            it['stats'] = stats(it['trig'])
            print('%-22s perc/bar %5.2f  collisions %.2f' % (it['name'], it['stats']['perc_bar'], it['stats']['coll']))
    write_index(args.out, sections)
    print('wrote', args.out)
    if not verify(args.out):
        raise SystemExit('verification failed')


def verify(out, min_peak=0.05):
    """Every WAV: 44.1 kHz mono 16-bit, non-silent, never at full scale, 8.0 s (the sweep 16.0 s)."""
    ok = True
    names = sorted(f for f in os.listdir(out) if f.endswith('.wav'))
    for f in names:
        with wave.open(os.path.join(out, f)) as w:
            n, sr, ch = w.getnframes(), w.getframerate(), w.getnchannels()
            x = np.frombuffer(w.readframes(n), '<i2') / 32768.0
        want = 16.0 if f.startswith('c_sweep') else 8.0
        peak = float(np.abs(x).max())
        clipped = int((np.abs(x) >= 32767 / 32768).sum())
        good = ch == 1 and sr == SR and abs(n / sr - want) < 1e-3 and peak > min_peak and clipped == 0
        ok &= good
        print('%-4s %-26s %6.3f s  peak %.3f  full-scale samples %d' % ('ok' if good else 'FAIL', f, n / sr, peak, clipped))
    print('%d WAVs checked: %s' % (len(names), 'all ok' if ok else 'FAILURES'))
    return ok


def write_index(out, sections):
    e = html.escape
    p = ['<!doctype html><meta charset="utf-8"><title>Descartes listening examples</title>',
         '<style>body{font:15px/1.4 -apple-system,sans-serif;max-width:60em;margin:2em auto;padding:0 1em}'
         'pre{background:#f4f4f4;padding:.5em;overflow-x:auto;font-size:12px}img{max-width:100%}'
         'section{border-top:1px solid #ccc;margin-top:1.5em;padding-top:.5em}small{color:#555}</style>',
         '<h1>Descartes listening examples</h1>',
         '<p>120 BPM, 16th-note steps, 4 bars (8.0 s) per example except the Ratio sweep (8 bars, 16.0 s), 44.1 kHz mono. '
         'Map positions A = (16,16), B = (128,128), C = (240,240) throughout. Voices: K sine sweep, S noise + tone, H high-passed noise, '
         'P1 tuned membrane (two pitches alternating by step parity), P2 short click/clap, P3 very short high noise. '
         'No accent dynamics. <b>ENGINE</b> = tools/descartes/engine.py with the shipped tables; '
         '<b>CUSTOM</b> = percussion computed in render.py from in-memory tables with thresholds re-calibrated at the rendered position '
         '(K/S/H still from the engine).</p>']
    for sec in sections:
        p.append('<section><h2>%s</h2><p>%s</p>' % (e(sec['title']), e(sec['intro'])))
        for it in sec['items']:
            s = it['stats']
            p.append('<h3>%s</h3><p><small>%s<br>%s<br>Measured: K/S/H %.1f hits/bar, percussion %.1f hits/bar (P1 %.1f, P2 %.1f, P3 %.1f), '
                     'steps with 2+ percussion hits: %.0f%% of non-empty steps</small></p>'
                     % (e(it['name']), e(it['settings']), e(it['note']), s['ksh_bar'], s['perc_bar'],
                        *s['slot_bar'], 100 * s['coll']))
            p.append('<audio controls preload="none" src="%s"></audio><br><img src="%s" alt="step grid">'
                     % (it['wav'], it['png']))
            p.append('<pre>%s</pre>' % e(ascii_grid(it['trig'])))
        p.append('</section>')
    open(os.path.join(out, 'index.html'), 'w').write('\n'.join(p))


if __name__ == '__main__':
    main()
