"""Plot K/S/H and percussion hits per bar across the Ratio x Density plane.

Density here is all three fills at the same value. Each cell is the mean
over a 17 x 17 grid of map positions. Two candidate amount curves:
  linear:  amount = r * (1 - D (1 - r))
  squared: amount = r * (1 - D (1 - r))^2      (the engine's)
Usage: python plot_mapping.py <data dir> <tables.npz> <out.png>
"""
import sys

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

import calibrate
import engine

GRID = np.arange(0, 256, 15)


def amount_linear(r, dens):
    m = sum(dens) // 3
    room = (65025 - m * (255 - r)) * 255 // 65025
    return r * room // 255


def surface(tables, lut, amount_fn):
    blend = calibrate.blended_tables(tables, calibrate.POS)
    ksh_hits = np.zeros((len(GRID), len(GRID), 3))
    perc_hits = np.zeros((len(GRID), len(GRID), 3))
    for i, r in enumerate(GRID):
        for j, dv in enumerate(GRID):
            dens = (int(dv),) * 3
            ksh = calibrate.skeleton(calibrate.POS, dens, int(r))
            for p in range(3):
                ksh_hits[i, j, p] = ((ksh >> p) & 1).sum(1).mean()
            a = amount_fn(int(r), dens)
            fill = sum(engine.effective_fill(int(dv), engine.SPARSE_FLOOR[k], int(r)) for k in range(3)) // 3
            thr = np.array([[255 if a == 0 else engine.perc_threshold(lut, s, fill, a, x, y) for s in range(3)]
                            for x, y in calibrate.POS], float)
            perc_hits[i, j] = calibrate.simulate(blend, ksh, thr).sum(2).mean(0)
    return ksh_hits, perc_hits


def main():
    z = np.load(sys.argv[2])
    tables, lut = z['levels'], z['thresholds']
    fig, axes = plt.subplots(2, 3, figsize=(15, 9), constrained_layout=True)
    ksh_hits, perc_lin = surface(tables, lut, amount_linear)
    _, perc_sq = surface(tables, lut, engine.perc_amount)
    panels = [
        (ksh_hits.sum(2), 'K+S+H hits / bar'),
        (perc_lin.sum(2), 'Percussion hits / bar (linear amount)'),
        (perc_sq.sum(2), 'Percussion hits / bar (squared amount: chosen)'),
        (ksh_hits[:, :, 0], 'Kick hits / bar'),
        (ksh_hits.sum(2) + perc_sq.sum(2), 'All six parts (squared amount)'),
        (perc_sq[:, :, 2] / np.maximum(perc_sq.sum(2), 1e-9), 'Slot 3 share of percussion'),
    ]
    for ax, (img, title) in zip(axes.ravel(), panels):
        im = ax.imshow(img, origin='lower', aspect='auto', cmap='viridis',
                       extent=[GRID[0] / 255, GRID[-1] / 255, GRID[0] / 255, GRID[-1] / 255])
        cs = ax.contour(GRID / 255, GRID / 255, img, colors='white', linewidths=0.6)
        ax.clabel(cs, fontsize=7, fmt='%.0f' if img.max() > 2 else '%.2f')
        ax.set_title(title)
        ax.set_xlabel('Density (all three fills)')
        ax.set_ylabel('Ratio')
        fig.colorbar(im, ax=ax)
    fig.savefig(sys.argv[3], dpi=110)
    print('wrote', sys.argv[3])


if __name__ == '__main__':
    main()
