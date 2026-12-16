"""Reference model of the Descartes engine, step for step what the C++ does.

Integer arithmetic throughout so the C++ can be checked against it exactly
(tools/descartes/golden.py writes test vectors from this file).
"""
import numpy as np

import gridsmap

# K/S/H fill at Ratio max for a fully dense part (0..255): Ratio thins each
# part proportionally, to fill * floor / 255 at Ratio 255 (a sparse backbone)
SPARSE_FLOOR = (77, 64, 64)
MAX_HITS = (6, 4, 8)      # shipped model: percussion hits per bar at full amount (calibration target)
PERC_PENALTY = 60         # shipped model: level taken off a slot per lower slot already firing on the step


class PercConfig:
    """A percussion model: its slots, calibration targets and penalties.

    Each slot's margin on a sixteenth is level + jitter - threshold - ksh[s][p]
    for each K/S/H part p that fired. Then, by `order`:
      'fixed'   slots are decided in slot order; slot s fires if its margin
                minus pair[j][s] for each earlier slot j that fired is > 0
                (j < s; the rest of the matrix is unused).
      'margin'  slots are decided highest margin first (ties in slot order);
                slot i fires if its margin minus pair[i][j] for each slot j
                already fired on the step is > 0. pair is symmetric.
    A slot whose scaled amount is 0 never fires and blocks nothing.
    INTERPLAY I (0..200 %) blends all 18 penalties (interplay_penalty): 0 at
    I = 0, the fitted values at 100, the strict targets (where higher) at 200. `strict` is
    (STRICT KS for every vs-K and vs-S entry, STRICT H for every vs-H entry,
    STRICT PAIR for every pair); None: the fitted values (I > 100 changes
    nothing). The threshold tables are calibrated at I = 0, 50, 100, 200.
    All integers, so the C++ can match it exactly.
    """

    def __init__(self, name, slots, max_hits, pair, ksh, density=None, order='fixed', strict=None):
        self.name = name
        self.slots = list(slots)
        self.n = len(self.slots)
        self.max_hits = tuple(max_hits)
        self.pair = np.array(pair, int).reshape(self.n, self.n)
        self.ksh = np.array(ksh, int).reshape(self.n, 3)
        # Per slot, percent of the percussion amount it plays at (C++
        # Tuning::densityScale): amount_s = amount * scale // 100, up to 510
        # at 200 % (the threshold table's amount axis runs to 510); a slot at
        # amount 0 is silent.
        self.density = tuple([100] * self.n if density is None else density)
        self.order = order
        self.strict = None if strict is None else tuple(int(v) for v in strict)
        if order == 'margin' and not np.array_equal(self.pair, self.pair.T):
            raise ValueError('margin order needs a symmetric pair matrix')

    def with_penalties(self, pair=None, ksh=None):
        return PercConfig(self.name, self.slots, self.max_hits,
                          self.pair if pair is None else pair, self.ksh if ksh is None else ksh,
                          self.density, self.order, self.strict)

    def with_density(self, density):
        return PercConfig(self.name, self.slots, self.max_hits, self.pair, self.ksh,
                          density, self.order, self.strict)

    def with_strict(self, strict):
        return PercConfig(self.name, self.slots, self.max_hits, self.pair, self.ksh,
                          self.density, self.order, strict)

    def strict_tables(self):
        """(pair, ksh) of strict targets: every pair STRICT PAIR, vs K and vs S
        STRICT KS, vs H STRICT H. None strict: the fitted values."""
        if self.strict is None:
            return self.pair, self.ksh
        ks, h, pr = self.strict
        pair = np.full((self.n, self.n), pr, int)
        np.fill_diagonal(pair, 0)
        ksh = np.tile(np.array([ks, ks, h], int), (self.n, 1))
        return pair, ksh

    def penalties_at(self, interplay):
        """(pair, ksh) at INTERPLAY `interplay` (0..200), cached."""
        cache = self.__dict__.setdefault('_at', {})
        if interplay not in cache:
            sp, sk = self.strict_tables()
            f = np.vectorize(lambda p, s: interplay_penalty(int(p), int(s), interplay))
            pair = f(self.pair, sp) if self.n > 1 else self.pair.copy()
            np.fill_diagonal(pair, 0)
            cache[interplay] = (pair.astype(int), f(self.ksh, sk).astype(int))
        return cache[interplay]

    def at_interplay(self, interplay):
        """This config with its penalties as INTERPLAY `interplay` makes them
        (for calibrate.simulate and perc_metrics)."""
        pair, ksh = self.penalties_at(interplay)
        return PercConfig(self.name, self.slots, self.max_hits, pair, ksh,
                          self.density, self.order, self.strict)

    def describe(self):
        sep = '-' if self.order == 'margin' else '>'
        pairs = ', '.join('%s%s%s %d' % (self.slots[j], sep, self.slots[s], self.pair[j, s])
                          for s in range(self.n) for j in range(s))
        kp = ', '.join('%s-vs-%s %d' % (self.slots[s], 'KSH'[p], self.ksh[s, p])
                       for s in range(self.n) for p in range(3) if self.ksh[s, p])
        return '%s order; MAX_HITS %s; pair penalties: %s; K/S/H penalties: %s' % (
            self.order, self.max_hits, pairs, kp or 'none')


# The shipped model: penalty 60 per lower slot already firing, nothing against K/S/H.
THREE = PercConfig('3out', ['P1 drums', 'P2 accents', 'P3 shakers'], MAX_HITS,
                   np.triu(np.full((3, 3), PERC_PENALTY), 1), np.zeros((3, 3)))

# Four data-driven outputs (design doc, "Four percussion outputs"), not shipped.
# MAX_HITS: median hits per bar of each output in held-out corpus bars where all
# four play (the rule that gives the shipped (6, 4, 8) for the three slots).
# Penalties tuned by tune4.py toward the corpus's same-step rates per pair and
# SHAKER's off-K/S/H and inside-hat shares (values and reasoning in tune4.py).
MAX_HITS_4 = (5, 3, 4, 8)
# Fixed order, tuned 2026-12-14 (tune4.py): at Ratio 255 every pair's same-step
# rate is within 0.006 of the corpus's; over typical settings SHAKER's off-K/S/H
# share is 0.33 (corpus 0.325) and its inside-hat bar share 0.02 (corpus 0.33).
# Kept for comparison (FOUR_FIXED; tables in tables4-fixedorder.npz).
PAIR_4_FIXED = [[0, 162, 53, 36],  # row j: penalty on later slot s when j fired
                [0, 0, 6, 10],
                [0, 0, 0, 7],
                [0, 0, 0, 0]]
# Margin order (the shipped model): symmetric, at 100 % density scales.
# 2026-12-15 refit (tune4.py): SHAKER vs S/H to the corpus's SHAKER shares
# (stage ksh, then joint), then the pairs again with those held (stage pairs):
# at Ratio 255 the pair same-step rates' squared error is 0.00016; hits per
# bar 4.40 / 3.05 / 4.02 / 8.32 against MAX_HITS_4 (5, 3, 4, 8).
PAIR_4 = [[0, 74, 22, 30],   # HAND HI, HAND LO, BELL, SHAKER
          [74, 0, 1, 11],
          [22, 1, 0, 18],
          [30, 11, 18, 0]]
KSH_4 = [[0, 0, 0],          # row s: penalty when K, S, H fired on the step
         [0, 0, 0],
         [160, 140, 0],      # BELL off the kick and snare, by ear 2026-12-15 and 16 (corpus: none)
         [0, 69, 0]]         # SHAKER vs snare, vs hat. Hat at 0, the floor: the
                             # corpus's on-hat share (0.536) is out of reach (0.25)
# Defaults of the module's density knobs at noon (HAND for both HAND outputs)
# chosen by ear 2026-12-14.
DENSITY_4 = (100, 100, 70, 130)
# The JITTER knob's spread at full CW: the old maximum, Chaos 255 at a 200 %
# jitter scale, (255 >> 2) * 200 // 100. Spread = round(knob * JITTER_MAX).
JITTER_MAX = 126
# INTERPLAY's strict targets (STRICT KS, STRICT H, STRICT PAIR): the
# penalties at I = 200. Fitted 2026-12-15 (tune4.py --stage strict, STRICT H
# = STRICT KS // 2): at I = 200, Ratio 255 and 100 % scales, 0.670 of all
# percussion hits land off K/S/H steps (0.561 at I = 100) and the mean pair
# same-step rate is 0.127, half the corpus's 0.251. STRICT KS then raised to
# 85 by ear (2026-12-15); STRICT H and STRICT PAIR as fitted.
STRICT_4 = (85, 34, 46)

FOUR = PercConfig('4out', ['HAND HI', 'HAND LO', 'BELL', 'SHAKER'], MAX_HITS_4, PAIR_4, KSH_4,
                  DENSITY_4, order='margin', strict=STRICT_4)
KSH_4_FIXED = [[0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 79, 48]]
FOUR_FIXED = PercConfig('4out-fixed', FOUR.slots, MAX_HITS_4, PAIR_4_FIXED, KSH_4_FIXED, DENSITY_4)

CONFIGS = {'3out': THREE, '4out': FOUR}


class Lfsr:
    """avrlib Random: 16-bit Galois LFSR, x^16 + x^14 + x^13 + x^11."""

    def __init__(self, seed=0x21):
        self.state = seed

    def byte(self):
        s = self.state
        s = (s >> 1) ^ (-(s & 1) & 0xB400)
        self.state = s & 0xFFFF
        return self.state >> 8


def interplay_penalty(p, strict, interplay):
    """One penalty at INTERPLAY 0..200 %: p * I / 100 up to 100, then from p
    toward `strict` (reached at 200), or staying at p if strict is lower: more
    INTERPLAY never loosens a penalty. Non-negative operands, so // truncates
    like C; clamped 0..255."""
    if interplay <= 100:
        v = p * interplay // 100
    else:
        v = p + max(0, strict - p) * (interplay - 100) // 100
    return max(0, min(255, v))


def u8mix(a, b, bal):
    return (a * (255 - bal) + b * bal) >> 8


def effective_fill(density, floor, ratio):
    if ratio == 0:
        return density
    # Proportional thinning: never above density, density * floor / 255 at
    # Ratio 255. Operands are non-negative, so // truncates like C.
    return density * (65025 - ratio * (255 - floor)) // 65025


def perc_amount(ratio, densities=None):
    """0..255, set by Ratio alone (two straight lines, through a quarter at
    noon: squared, as it first was, left the bottom third silent); the K/S/H
    fills no longer enter. `densities` is accepted and ignored, for callers
    of the old room rule."""
    return ratio // 2 if ratio < 128 else 64 + (ratio - 128) * 191 // 127


def interp_index(v, points, vmax=255):
    """0..vmax -> (index, weight 0..256) over `points` evenly spaced points."""
    num = v * (points - 1)
    i, w = num // vmax, (num % vmax) * 256 // vmax
    if i >= points - 1:
        i, w = points - 2, 256
    return i, w


def lerp256(p, q, w):
    return (p * (256 - w) + q * w) >> 8


def node_threshold(table, node, slot, fill, amount):
    """One node's threshold, bilinear over skeleton fill and amount."""
    fi, fw = interp_index(fill, table.shape[2])
    # Amount axis: points 255 / 16 apart, so 17 points cover 0..255 and 33
    # cover 0..510 (calibrate.AMOUNT_MAX); both index identically below 255.
    ai, aw = interp_index(amount, table.shape[3], 255 * (table.shape[3] - 1) // 16)
    t = table[node, slot].astype(int)
    lo = lerp256(t[fi, ai], t[fi, ai + 1], aw)
    hi = lerp256(t[fi + 1, ai], t[fi + 1, ai + 1], aw)
    return lerp256(lo, hi, fw)


def perc_threshold(table, slot, fill, amount, x, y, interplay=100):
    """Threshold at map position x, y: the four nodes blended like ReadDrumMap.
    A table with an INTERPLAY axis (25, n, fills, amounts, 4: I = 0, 50, 100, 200)
    is read at both slices around `interplay` and blended linearly."""
    if table.ndim == 5:
        if interplay <= 100:
            lo = 0 if interplay <= 50 else 1
            w = (interplay - 50 * lo) * 256 // 50
        else:
            lo, w = 2, (interplay - 100) * 256 // 100
        hi = lo + 1
        return lerp256(perc_threshold(table[..., lo], slot, fill, amount, x, y),
                       perc_threshold(table[..., hi], slot, fill, amount, x, y), w)
    i, j = x >> 6, y >> 6
    fx, fy = (x << 2) & 0xFF, (y << 2) & 0xFF
    a = node_threshold(table, i * 5 + j, slot, fill, amount)
    b = node_threshold(table, (i + 1) * 5 + j, slot, fill, amount)
    c = node_threshold(table, i * 5 + j + 1, slot, fill, amount)
    d = node_threshold(table, (i + 1) * 5 + j + 1, slot, fill, amount)
    return u8mix(u8mix(a, b, fx), u8mix(c, d, fx), fy)


class Engine:
    def __init__(self, tables, thresholds=None, seed=0x21, perc_seed=0x5A5A, config=THREE):
        self.config = config
        self.tables = tables            # (25, n, 128) uint8
        self.thresholds = thresholds    # (25, n, 9, 33[, 4]) uint8: node, slot, skeleton fill, amount[, I]
        # K/S/H use the firmware's generator, advanced on every tick as Evaluate()
        # does; percussion jitter has its own, so K/S/H's random stream is the
        # firmware's whatever Ratio is.
        self.rng = Lfsr(seed)
        self.perc_rng = Lfsr(perc_seed)
        self.step = 0
        self.pulse = 0
        self.perturb = [0, 0, 0]
        self.jitter = np.zeros((config.n, 16), int)

    def perc_level(self, slot, ctx, x, y):
        i, j = x >> 6, y >> 6
        fx, fy = (x << 2) & 0xFF, (y << 2) & 0xFF
        t = self.tables
        a = int(t[i * 5 + j, slot, ctx]); b = int(t[(i + 1) * 5 + j, slot, ctx])
        c = int(t[i * 5 + j + 1, slot, ctx]); d = int(t[(i + 1) * 5 + j + 1, slot, ctx])
        return u8mix(u8mix(a, b, fx), u8mix(c, d, fx), fy)

    def evaluate(self, x, y, chaos, densities, ratio, interplay=100, jitter=0):
        """One Grids step (32nd note). Returns (triggers[3 + n], accents[3]).
        chaos: K/S/H only, as Grids. jitter: the percussion jitter spread,
        0..JITTER_MAX (the module's JITTER knob)."""
        step = self.step
        if step == 0:
            randomness = chaos >> 2
            for i in range(3):
                self.perturb[i] = (self.rng.byte() * randomness) >> 8
            spread = jitter
            for s in range(self.config.n):
                for k in range(16):
                    self.jitter[s, k] = ((self.perc_rng.byte() * spread) >> 8) - (spread >> 1)
        cfg = self.config
        trig = [0] * (3 + cfg.n)
        acc = [0] * 3
        lv = gridsmap.levels(x, y)
        eff = [effective_fill(densities[i], SPARSE_FLOOR[i], ratio) for i in range(3)]
        for i in range(3):
            level = int(lv[i, step])
            if level < 255 - self.perturb[i]:
                level += self.perturb[i]
            else:
                level = 255
            if level > 255 - eff[i]:
                trig[i] = 1
                if level > 192:
                    acc[i] = 1
        amount = perc_amount(ratio, densities)
        # Amount 0 (always at Ratio 0): no percussion at all. A threshold of 255
        # is not enough, since jitter can push a level above 255.
        if step % 2 == 0 and amount > 0:
            ksh = trig[0] | (trig[1] << 1) | (trig[2] << 2)
            six = step >> 1
            fill = sum(eff) // 3
            ctx = ksh + 8 * six
            pair, kshp = cfg.penalties_at(interplay)
            margin = {}            # active slots only: amount 0 never fires, blocks nothing
            for s in range(cfg.n):
                amount_s = amount * cfg.density[s] // 100
                if amount_s == 0:
                    continue
                kpen = sum(int(kshp[s, p]) for p in range(3) if trig[p])
                level = self.perc_level(s, ctx, x, y) + int(self.jitter[s, six])
                margin[s] = level - perc_threshold(self.thresholds, s, fill, amount_s, x, y, interplay) - kpen
            if cfg.order == 'margin':
                order = sorted(margin, key=lambda s: (-margin[s], s))
            else:
                order = sorted(margin)
            fired = []
            for s in order:
                if cfg.order == 'margin':
                    pen = sum(int(pair[s, j]) for j in fired)
                else:
                    pen = sum(int(pair[j, s]) for j in fired)
                if margin[s] - pen > 0:
                    trig[3 + s] = 1
                    fired.append(s)
        return trig, acc

    def seed(self, seed, perc_seed):
        """Both generators' states (C++ Engine::seed)."""
        self.rng.state = seed
        self.perc_rng.state = perc_seed

    def reset(self):
        self.step = 0
        self.pulse = 0

    def tick_clock(self, x, y, chaos, densities, ratio, num_ticks, interplay=100, jitter=0):
        """Firmware TickClock: Evaluate (random update every tick; a step only
        when pulse == 0), then advance. Returns (triggers, accents) or None."""
        self.rng.state = ((self.rng.state >> 1) ^ (-(self.rng.state & 1) & 0xB400)) & 0xFFFF
        out = self.evaluate(x, y, chaos, densities, ratio, interplay, jitter) if self.pulse == 0 else None
        self.pulse += num_ticks
        while self.pulse >= 3:
            self.pulse -= 3
            self.step += 1
        if self.step >= 32:
            self.step -= 32
        return out

    def tick(self, x, y, chaos, densities, ratio, interplay=100, jitter=0):
        """One 4 PPQN clock (a sixteenth: two 32nd-note steps, the odd one skipped)."""
        return self.tick_clock(x, y, chaos, densities, ratio, 6, interplay, jitter)

    def bar(self, x, y, chaos, densities, ratio, interplay=100, jitter=0):
        """16 sixteenth-note steps: (3 + n, 16) triggers."""
        rows = []
        for _ in range(16):
            t, _ = self.tick(x, y, chaos, densities, ratio, interplay, jitter)
            rows.append(t)
        return np.array(rows).T
