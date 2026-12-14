"""Extract one-bar, 16-step drum patterns from MIDI corpora.

Output (npz): a sparse list of onsets (bar, step, GM note, velocity) plus
per-bar metadata (source corpus, song id, style tag). Only 4/4 bars whose
onsets sit close to the sixteenth-note grid are kept.

Usage:
  python corpus.py gmd  <groove dir>      <out.npz>
  python corpus.py lmd  <clean_midi dir>  <out.npz>
"""
import csv
import os
import sys
from multiprocessing import Pool

import mido
import numpy as np

STEPS = 16
MAX_OFFGRID = 0.15     # fraction of onsets allowed to be > 1/4 sixteenth off the grid
MIN_NOTES = 3          # drum onsets per bar

# Roland TD-11 (Groove MIDI Dataset) pitches that differ from General MIDI
GMD_TO_GM = {22: 42, 26: 46, 58: 43, 50: 48, 47: 45, 55: 49, 52: 57, 59: 51}


def drum_onsets(mid, channel_filter):
    """Absolute-tick note-on events (tick, note, velocity) and time signatures."""
    onsets, timesigs = [], []
    for track in mid.tracks:
        t = 0
        for msg in track:
            t += msg.time
            if msg.type == 'time_signature':
                timesigs.append((t, msg.numerator, msg.denominator))
            elif msg.type == 'note_on' and msg.velocity > 0 and channel_filter(msg):
                onsets.append((t, msg.note, msg.velocity))
    onsets.sort()
    timesigs.sort()
    return onsets, timesigs


def bars_from(onsets, timesigs, tpb, end_tick):
    """Yield (bar_start_tick, list of (step, note, vel)) for 4/4 bars that quantize well."""
    if not timesigs or timesigs[0][0] > 0:
        timesigs = [(0, 4, 4)] + timesigs
    # bar boundaries per time-signature segment
    segs = []
    for i, (t0, num, den) in enumerate(timesigs):
        t1 = timesigs[i + 1][0] if i + 1 < len(timesigs) else end_tick
        segs.append((t0, t1, num, den))
    sixteenth = tpb / 4.0
    bar_len = 16 * sixteenth
    idx = 0
    n = len(onsets)
    for t0, t1, num, den in segs:
        if (num, den) != (4, 4):
            continue
        b = t0
        while b + bar_len <= t1 + 1e-9:
            # onsets in [b - half sixteenth, b + bar_len - half sixteenth)
            lo, hi = b - sixteenth / 2, b + bar_len - sixteenth / 2
            while idx < n and onsets[idx][0] < lo:
                idx += 1
            j = idx
            events, offgrid = [], 0
            while j < n and onsets[j][0] < hi:
                tick, note, vel = onsets[j]
                pos = (tick - b) / sixteenth
                step = int(round(pos))
                if abs(pos - step) > 0.25:
                    offgrid += 1
                events.append((step % STEPS, note, vel))
                j += 1
            if len(events) >= MIN_NOTES and offgrid <= MAX_OFFGRID * len(events):
                yield b, events
            b += bar_len


def extract_file(args):
    path, corpus, song_id, style = args
    try:
        mid = mido.MidiFile(path, clip=True)
    except Exception:
        return []
    if mid.type == 2 or mid.ticks_per_beat <= 0:
        return []
    if corpus == 'gmd':
        filt = lambda m: True
    else:
        filt = lambda m: getattr(m, 'channel', -1) == 9
    onsets, timesigs = drum_onsets(mid, filt)
    if not onsets:
        return []
    if corpus == 'gmd':
        onsets = [(t, GMD_TO_GM.get(nt, nt), v) for t, nt, v in onsets]
    end = onsets[-1][0] + 1
    out = []
    for _, events in bars_from(onsets, timesigs, mid.ticks_per_beat, end + 16 * mid.ticks_per_beat):
        # merge duplicate (step, note): keep max velocity
        d = {}
        for s, nt, v in events:
            d[(s, nt)] = max(v, d.get((s, nt), 0))
        out.append((song_id, style, sorted((s, nt, v) for (s, nt), v in d.items())))
    return out


def gmd_jobs(root):
    jobs = []
    with open(os.path.join(root, 'info.csv')) as f:
        for row in csv.DictReader(f):
            if row['time_signature'] != '4-4':
                continue
            style = row['style'].split('/')[0] + ('-fill' if row['beat_type'] == 'fill' else '')
            jobs.append((os.path.join(root, row['midi_filename']), 'gmd', row['session'], style))
    return jobs


def lmd_jobs(root):
    jobs = []
    for artist in sorted(os.listdir(root)):
        d = os.path.join(root, artist)
        if not os.path.isdir(d):
            continue
        for fn in sorted(os.listdir(d)):
            if fn.lower().endswith('.mid'):
                # versions of one song (Song.mid, Song.1.mid) share an id
                title = fn.split('.')[0]
                jobs.append((os.path.join(d, fn), 'lmd', artist + '/' + title, 'lmd'))
    return jobs


def main():
    corpus, root, out = sys.argv[1], sys.argv[2], sys.argv[3]
    jobs = gmd_jobs(root) if corpus == 'gmd' else lmd_jobs(root)
    with Pool() as pool:
        results = pool.map(extract_file, jobs, chunksize=8)
    songs, styles = {}, {}
    bar_song, bar_style, ev_bar, ev_step, ev_note, ev_vel = [], [], [], [], [], []
    nbar = 0
    for res in results:
        for song_id, style, events in res:
            bar_song.append(songs.setdefault(song_id, len(songs)))
            bar_style.append(styles.setdefault(style, len(styles)))
            for s, nt, v in events:
                ev_bar.append(nbar); ev_step.append(s); ev_note.append(nt); ev_vel.append(v)
            nbar += 1
    np.savez_compressed(
        out,
        bar_song=np.array(bar_song, np.int32), bar_style=np.array(bar_style, np.int16),
        ev_bar=np.array(ev_bar, np.int32), ev_step=np.array(ev_step, np.int8),
        ev_note=np.array(ev_note, np.int8), ev_vel=np.array(ev_vel, np.uint8),
        song_names=np.array(list(songs)), style_names=np.array(list(styles)),
        corpus=corpus)
    print(f'{corpus}: {len(jobs)} files, {len(songs)} songs, {nbar} bars, {len(ev_bar)} onsets')


if __name__ == '__main__':
    main()
