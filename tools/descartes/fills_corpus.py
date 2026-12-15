"""Find drum fills in context: bars that leave the groove before them and lead
into the next bar. Unlike corpus.py's single bars this keeps bar order, so each
fill comes with the groove it left, where it started, what followed and how long
since the last one.

  python fills_corpus.py <data dir> <groove dir> <clean_midi dir>  -> fills.npz

Voices: K, S, H (closed/pedal/open hat, ride), TH (high toms), TL (low toms),
C (crash/splash/china), P (other percussion). 32 steps per bar (32nds).
"""
import csv
import os
import sys
from multiprocessing import Pool

import mido
import numpy as np

from corpus import GMD_TO_GM, drum_onsets, gmd_jobs, lmd_jobs

VOICES = ['K', 'S', 'H', 'TH', 'TL', 'C', 'P']
NV = len(VOICES)
_V = {}
for n in (35, 36): _V[n] = 0
for n in (38, 40, 37, 39): _V[n] = 1            # snare, plus rim and clap: the backbeat's job
for n in (42, 44, 46, 51, 53, 59): _V[n] = 2
for n in (50, 48, 47): _V[n] = 3
for n in (45, 43, 41): _V[n] = 4
for n in (49, 57, 55, 52): _V[n] = 5
for n in (54, 56, *range(58, 59), *range(60, 83)): _V[n] = 6

CTX = 8            # bars of groove context
MIN_CTX = 4


def grid(onsets, timesigs, tpb, steps=32):
    """(nbars, NV, 32) max velocities, (nbars,) share of off-grid onsets, 4/4 only
    (None if any other metre appears)."""
    if any((n, d) != (4, 4) for _, n, d in timesigs):
        return None
    step = tpb * 4 / steps
    nb = int(onsets[-1][0] / (tpb * 4) + 0.02) + 1
    if nb > 1000:
        return None
    g = np.zeros((nb, NV, steps), np.uint8)
    off = np.zeros(nb); tot = np.zeros(nb)
    for t, note, vel in onsets:
        v = _V.get(note)
        if v is None:
            continue
        # nearest sixteenth unless clearly on a 32nd (swing and looseness stay on sixteenths)
        p16 = t / (2 * step); r16 = round(p16)
        s = 2 * r16
        e = abs(p16 - r16)
        if e > 0.375:
            s = int(round(t / step))
        b, i = divmod(int(s), steps)
        if b >= nb:
            continue
        g[b, v, i] = max(g[b, v, i], vel)
        tot[b] += 1
        off[b] += 0.25 < e <= 0.375
    return g, off / np.maximum(tot, 1), tot


def find(g, off, tot):
    """Yield (bar, start sixteenth, groove probs) of fills. All on sixteenths."""
    hit = g > 0
    h16 = hit[:, :, ::2] | hit[:, :, 1::2]
    h16 = h16.astype(float)
    nb = len(g)
    w = np.array([1, 1, .5, 1, 1, 0, .25])            # how much a change in each voice counts
    for b in range(MIN_CTX, nb - 1):
        ctx = h16[max(0, b - CTX):b]
        live = ctx.sum((1, 2)) >= 4
        if live.sum() < MIN_CTX or tot[b] < 4 or tot[b + 1] < 3:
            continue
        p = np.median(ctx[live], 0)                    # the groove: what most bars do
        d = lambda x: (np.abs(x - p) * w[:, None]).sum(0)
        # groove must be established: the bars before it mostly agree
        spread = np.mean([d(x).sum() for x in ctx[live]])
        if spread > 4 or p[:3].sum() < 4:
            continue
        nov = d(h16[b])
        # best split: before s the bar is the groove, from s on it isn't
        gain = np.cumsum((nov - 0.45)[::-1])[::-1]
        s = int(gain.argmax())
        if gain[s] < max(2.0, 1.2 * spread) or nov[s] == 0:
            continue
        if nov[:s].sum() > 1.5:
            continue
        tail = h16[b][:, s:]
        # a fill adds strokes on snare or toms; a drop-out or extra kick isn't one
        added = np.maximum(tail[[1, 3, 4]] - p[[1, 3, 4], s:], 0).sum()
        if added < 2 or off[b] > 0.25:
            continue
        nxt = h16[b + 1]
        crash = h16[b + 1, 5, 0] > 0
        back = d(nxt).sum() <= max(3.0, 1.5 * spread)
        if not (crash or back):
            continue
        # not the second bar of a solo: the bar before is the groove
        if d(h16[b - 1]).sum() > max(3.0, 1.5 * spread):
            continue
        yield b, s, p, crash, back


def work(job):
    path, corpus, song, style = job
    try:
        mid = mido.MidiFile(path, clip=True)
    except Exception:
        return None
    if mid.type == 2 or mid.ticks_per_beat <= 0:
        return None
    filt = (lambda m: True) if corpus == 'gmd' else (lambda m: getattr(m, 'channel', -1) == 9)
    on, ts = drum_onsets(mid, filt)
    if len(on) < 30:
        return None
    if corpus == 'gmd':
        on = [(t, GMD_TO_GM.get(n, n), v) for t, n, v in on]
    r = grid(on, ts, mid.ticks_per_beat)
    if r is None:
        return None
    g, off, tot = r
    out = []
    last = None
    for b, s, p, crash, back in find(g, off, tot):
        out.append((b, s, p > 0.5, g[b], crash, back, b - last if last is not None else 0, g[b + 1]))
        last = b
    return song, style, corpus, int((tot > 3).sum()), out


def labelled(root):
    """Groove MIDI's hand-labelled fill clips, for checking the detector."""
    out = []
    for row in csv.DictReader(open(os.path.join(root, 'info.csv'))):
        if row['beat_type'] != 'fill' or row['time_signature'] != '4-4':
            continue
        mid = mido.MidiFile(os.path.join(root, row['midi_filename']))
        on, ts = drum_onsets(mid, lambda m: True)
        on = [(t, GMD_TO_GM.get(n, n), v) for t, n, v in on]
        if not on:
            continue
        g, off, tot = grid(on, [], mid.ticks_per_beat)
        for b in range(len(g)):
            if tot[b] >= 6:
                out.append(g[b])
    return np.array(out)


def main():
    data, gmd, lmd = sys.argv[1:4]
    jobs = [j for j in gmd_jobs(gmd) if not j[3].endswith('-fill')]
    jobs = [(p, c, p, s) for p, c, _, s in jobs] + lmd_jobs(lmd)
    with Pool() as pool:
        res = [r for r in pool.map(work, jobs, chunksize=8) if r]
    cols = {k: [] for k in ('bar', 'start', 'groove', 'fill', 'crash', 'back', 'gap', 'next', 'song', 'corpus', 'style', 'count')}
    songs, styles, seen, nbars, raw = {}, {}, {}, 0, 0
    for song, style, corpus, n, fills in res:
        nbars += n
        sid = songs.setdefault(song, len(songs))
        for b, s, p, f, crash, back, gap, nxt in fills:
            raw += 1
            key = (sid, s, np.packbits(f > 0).tobytes())
            if key in seen:                            # a song's repeated fill counts once
                cols['count'][seen[key]] += 1
                continue
            seen[key] = len(cols['bar'])
            for k, v in zip(cols, (b, s, p, f, crash, back, gap, nxt, sid, corpus == 'gmd',
                                   styles.setdefault(style, len(styles)), 1)):
                cols[k].append(v)
    gaps = [f[6] for *_, fl in res for f in fl if f[6]]
    out = {k: np.array(v) for k, v in cols.items()}
    out['all_gaps'] = np.array(gaps)
    out['style_names'] = np.array(list(styles))
    out['labelled'] = labelled(gmd)
    np.savez_compressed(os.path.join(data, 'fills.npz'), **out)
    print(f"{len(res)} files, {nbars} bars, {raw} fills found, {len(out['bar'])} distinct, "
          f"{len(set(cols['song']))} songs; gmd {out['corpus'].sum()}; labelled clips' bars {len(out['labelled'])}")


if __name__ == '__main__':
    main()
