"""Listening comparison: the shipped three outputs vs the four data-driven outputs.

    python render4.py [--out DIR] [--data DIR] [--verify-only]

Both models run in engine.Engine (the reference model): the shipped one from
tables.npz with engine.THREE, the new one from tables4.npz with engine.FOUR.
K/S/H are Grids' and identical between the two at the same settings.
Default output: local/descartes/report-4out/ (WAVs, step-grid PNGs, index.html).

  a  old vs new at Ratio 128, Density 128, Chaos 0, map positions A, B, C
  b  old vs new at Ratio 255 (full percussion), same positions
  c  new model, Chaos 0 vs 160 at Ratio 128 (and 255), seeds 0x21 / 0x5A5A

120 BPM, 16th-note steps, 4 bars (8.0 s), 44.1 kHz mono. Each section is
normalized with one gain (loudest example at -1 dBFS); every WAV is checked
for format, length, silence and clipping (render.verify).
"""
import argparse
import html
import os

import numpy as np

import engine
import model
import perc_metrics as pm
import render

HOME = os.path.expanduser('~/Dev/RobotBoy/local/descartes')
SR = render.SR
STEP_S = render.STEP_S
POSITIONS = render.POSITIONS
POS_NAMES = render.POS_NAMES
DENS = (128, 128, 128)
NBARS = 4

ROWS = {'3out': ['K', 'S', 'H', 'P1 drums', 'P2 accents', 'P3 shakers'],
        '4out': ['K', 'S', 'H', 'HAND HI', 'HAND LO', 'BELL', 'SHAKER']}


# ------------------------------------------------------------------ synthesis

def _env(n, tau):
    return np.exp(-np.arange(n) / (tau * SR))


def tuned_drum(f0, dur, tau, amp):
    n = int(dur * SR); t = np.arange(n) / SR
    f = f0 * (1 + 0.3 * np.exp(-t / 0.012))                     # short pitch drop, like a hand drum
    body = np.sin(2 * np.pi * np.cumsum(f) / SR) + 0.25 * np.sin(2 * np.pi * 1.5 * np.cumsum(f) / SR)
    slap = np.random.RandomState(3).randn(n) * _env(n, 0.003) * 0.3
    return amp * (body * _env(n, tau) + slap)


def make_voice(name):
    rng = np.random.RandomState(11)
    if name in ('K', 'S', 'H'):
        return render.make_voice(name)
    if name == 'HAND HI':
        return tuned_drum(420.0, 0.20, 0.045, 0.40)
    if name == 'HAND LO':
        return tuned_drum(190.0, 0.30, 0.080, 0.50)
    if name == 'P1 drums':
        return tuned_drum(290.0, 0.25, 0.060, 0.45)                 # one mid hand drum for the mixed old slot
    if name == 'BELL':                                               # cowbell-like: two inharmonic partials
        n = int(0.20 * SR); t = np.arange(n) / SR
        x = np.sin(2 * np.pi * 587 * t) + 0.8 * np.sin(2 * np.pi * 845 * t) + 0.3 * np.sin(2 * np.pi * 1690 * t)
        return 0.22 * x * _env(n, 0.05)
    if name == 'P2 accents':                                         # the old report's click/clap
        return render.make_voice('P2')
    if name in ('SHAKER', 'P3 shakers'):                             # short high noise burst, same for both
        n = int(0.045 * SR)
        x = np.diff(rng.randn(n + 2), 2) / 2
        att = np.minimum(1, np.arange(n) / (0.004 * SR))
        return 0.28 * x * att * _env(n, 0.012)
    raise ValueError(name)


_CACHE = {}


def voice(name):
    if name not in _CACHE:
        _CACHE[name] = make_voice(name)
    return _CACHE[name]


def synth(trig, rows):
    total = int(round(trig.shape[1] * STEP_S * SR))
    out = np.zeros(total + SR)
    for v, name in enumerate(rows):
        w = voice(name)
        for k in np.nonzero(trig[v])[0]:
            i = int(round(k * STEP_S * SR))
            out[i:i + len(w)] += w
    return out[:total]


# ------------------------------------------------------------------- engine

def run(tables, thresholds, config, x, y, chaos, ratio, nbars=NBARS, seed=0x21, perc_seed=0x5A5A):
    eng = engine.Engine(tables, thresholds, seed, perc_seed, config=config)
    cols = []
    for _ in range(nbars * 16):
        t, _ = eng.tick(x, y, chaos, DENS, ratio)
        cols.append(t)
    return np.array(cols, bool).T


def example_metrics(trig, config):
    """The perc_metrics definitions over this example's bars."""
    nb = trig.shape[1] // 16
    perc = trig[3:].reshape(config.n, nb, 16).transpose(1, 0, 2)
    K, S, H = (trig[i].reshape(nb, 16) for i in range(3))
    m = pm.metrics(perc, K, S, H, config.n - 1)
    m['per_bar'] = perc.sum(2).mean(0)                 # including bars where the output is silent
    m['ksh'] = trig[:3].reshape(3, nb, 16).sum(2).mean(1)
    return m


# ------------------------------------------------------------------ reporting

def ascii_grid(trig, rows):
    nb = trig.shape[1] // 16
    return '\n'.join('%-10s %s' % (name, ' | '.join(''.join('x' if trig[v, b * 16 + k] else '.' for k in range(16))
                                                  for b in range(nb)))
                     for v, name in enumerate(rows))


def grid_png(path, trig, rows, title):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    n = trig.shape[1]
    fig, ax = plt.subplots(figsize=(max(6, n / 6), 0.35 * len(rows) + 1.0), dpi=90)
    ax.imshow(trig, aspect='auto', cmap='Greys', interpolation='nearest', vmin=0, vmax=1.4)
    ax.set_yticks(range(len(rows))); ax.set_yticklabels(rows, fontsize=7)
    ax.axhline(2.5, color='tab:blue', lw=0.8)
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


def fmt(v):
    return '–' if v is None or (isinstance(v, float) and np.isnan(v)) else '%.2f' % v


def pair_cells(m, cm, names):
    out = []
    n = len(names)
    for a in range(n):
        for b in range(a + 1, n):
            out.append('%s/%s %s (corpus %s)' % (short(names[a]), short(names[b]), fmt(m['pair'][a, b]),
                                                 fmt(cm['pair'][a, b])))
    return '; '.join(out)


def short(name):
    return {'HAND HI': 'HH', 'HAND LO': 'HL', 'BELL': 'BELL', 'SHAKER': 'SH',
            'P1 drums': 'P1', 'P2 accents': 'P2', 'P3 shakers': 'P3'}.get(name, name)


def metrics_table(rows_):
    """rows_: list of (label, model name, metrics, corpus metrics)."""
    e = html.escape
    p = ['<table><tr><th>example</th><th>hits/bar per output</th><th>same-step rate per pair (corpus)</th>'
         '<th>shaker off-K/S/H (corpus)</th><th>shaker in-hat bars (corpus)</th><th>shaker on snare (corpus)</th></tr>']
    for label, names, m, cm in rows_:
        hits = ', '.join('%s %.1f' % (short(nm), h) for nm, h in zip(names, m['per_bar']))
        p.append('<tr><td>%s</td><td>%s</td><td>%s</td><td>%s (%s)</td><td>%s (%s)</td><td>%s (%s)</td></tr>' % (
            e(label), e(hits), e(pair_cells(m, cm, names)), fmt(m['off']), fmt(cm['off']),
            fmt(m['inside']), fmt(cm['inside']), fmt(m['on_s']), fmt(cm['on_s'])))
    p.append('</table>')
    return '\n'.join(p)


# ------------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out', default=os.path.join(HOME, 'report-4out'))
    ap.add_argument('--data', default=os.path.join(HOME, 'data'))
    ap.add_argument('--verify-only', action='store_true')
    args = ap.parse_args()
    if args.verify_only:
        raise SystemExit(0 if render.verify(args.out) else 1)
    os.makedirs(args.out, exist_ok=True)

    z3 = np.load(os.path.join(args.data, 'tables.npz'))
    z4 = np.load(os.path.join(args.data, 'tables4.npz'))
    four = engine.FOUR
    if not (np.array_equal(z4['pair'], four.pair) and np.array_equal(z4['ksh'], four.ksh)
            and tuple(z4['max_hits']) == four.max_hits):
        raise SystemExit('tables4.npz was calibrated with other penalties than engine.FOUR: rerun train.py --model 4out')
    models = {'3out': (z3['levels'], z3['thresholds'], engine.THREE),
              '4out': (z4['levels'], z4['thresholds'], four)}
    for lv_, th_, cfg in models.values():
        pm.check(lv_, th_, cfg)
    corpus = {'3out': pm.corpus(model.load(args.data, '3out'), 2),
              '4out': pm.corpus(model.load(args.data, '4out'), 3)}

    sections = []

    def add(sec, name, mdl, trig, settings, note=''):
        sec['items'].append(dict(name=name, model=mdl, trig=trig, settings=settings, note=note))

    for sid, ratio in (('a', 128), ('b', 255)):
        sec = dict(id=sid, title='%s. Old 3 outputs vs new 4 at Ratio %d' % (sid, ratio), items=[], intro=(
            'Same map position, Density 128/128/128 and Chaos 0 for both, so K/S/H are identical; only the percussion '
            'model differs. Old = shipped tables and penalty 60 (P1 drums, P2 accents, P3 shakers); new = four outputs '
            'from tables4.npz with the tuned penalties. With Chaos 0 every bar repeats.'
            + (' Ratio 128 at Density 128 leaves little room: only a few percussion hits per bar.' if ratio == 128 else
               ' Ratio 255 is full percussion over the sparse K/S/H floor (calibrated to (6, 4, 8) old and %s new hits per bar).'
               % (four.max_hits,))))
        for pi, (x, y) in enumerate(POSITIONS):
            for mdl in ('3out', '4out'):
                lv_, th_, cfg = models[mdl]
                add(sec, '%s_%s_%s' % (sid, 'old3' if mdl == '3out' else 'new4', 'ABC'[pi]), mdl,
                    run(lv_, th_, cfg, x, y, 0, ratio),
                    'map (%d,%d), Ratio %d, Density 128/128/128, Chaos 0, %s model' % (
                        x, y, ratio, 'old 3-output' if mdl == '3out' else 'new 4-output'),
                    'Position ' + POS_NAMES[pi])
        sections.append(sec)

    sec = dict(id='c', title='c. New model: Chaos 0 vs 160', items=[], intro=(
        'Chaos 0 repeats the bar; Chaos 160 re-rolls K/S/H (Grids) and the percussion jitter every bar. '
        'Seeds 0x21 / 0x5A5A, Density 128/128/128, at Ratio 128 and at Ratio 255.'))
    for ratio in (128, 255):
        for pi, (x, y) in enumerate(POSITIONS):
            for chaos in (0, 160):
                lv_, th_, cfg = models['4out']
                add(sec, 'c_r%d_chaos%d_%s' % (ratio, chaos, 'ABC'[pi]), '4out', run(lv_, th_, cfg, x, y, chaos, ratio),
                    'map (%d,%d), Ratio %d, Density 128/128/128, Chaos %d, new 4-output model' % (x, y, ratio, chaos),
                    'Position ' + POS_NAMES[pi])
    sections.append(sec)

    for sec in sections:
        audio = [synth(it['trig'], ROWS[it['model']]) for it in sec['items']]
        gain = 10 ** (-1 / 20) / max(np.abs(a).max() for a in audio)
        for it, a in zip(sec['items'], audio):
            it['wav'] = it['name'] + '.wav'
            it['png'] = it['name'] + '.png'
            render.write_wav(os.path.join(args.out, it['wav']), a * gain)
            grid_png(os.path.join(args.out, it['png']), it['trig'], ROWS[it['model']], it['name'] + ': ' + it['settings'])
            cfg = models[it['model']][2]
            it['m'] = example_metrics(it['trig'], cfg)
            print('%-18s %s' % (it['name'], ' '.join('%.1f' % h for h in it['m']['per_bar'])))

    # aggregate tables: over a 9 x 9 map grid, per setting
    agg = []
    for ratio in (128, 255):
        for mdl in ('3out', '4out'):
            lv_, th_, cfg = models[mdl]
            agg.append(('%s, Ratio %d, Density 128, 9 x 9 map grid' % ('old' if mdl == '3out' else 'new', ratio),
                        mdl, pm.model(lv_, th_, cfg, settings=[(ratio, 128)]), corpus[mdl]))
    for mdl in ('3out', '4out'):
        lv_, th_, cfg = models[mdl]
        agg.append(('%s, typical settings (Ratio 128/192/255 x Density 64/128/192), 9 x 9 map grid'
                    % ('old' if mdl == '3out' else 'new'), mdl, pm.model(lv_, th_, cfg), corpus[mdl]))
    for a_ in agg:
        a_[2]['per_bar'] = a_[2]['hits'] * a_[2]['active']

    write_index(args.out, sections, models, corpus, agg)
    print('wrote', args.out)
    if not render.verify(args.out):
        raise SystemExit('verification failed')


def write_index(out, sections, models, corpus, agg):
    e = html.escape
    four = models['4out'][2]
    p = ['<!doctype html><meta charset="utf-8"><title>Descartes: three vs four percussion outputs</title>',
         '<style>body{font:15px/1.4 -apple-system,sans-serif;max-width:64em;margin:2em auto;padding:0 1em}'
         'pre{background:#f4f4f4;padding:.5em;overflow-x:auto;font-size:12px}img{max-width:100%}'
         'section{border-top:1px solid #ccc;margin-top:1.5em;padding-top:.5em}small{color:#555}'
         'table{border-collapse:collapse;font-size:12px;margin:.5em 0}td,th{border:1px solid #ccc;padding:2px 5px;vertical-align:top;text-align:left}</style>',
         '<h1>Descartes: three vs four percussion outputs</h1>',
         '<p>Offline only: nothing here is in the C++ yet. 120 BPM, 16th-note steps, 4 bars (8.0 s), 44.1 kHz mono. '
         'Map positions A = (16,16), B = (128,128), C = (240,240). Both models run in tools/descartes/engine.py. '
         'Voices: K sine sweep, S noise + tone, H high-passed noise (as in the first report); '
         '<b>HAND HI</b> high tuned drum (420 Hz), <b>HAND LO</b> low tuned drum (190 Hz), <b>BELL</b> cowbell-like two-partial bell, '
         '<b>SHAKER</b> short noise burst. Old model: P1 drums a mid tuned drum (290 Hz), P2 accents the first report\'s click, '
         'P3 shakers the same noise burst as SHAKER. No accent dynamics.</p>',
         '<p><small>New model: %s.</small></p>' % e(four.describe()),
         '<p><small>Metrics (tools/descartes/perc_metrics.py): hits/bar per output; same-step rate of a pair = steps where both hit / '
         'steps where either hits, over bars where both play; SHAKER (old: P3) off-K/S/H = share of its hits on steps with no K, S or H; '
         'in-hat = share of bars where every shaker hit is on a hat step; on snare = share of its hits on snare steps. '
         'Corpus values are over all corpus bars (Lakh + GMD); each model is compared with its own slot definitions. '
         'Per-example figures are over one repeated bar (Chaos 0), so pair rates there are coarse.</small></p>',
         '<h2>Summary over the map</h2>', metrics_table([(l, models[m][2].slots, mm, c) for l, m, mm, c in agg])]
    for sec in sections:
        p.append('<section><h2>%s</h2><p>%s</p>' % (e(sec['title']), e(sec['intro'])))
        rows_ = []
        for it in sec['items']:
            names = models[it['model']][2].slots
            rows_.append((it['name'], names, it['m'], corpus[it['model']]))
        p.append(metrics_table(rows_))
        for it in sec['items']:
            m = it['m']
            names = models[it['model']][2].slots
            hits = ', '.join('%s %.1f' % (nm, h) for nm, h in zip(names, m['per_bar']))
            p.append('<h3>%s</h3><p><small>%s. %s<br>K/S/H %.1f / %.1f / %.1f hits per bar; percussion: %s<br>'
                     'Same-step rates: %s<br>Shaker: off-K/S/H %s, in-hat bars %s, on snare %s</small></p>' % (
                         e(it['name']), e(it['settings']), e(it['note']), *m['ksh'], e(hits),
                         e(pair_cells(m, corpus[it['model']], names)), fmt(m['off']), fmt(m['inside']), fmt(m['on_s'])))
            p.append('<audio controls preload="none" src="%s"></audio><br><img src="%s" alt="step grid">' % (it['wav'], it['png']))
            p.append('<pre>%s</pre>' % e(ascii_grid(it['trig'], ROWS[it['model']])))
        p.append('</section>')
    open(os.path.join(out, 'index.html'), 'w').write('\n'.join(p))


if __name__ == '__main__':
    main()
