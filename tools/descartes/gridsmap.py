"""The Grids drum map in numpy, bit-exact with the firmware's ReadDrumMap.

Nodes are parsed from src/descartes/GridsResources.cpp (vendored from
pichenettes/eurorack grids/resources.cc, GPL-3.0).
"""
import os
import re

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, '..', '..', 'src', 'descartes', 'GridsResources.cpp')


def load_nodes(path=RES):
    src = open(path).read()
    nodes = {}
    for n, body in re.findall(r'uint8_t node_(\d+)\[\] = \{([^}]*)\}', src):
        nodes[int(n)] = np.array([int(v) for v in re.findall(r'\d+', body)], np.int32).reshape(3, 32)
    block = re.search(r'drum_map\[5\]\[5\] = \{(.*?)\n\};', src, re.S).group(1)
    ids = [int(v) for v in re.findall(r'node_(\d+)', block)]
    grid = np.array([nodes[i] for i in ids]).reshape(5, 5, 3, 32)   # [i][j] as in firmware
    return grid


GRID = load_nodes()


def u8mix(a, b, bal):
    return (a * (255 - bal) + b * bal) >> 8


def levels(x, y, grid=GRID):
    """Interpolated levels, shape (3, 32), for map position x, y in 0..255."""
    i, j = x >> 6, y >> 6
    fx, fy = (x << 2) & 0xFF, (y << 2) & 0xFF
    a, b = grid[i, j], grid[i + 1, j]
    c, d = grid[i, j + 1], grid[i + 1, j + 1]
    return u8mix(u8mix(a, b, fx), u8mix(c, d, fx), fy)


def fires(lv, density):
    """Firmware rule (no chaos): level > ~density. density: (3,) 0..255."""
    thr = 255 - np.asarray(density).reshape(3, 1)
    return lv > thr


def position_grid(step=8):
    """Candidate map positions for projection, 0..255 inclusive."""
    v = list(range(0, 256, step))
    if v[-1] != 255:
        v.append(255)
    return [(x, y) for x in v for y in v]


def sixteenth_levels(positions):
    """(P, 3, 16) levels on the even (sixteenth-note) steps."""
    return np.array([levels(x, y)[:, ::2] for x, y in positions])
