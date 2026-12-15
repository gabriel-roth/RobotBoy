"""Calibrate the percussion thresholds per node, slot, skeleton fill and amount.

Percussion conditioned on K/S/H fires more over a busy skeleton, and each
region's levels sit differently, so the threshold depends on the map node,
the K/S/H effective fill and the amount. For each node (averaged over a 3 x 3
patch of positions around it), each of FILL_POINTS skeleton fills (all
three parts at that effective fill) and AMOUNT_POINTS amounts, find the
per-slot thresholds that give amount / 255 * MAX_HITS hits per bar.
The amount axis runs to AMOUNT_MAX = 510, not 255: a density scale above
100 % pushes an output's amount past 255 (up to 510 at 200 %), and those
points are calibrated by the same rule (up to 2 x MAX_HITS). Point n sits at
amount n * 255 / 16, so the first 17 are the old 0..255 axis, unchanged.
A target no threshold reaches gets threshold 0, the table's floor: every
context whose (penalised, jittered) level is above 0 fires, so contexts the
model never saw still stay silent. Slots
interact through the collision penalties, so they are solved together.
`config` (engine.PercConfig) gives the slots, targets and penalties; the
default is the shipped three-slot model.
The engine blends nodes like the levels and interpolates fill and amount.
"""
import numpy as np

import engine
import gridsmap

POS = [(x, y) for x in np.linspace(0, 255, 17).astype(int) for y in np.linspace(0, 255, 17).astype(int)]
AMOUNT_POINTS = 33        # 0..AMOUNT_MAX, 255 / 16 apart
AMOUNT_MAX = 510
INTERPLAY_POINTS = (0, 50, 100, 200)   # the INTERPLAY axis (engine.perc_threshold)
FILL_POINTS = 9


def blended_tables(tables, positions):
    """(P, n_slots, nctx) levels per position, interpolated like ReadDrumMap."""
    out = np.zeros((len(positions), tables.shape[1], tables.shape[2]), np.int64)
    t = tables.astype(np.int64)
    for p, (x, y) in enumerate(positions):
        i, j = x >> 6, y >> 6
        fx, fy = (x << 2) & 0xFF, (y << 2) & 0xFF
        a, b = t[i * 5 + j], t[(i + 1) * 5 + j]
        c, d = t[i * 5 + j + 1], t[(i + 1) * 5 + j + 1]
        out[p] = engine.u8mix(engine.u8mix(a, b, fx), engine.u8mix(c, d, fx), fy)
    return out


def skeleton(positions, densities, ratio):
    """(P, 16) K/S/H bits fired on the sixteenths (no chaos)."""
    lv = gridsmap.sixteenth_levels(positions)                       # (P, 3, 16)
    eff = np.array([engine.effective_fill(densities[i], engine.SPARSE_FLOOR[i], ratio) for i in range(3)])
    fired = lv > (255 - eff)[None, :, None]
    return fired[:, 0] * 1 + fired[:, 1] * 2 + fired[:, 2] * 4


def simulate(blend, ksh, thr, config=engine.THREE, jitter=None, active=None):
    """One bar. thr: (n,) or (P, n); jitter (P, n, 16) or None; active (P, n)
    bool or None (inactive: scaled amount 0, never fires, blocks nothing).
    Returns (P, n, 16) hits. Same arithmetic and order rule (config.order) as
    engine.Engine.evaluate's percussion."""
    P = blend.shape[0]
    n = config.n
    thr = np.broadcast_to(np.asarray(thr, float), (P, n))
    act = np.ones((P, n), bool) if active is None else np.broadcast_to(active, (P, n))
    out = np.zeros((P, n, 16), bool)
    rows = np.arange(P)
    pair = config.pair
    for k in range(16):
        ctx = ksh[:, k] + 8 * k
        kpen = np.zeros((P, n), int)
        for p in range(3):
            kpen += ((ksh[:, k] >> p) & 1)[:, None] * config.ksh[None, :, p]
        margin = blend[rows[:, None], np.arange(n)[None, :], ctx[:, None]] - kpen - thr
        if jitter is not None:
            margin = margin + jitter[:, :, k]
        fired = np.zeros((P, n), bool)
        if config.order == 'margin':
            # Highest margin first, ties in slot order (stable sort); inactive
            # slots last, and they never fire
            key = np.where(act, -margin, np.inf)
            order = np.argsort(key, axis=1, kind='stable')
            for r in range(n):
                s = order[:, r]
                pen = (fired * pair[s]).sum(1)
                fire = act[rows, s] & (margin[rows, s] - pen > 0)
                fired[rows, s] = fire
        else:
            for s in range(n):
                pen = (fired[:, :s] * pair[:s, s][None, :]).sum(1)
                fired[:, s] = act[:, s] & (margin[:, s] - pen > 0)
        out[:, :, k] = fired
    return out


def node_patches():
    """(25 * 9) positions: a 3 x 3 patch around each node, node-major."""
    pos = []
    for i in range(5):
        for j in range(5):
            for di in (-16, 0, 16):
                for dj in (-16, 0, 16):
                    pos.append((int(np.clip(64 * i + di, 0, 255)), int(np.clip(64 * j + dj, 0, 255))))
    return pos


def calibrate_interplay(tables, config, points=AMOUNT_POINTS, proportional=False, log=None):
    """uint8 (25, n_slots, FILL_POINTS, points, 4): the thresholds with the
    penalties as INTERPLAY 0, 50, 100 and 200 % make them, so each output's hits
    per bar hold across INTERPLAY (the engine blends the slices linearly).
    proportional: calibrate_proportional (the other outputs at the config's
    density proportions); else calibrate (all at the same amount)."""
    out = []
    for i in INTERPLAY_POINTS:
        cfg = config.at_interplay(i)
        t = calibrate(tables, cfg, points)
        if proportional:
            t = calibrate_proportional(tables, cfg, t, log=log)
        out.append(t)
    return np.stack(out, axis=-1)


def amount_lookup(table, amount):
    """table (25, points) along the amount axis, read at `amount` (25,) as the
    engine does (interp_index, lerp256)."""
    points = table.shape[1]
    vmax = 255 * (points - 1) // 16
    out = np.empty(table.shape[0])
    for g in range(table.shape[0]):
        i, w = engine.interp_index(int(amount[g]), points, vmax)
        out[g] = engine.lerp256(int(table[g, i]), int(table[g, i + 1]), w)
    return out


PROPORTIONAL_ITERS = 40
PROPORTIONAL_TOL = 0.001   # stop when fewer cells than this change in a pass


def calibrate_proportional(tables, config, init, log=None):
    """Thresholds for outputs that play at different density scales
    (config.density, e.g. the noon knobs 100 / 100 / 70 / 130).

    Output i's point n (its own scaled amount A = n * 255 / 16) still aims at
    A / 255 * MAX_HITS_i hits per bar, but the other outputs run beside it at
    the amounts they'd have then: a_j = A * s_j / s_i, clamped to 0..510, with
    their thresholds read from the table at a_j. Each output's point couples
    to the others' off-grid points, so it's a fixed point, solved by damped
    Jacobi iteration from `init` (the equal-amount table): each pass bisects
    every output's threshold at every point with the others held at the
    previous pass's table, all four outputs batched in one simulation, and
    moves each cell halfway to its bisected value (undamped, the coupled
    outputs settle into a cycle). Stops when fewer than PROPORTIONAL_TOL of
    the cells change, or after PROPORTIONAL_ITERS passes. With equal scales
    this is calibrate()'s problem, solved there jointly."""
    n_s = config.n
    dens = np.array(config.density, float)
    positions = node_patches()
    group = np.repeat(np.arange(25), 9)
    blend1 = blended_tables(tables, positions)
    blend = np.concatenate([blend1] * n_s)                   # run i = rows i*225 ..
    cur = init.astype(np.int64).copy()
    points = cur.shape[3]
    for it in range(PROPORTIONAL_ITERS):
        new = cur.copy()
        for f in range(FILL_POINTS):
            fill = int(round(255 * f / (FILL_POINTS - 1)))
            ksh1 = skeleton(positions, (fill,) * 3, 0)
            ksh = np.concatenate([ksh1] * n_s)
            for n in range(1, points):
                A = n * 255 / 16
                target = np.array(config.max_hits) * n / 16
                # fixed[i][:, j]: output j's threshold per node in run i
                thr = np.zeros((n_s, 25, n_s))
                for i in range(n_s):
                    if dens[i] == 0:
                        continue
                    for j in range(n_s):
                        if j != i:
                            a = min(AMOUNT_MAX, int(A * dens[j] / dens[i]))
                            thr[i, :, j] = amount_lookup(cur[:, j, f, :], np.full(25, a))
                lo, hi = np.zeros((25, n_s)), np.full((25, n_s), 255.0)
                for _ in range(10):
                    mid = (lo + hi) / 2
                    t = thr.copy()
                    for i in range(n_s):
                        t[i, :, i] = np.floor(mid[:, i])
                    rows = np.concatenate([t[i][group] for i in range(n_s)])   # (n_s * 225, n_s)
                    hits = simulate(blend, ksh, rows, config).sum(2)
                    mean = np.stack([np.array([hits[i * 225:(i + 1) * 225][group == g, i].mean()
                                               for g in range(25)]) for i in range(n_s)], 1)
                    above = mean > target[None, :]
                    lo = np.where(above, mid, lo)
                    hi = np.where(above, hi, mid)
                new[:, :, f, n] = np.floor((lo + hi) / 2)
        new = np.floor((cur + new) / 2).astype(np.int64)
        new = np.minimum.accumulate(new, 3)
        change = np.abs(new - cur).max()
        changed = (new != cur).mean()
        cur = new
        if log:
            log('  proportional pass %d: max change %d, cells changed %.4f' % (it + 1, change, changed))
        if changed < PROPORTIONAL_TOL:
            break
    return cur.astype(np.uint8)


def calibrate(tables, config=engine.THREE, points=AMOUNT_POINTS):
    """Returns uint8 (25, n_slots, FILL_POINTS, points). Fewer points than
    AMOUNT_POINTS give the same leading points (tune4.py fits on 0..255)."""
    positions = node_patches()
    group = np.repeat(np.arange(25), 9)
    blend = blended_tables(tables, positions)
    out = np.zeros((25, config.n, FILL_POINTS, points))
    for f in range(FILL_POINTS):
        fill = int(round(255 * f / (FILL_POINTS - 1)))
        ksh = skeleton(positions, (fill,) * 3, 0)
        out[:, :, f, 0] = 255
        for n in range(1, points):
            # amount n * 255 / 16, so amount / 255 = n / 16 (the old axis's
            # n / (17 - 1), same arithmetic, so its points come out unchanged)
            target = np.array(config.max_hits) * n / 16
            lo, hi = np.zeros((25, config.n)), np.full((25, config.n), 255.0)
            for _ in range(10):
                mid = (lo + hi) / 2
                hits = simulate(blend, ksh, np.floor(mid)[group], config).sum(2)      # (225, n)
                mean = np.array([hits[group == g].mean(0) for g in range(25)])
                above = mean > target[None, :]
                lo = np.where(above, mid, lo)
                hi = np.where(above, hi, mid)
            out[:, :, f, n] = np.floor((lo + hi) / 2)
    out = np.minimum.accumulate(out, 3)                              # monotone in amount
    return out.astype(np.uint8)
