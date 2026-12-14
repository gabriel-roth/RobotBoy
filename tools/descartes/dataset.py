"""Turn extracted corpus bars into K/S/H + percussion-class bitmasks.

One row per distinct bar per song (a song's repeated bars count once), so
long songs with one loop don't dominate the statistics.
"""
import numpy as np

KICK = {35, 36}
SNARE = {38, 40}
HAT = {42, 44, 46, 51, 59}          # closed/pedal/open hat and ride: the time-keeper
# Non-K/S/H percussion classes (General MIDI). Crashes, whistles, vibraslap
# and non-GM notes are left out: they are punctuation or effects, not parts.
PERC = [37, 39, 41, 43, 45, 47, 48, 50, 53, 54, 56, 60, 61, 62, 63, 64, 65, 66,
        67, 68, 69, 70, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82]
GM_NAMES = {37: 'side stick', 39: 'clap', 41: 'low floor tom', 43: 'high floor tom', 45: 'low tom',
            47: 'low-mid tom', 48: 'hi-mid tom', 50: 'high tom', 53: 'ride bell', 54: 'tambourine',
            56: 'cowbell', 60: 'hi bongo', 61: 'low bongo', 62: 'mute hi conga', 63: 'open hi conga',
            64: 'low conga', 65: 'high timbale', 66: 'low timbale', 67: 'high agogo', 68: 'low agogo',
            69: 'cabasa', 70: 'maracas', 73: 'short guiro', 74: 'long guiro', 75: 'claves',
            76: 'hi wood block', 77: 'low wood block', 78: 'mute cuica', 79: 'open cuica',
            80: 'mute triangle', 81: 'open triangle', 82: 'shaker'}


def build(npz_paths):
    rows = {}
    out = {k: [] for k in ('k', 's', 'h', 'kv', 'sv', 'hv', 'perc', 'song', 'style', 'corpus')}
    song_offset = 0
    style_names = []
    for ci, path in enumerate(npz_paths):
        z = np.load(path)
        nb = len(z['bar_song'])
        bar, step, note, vel = z['ev_bar'], z['ev_step'].astype(np.int64), z['ev_note'].astype(np.int64), z['ev_vel']
        bit = (1 << step).astype(np.int64)
        masks = {}
        for name, notes in (('k', KICK), ('s', SNARE), ('h', HAT)):
            m = np.zeros(nb, np.int64)
            sel = np.isin(note, list(notes))
            np.bitwise_or.at(m, bar[sel], bit[sel])
            masks[name] = m
            v = np.zeros((nb, 16), np.uint8)
            np.maximum.at(v, (bar[sel], step[sel]), vel[sel])
            masks[name + 'v'] = v
        perc = np.zeros((nb, len(PERC)), np.int64)
        pidx = np.full(128, -1)
        pidx[PERC] = np.arange(len(PERC))
        sel = pidx[note] >= 0
        np.bitwise_or.at(perc, (bar[sel], pidx[note[sel]]), bit[sel])
        songs = z['bar_song']
        styles = z['bar_style'] + len(style_names)
        style_names += list(z['style_names'])
        for b in range(nb):
            key = (ci, int(songs[b]), int(masks['k'][b]), int(masks['s'][b]), int(masks['h'][b]),
                   perc[b].tobytes())
            if key in rows:
                continue
            rows[key] = True
            out['k'].append(masks['k'][b]); out['s'].append(masks['s'][b]); out['h'].append(masks['h'][b])
            out['kv'].append(masks['kv'][b]); out['sv'].append(masks['sv'][b]); out['hv'].append(masks['hv'][b])
            out['perc'].append(perc[b]); out['song'].append(song_offset + songs[b])
            out['style'].append(styles[b]); out['corpus'].append(ci)
        song_offset += len(z['song_names'])
    d = {k: np.array(v) for k, v in out.items()}
    d['style_names'] = np.array(style_names)
    return d


def bits(mask, n=16):
    """(N,) int masks -> (N, n) bool."""
    return ((np.asarray(mask)[:, None] >> np.arange(n)) & 1).astype(bool)


if __name__ == '__main__':
    import sys
    d = build(sys.argv[2:])
    np.savez_compressed(sys.argv[1], **d)
    print(len(d['k']), 'bars')
