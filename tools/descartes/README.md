# Descartes offline pipeline

Everything that produces the percussion tables in `src/descartes/PercTables.cpp`, the golden vectors in `tests/descartes/golden_vectors.hpp`, and the listening examples.
None of it runs at build time: the module only needs the generated C++.
Python is the venv at `~/Dev/python-scripts/.venv/` (numpy, scipy, matplotlib, mido).
Run everything from this directory.

Data lives outside the repo in the git-ignored `local/descartes/`: `corpus/` (downloads), `data/` (npz intermediates), `results/` (plots), `report/` (listening examples).
`D=~/Dev/RobotBoy/local/descartes` below.

## Corpus

Only aggregate step statistics are stored in the module, never a corpus pattern.

| Corpus | Source used | File | SHA-256 |
|---|---|---|---|
| Groove MIDI Dataset v1.0.0 (Magenta, CC BY 4.0), MIDI-only zip | `https://storage.googleapis.com/magentadata/datasets/groove/groove-v1.0.0-midionly.zip` | `$D/corpus/gmd/gmd.zip` | `651cbc524ffb891be1a3e46d89dc82a1cecb09a57c748c7b45b844c4841dcc1e` |
| Lakh MIDI Dataset, clean_midi (Colin Raffel, CC BY 4.0) | `http://hog.ee.columbia.edu/craffel/lmd/clean_midi.tar.gz` | `$D/corpus/lmd/clean_midi.tar.gz` | `de1bb64cbc0cf35545a05b5c3e786aa6890cfa144edffc4b827ff41bf8c33dc5` |

The checksums are of the files used (`shasum -a 256`); the GMD one was also compared with the value Magenta publishes.
Unpack the zip to `$D/corpus/gmd/` (it creates `groove/`) and the tarball to `$D/corpus/lmd/` (it creates `clean_midi/`).
WaivOps (`$D/corpus/waivops/`) was downloaded and rejected: audio only, no note timing.

## Pipeline, in order

```
python corpus.py gmd $D/corpus/gmd/groove       $D/data/gmd.npz
python corpus.py lmd $D/corpus/lmd/clean_midi   $D/data/lmd.npz
python dataset.py    $D/data/bars.npz $D/data/gmd.npz $D/data/lmd.npz
python project.py    $D/data/bars.npz $D/data/proj.npz
python train.py      $D/data ../../src/descartes/PercTables.cpp $D/data/tables.npz
python plot_mapping.py $D/data $D/data/tables.npz $D/results/ratio-density.png
python exp_context.py    $D/data $D/results/context.npy
python exp_collisions.py $D/data
python exp_variety.py    $D/data
python golden.py         $D/data/tables.npz
python render.py
```

(`train.py`'s second argument is the output `.cpp`, here the repo's `src/descartes/PercTables.cpp`.)

1. `corpus.py` reads MIDI, keeps 4/4 bars whose onsets sit within a quarter of a sixteenth of the grid (at most 15% off) and with at least 3 drum onsets, and writes onsets (bar, step, GM note, velocity).
   GMD's Roland TD-11 pitches are remapped to General MIDI.
2. `dataset.py` merges both corpora into per-bar bitmasks: K (35, 36), S (38, 40), H (hats and ride) and 32 percussion classes.
   Each song counts a given bar pattern once, so one-loop songs don't dominate.
3. `project.py` assigns every bar a Grids map position (33 x 33 candidates): the one where Grids' K/S/H, at the best fill per part, differs least from the bar's K/S/H.
4. `train.py` learns P(slot hits | K/S/H on this step, sixteenth position, region) for the four percussion outputs (HAND HI, HAND LO, BELL, SHAKER; `--model 4out`, the default), 25 regions (one per Grids node), turns it into 0-255 levels (`levels.py`: lift 1, per-region quantile mapping, per-slot density), calibrates the threshold table (`calibrate.py`) and writes `PercTables.cpp` plus `tables4.npz`.
   `model.py` has the tables, smoothing and the slot role definitions; `gridsmap.py` is the Grids drum map in numpy.
5. `plot_mapping.py` plots K/S/H and percussion hits per bar over Ratio x Density.
6. `golden.py` runs `engine.py` (the reference model of the C++ engine) and writes the golden vectors; it aborts if `tables4.npz` differs from the committed `PercTables.cpp`.
7. `render.py` makes the listening examples (below).

`engine.py` is the authoritative reference for the shipped model: per-tick Grids, per-node thresholds, Ratio's proportional K/S/H thinning toward the sparse floor, the amount curve, the `engine.FOUR` per-pair and SHAKER-vs-snare/hat penalties, and a separate percussion LFSR for Chaos jitter.

## Experiments

All figures are on held-out songs (one in five, by hash).
Results and the decisions they led to are in the design spec's research section.

- `exp_context.py`: which context features predict a slot's hits, and how many regions (1, 4, 9, 25).
  Reports held-out log-loss, rank AUC and sparsity (share of steps whose region cell saw fewer than 10 cases).
  Chose step x K/S/H over 25 regions; the slot's own previous step predicts best but makes parts bistable under fixed thresholds.
- `exp_collisions.py` (with `generate.py`): how to stop the three slots hitting together too often.
  Compares independent, sequential conditioning, single voice, cap at two and soft suppression at several penalties, by the share of percussion steps where two or more slots hit versus the corpus, calibrated to the corpus hit counts.
  Chose a penalty on the level, now 60 per lower slot already firing.
  (It predates the final model, which has no previous-step context and uses the calibrated threshold table.)
- `exp_variety.py`: how lift and quantile calibration change the patterns.
  Runs the reference engine over a grid of positions and reports hits per bar, variety between positions, off-beat share and distance to the nearest corpus bar.
  Chose lift 1 and per-region quantiles.
- `calibrate.py` is imported by `train.py`, not run alone: it solves the threshold table for each node, skeleton fill and amount so that amount / 255 x (6, 4, 8) hits per bar come out.

## Listening examples: `render.py`

```
python render.py [--out DIR] [--data DIR] [--verify-only]
```

It takes about a minute (an exhaustive threshold search at each rendered position).
Default output `$D/report/`: WAVs (120 BPM, 44.1 kHz mono, 4 bars = 8.0 s, the Ratio sweep 8 bars = 16.0 s), a step-grid PNG for each, and `index.html` listing every example with its audio, grid, ASCII grid, measured hits per bar and exact settings.
Each section is normalized with one gain (loudest example at -1 dBFS) so levels stay comparable within a comparison.
It ends by checking every WAV is 16-bit mono, non-silent, never at full scale and the right length.
Map positions are A (16,16), B (128,128), C (240,240); Density 128 on all three parts.

| Example | What it shows | Path |
|---|---|---|
| a | Collision methods (independent, sequential, single voice, cap 2, penalty 60) at Ratio 255, same K/S/H and the shipped row's hits per bar as target | penalty 60 from `engine.py`; the others compute percussion in `render.py` with thresholds searched at the rendered position (sequential also retrains its tables in memory) |
| b | 1 region vs 25 regions at Ratio 128 | two like-for-like rows computed in `render.py` with penalty 60 (1-region tables built in memory with the `train.py` pipeline), plus the shipped 25-region model from `engine.py` |
| c | Ratio 0 to 255 over 8 bars | `engine.py` |
| d | Chaos 0 vs 160 at Ratio 128 | `engine.py` |

The alternatives can't run in `engine.py`, which has only the shipped design, so they are not bit-identical to it; each is searched exhaustively over the integer threshold levels reachable at the rendered position, picking the combination whose total percussion hits per bar match the shipped row's total as closely as the method allows, with per-slot error as a tie-break (single voice falls short at position B, 16 vs 18; the target and result are listed in index.html), so the comparison is about pattern, not density.
Nothing the renderer builds is written to `src/` or `data/`.

## Four percussion outputs (offline, not shipped)

A retrain from three role slots to four outputs, each learned from its own instruments (design spec, "Four percussion outputs"): HAND HI, HAND LO, BELL, SHAKER.
Nothing here touches `src/`, the golden vectors or `tables.npz`; the C++ port waits for listening.

```
python tune4.py      $D/data                                  # penalty search, prints the metrics
python train.py      $D/data - $D/data/tables4.npz --model 4out
python render4.py                                             # $D/report-4out/
```

- `model.SLOT_SETS` holds both slot sets (`'3out'` shipped, `'4out'`); `model.load(dir, slots=...)` picks one.
- `engine.PercConfig` is a model's slots, calibration targets (`max_hits`) and integer penalties: `pair[j][s]` comes off slot s's level when an earlier slot j fired on the step, `ksh[s][p]` when K/S/H part p fired. `engine.THREE` is the shipped model (pair penalty 60, bit-identical to before); `engine.FOUR` the new one. `Engine(..., config=...)` runs either; jitter is 16 bytes per slot, slot-major.
- `calibrate.calibrate(levels, config)` solves the thresholds with the config's penalties in place.
- `perc_metrics.py`: hits per bar, same-step rate per pair, SHAKER's off-K/S/H and inside-hat shares, for corpus bars and for chaos-0 model bars (a vectorised copy of the engine, checked against it).
- `tune4.py`: integer coordinate descent over the six pair penalties and SHAKER-vs-S/H, recalibrating each candidate; the values are then copied into `engine.FOUR`.
- `render4.py`: old vs new at Ratio 128 and 255 at positions A, B, C, and the new model at Chaos 0 vs 160, with per-example step grids and metrics.

## Fills study (offline, nothing shipped)

```
python fills_corpus.py $D/data $D/corpus/gmd/groove $D/corpus/lmd/clean_midi   # fills.npz
python fills_stats.py  $D/data        # checks and statistics
python fills_model.py  $D/data        # compares generators on held-out songs
python fills_nodes.py  $D/data 50     # fill_nodes.npz
python fills_render.py $D             # $D/report-fills/index.html
```

- `fills_corpus.py` keeps bar order and finds fills in context: a bar that follows at least four bars of steady groove, matches it up to some sixteenth, then adds snare or tom hits, and is followed by a crash or the groove's return. 24,097 fills in 1,325,833 bars, 13,194 distinct, 4,258 songs. Its thresholds favour fills of two beats or more, and the crash share (78%) is inflated by the crash being one way to qualify.
- Check against Groove MIDI's hand-labelled fills: a classifier trained on those labels separates detected fills from the bar after each with AUC 0.68 (0.95 on held-out hand labels), so the detector agrees only partly with them. Some detected fills are section changes.
- Held-out bits per step: per-step table 3.42, the same per map region 3.36, chain 2.97, 50 whole-fill shapes 2.62. Thresholded per-step tables play almost no consecutive strokes (0.00-0.09 against 0.59 in real fills; 50 shapes 0.59), so the percussion model's method doesn't suit fills.
- The groove's map position says almost nothing about which shape comes (2.62 to 2.61).
- Shapes are averages of 69 or more fills from 47 or more songs each, never a corpus pattern.
- Sixteenths only: 10% of the fills have 32nds.

### Machine-style fills

```
python fills_machine.py $D            # $D/report-fills-machine/index.html
```

The learned shapes sound like a live drummer (user, 2026-12-15), as the corpora are. `fills_machine.py` uses no corpus: seven rules that edit the pattern already playing (repeat, rush, ratchet, roll, threes, swap, cut) and four that only add hits to it (double, gaps, echo, build). The user approved these 11 on 2026-12-15 and dropped a twelfth, kick out.
Checked and not used: the breaks in Bardet's drum machine pattern books (github.com/gvellut/dmp_midi) are tom and snare runs in the same live style; WaivOps' JSON lists each loop's sounds but no onsets.

The module plays these from `src/descartes/Fills.cpp`. `golden_fills.py $D > ../../tests/descartes/fills_golden.hpp` writes the hits its test checks against; run it again after changing a rule here.

In a busy groove, threes, echo, gaps, ratchet, roll and build got lost (user, 2026-12-15). `ROOMY` wraps them: when the groove plays over four hits a beat, the parts that aren't the fill's own drop out until at most one a beat is left. The approved noon examples don't reach that, so they're unchanged. `fills_busy.py $D` makes a before/after page.
