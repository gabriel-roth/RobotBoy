# Descartes

**Descartes** is a drum sequencer for [VCV Rack](https://vcvrack.com) and the [4ms MetaModule](https://4mscompany.com/metamodule), based on Mutable Instruments Grids. Like Grids, it plays kick, snare and hat patterns from a two-dimensional map of rhythms. It adds triggers for four percussion parts that play around the kick, snare and hat, and drum fills made from the pattern that’s playing. An expander, [Comte](#comte), displays the pattern and freezes or mutes individual parts.

For an explanation of where the rhythms come from, see [**How Descartes makes its patterns**](Descartes-patterns.md).

Descartes should work well as a source of rhythms for drum and percussion modules, but it’s available whenever you need eight interlocking, fluid trigger streams in a patch. 

<img src="screenshots/Descartes.png" alt="Descartes module" height="500">

---

## Things to know

- With RATIO at 0, Descartes behaves like Grids.
- CHAOS adds extra kick, snare, and hat; VARY changes which hits the hand drums, bell, and shaker play.
- When you find something you like, FREEZE it.
- You don’t have to use all the outputs, or to use them for the drums they’re named after.
- BELL is good for offbeat accents. Shaker can be an alternate hat part.

## Controls

Every knob has a CV input that is added to the knob; 10 V spans the knob’s range, except at TEMPO.

### Transport

- **CLOCK:** an external clock, at 4 pulses per quarter note by default (see [**Settings**](#settings)). With no cable, Descartes runs on its own clock.
- **TEMPO:** the internal clock’s tempo, 20–240 BPM; default is 120. The CV input is 1 V/octave and can take the tempo down to 5 BPM or up to 480. With a clock patched, TEMPO is set by the clock. If you unpatch it, Descartes carries on at the same tempo.
- **SWING:** delays every second sixteenth note.
- **RUN:** starts and stops playback. With a cable patched, Descartes runs while the gate is high, and the button has no effect.
- **RESET:** returns to the start of the bar. With a clock patched, the first step plays on the next clock pulse.
- **FREEZE:** locks the current pattern, ignoring the pattern and density controls and randomization until you unfreeze. By default, unfreezing waits for the next bar, and the input freezes while a gate is high (see [**Settings**](#settings)).

### Pattern

- **X** and **Y:** the position on the pattern map, which determines the kick, snare and hat patterns.
- **CHAOS:** adds random kick, snare and hat hits and accents.
- **RATIO:** the balance between drums (kick, snare, hat) and percussion (high and low hand drums, bell, shaker). At 0%, Descartes behaves like Grids.
- **INTERPLAY:** how much the percussion parts avoid landing on the same step as the drums and each other. At 0%, they don’t avoid each other, so they frequently play together on the beat. Higher values move percussion hits away from the drums, particularly the kick and snare, and spread the percussion parts apart.
- **VARY:** varies the percussion at random each bar.

### Density

- **KICK**, **SNARE**, **HAT:** how many hits each part plays. At 0%, the part is silent.
- **HAND**, **BELL**, **SHAKER:** the same for the percussion parts. HAND sets both the high and low hand. These have no effect when RATIO is at 0%.

### Fills

A fill replaces the last one to four beats of a bar. It can be triggered with FILL or set to trigger periodically with EVERY. Parts with their density at 0% stay silent in fills.

- **FILL:** the button or a trigger plays a fill at the end of the current bar, or of the next bar if it’s too late for this one. Pressing the button again cancels a waiting fill.
- **EVERY:** plays a fill automatically every 2, 4, 8, 16 or 32 bars. Off by default.
- **LENGTH:** 1 to 4 beats; default is 2.
- **TYPE:** the kind of fill, or Random (default), which picks a different one each time. To leave types out of Random, check them under **Random fill skips** in the options menu.

### Outputs

Outputs are 10 V triggers by default, or gates (see [**Settings**](#settings)).

- **KICK**, **SNARE**, **HAT**, **HAND HI**, **HAND LO**, **BELL**, **SHAKER:** one output per part.
- **ACC:** accents for the kick, snare and hat, each beside its part.
- **BAR:** the first step of each bar.
- **FILL:** a gate that stays high while a fill plays.

---
<a id="euclidean"> </a>
## Euclidean mode

Euclidean mode duplicates a hidden mode from Grids. Set it in the options menu. In this mode, each part plays evenly spaced hits in its own loop, and loops of different lengths drift against each other.

- **X**, **Y** and **CHAOS** set the length of the kick, snare and hat loops, from 1 to 32 sixteenth notes.
- The percussion parts play in the gaps of another part: HAND LO and BELL follow the kick’s loop, HAND HI the snare’s, and SHAKER the hat’s.
- The density knobs set how many hits each loop has.
- **VARY** moves some percussion hits to a neighboring free step each bar.
- **ACC** outputs fire on the first step of each loop.

---
<a id="settings"> </a>
## Settings

In the options menu:

- **Clock resolution:** **4 PPQN** (default), **8 PPQN** or **24 PPQN**, for the CLOCK input.
- **Outputs:** **Triggers** (default) or **Gates**.
- **Wait for bar to unfreeze:** on by default. When off, unfreezing takes effect at once. Applies to Comte’s FREEZE buttons as well.
- **FREEZE input takes:** **Gate** (default) freezes while the gate is high; with **Trigger**, each rising edge acts like a press of the button.
- **Random fill skips:** fill types that Random never picks; none are checked by default. You can still choose a checked type with TYPE. If all are checked, Random picks from all of them.
- **Euclidean mode:** see [**Euclidean mode**](#euclidean).

---
<a id="comte"> </a>
## Comte

**Comte** is an expander for Descartes that shows the current bar and freezes or mutes individual parts.

<img src="screenshots/Comte.png" alt="Comte module" height="500">

### Setup

- **VCV Rack:** place Comte directly beside Descartes, on either side. Between two, it shows the one on its left.
- **MetaModule** (firmware 2.4 or later): add Comte to the patch, then attach it from Descartes’s **Expanders…** menu.

### Display

<img src="screenshots/ComteDisplay.png" alt="Comte’s display, with numbered callouts" width="667">

1. **Parts:** one row for each.
2. **Accented hits** are brighter.
3. **The playhead** shows which step is playing.
4. **Grid lines** mark the sixteenth notes, with brighter lines on the beats.
5. **A fill** has a lighter background, and appears before it plays.
6. **The fill’s name.** **FROZEN** and **EUCLID** also appear here when Descartes is frozen or in Euclidean mode.
7. **A frozen part’s** name is outlined.
8. **A muted part** is dimmed.

### FREEZE

Each row has a FREEZE button and input, which freeze that part while the others keep following the controls. A frozen part plays on through fills. If you freeze it during a fill, it repeats its part of the fill every bar.

### MUTE

Each row has a MUTE button and input, which silence that part’s outputs at once. The pattern keeps running, so the part comes back in place, and the other parts play as if it were still there.

### Settings

- **FREEZE inputs take:** **Gate** (default) or **Trigger**.
- **MUTE inputs take:** **Trigger** (default), where each trigger acts like a press of the button, or **Gate**, which mutes while the gate is high.
- **Keep played steps:** off by default. When on, the steps already played in this bar show what actually played, instead of changing as you turn knobs.
- **Color scheme:** the same seven schemes as [Lucarne](Lucarne.md#color-schemes). In VCV, **Make default** uses the current scheme for every new Comte.

<hr>

<em>Descartes is based on the source code of [Mutable Instruments Grids](https://github.com/pichenettes/eurorack/tree/master/grids), designed and written by Émilie Gillet and released under the GNU GPL, version 3 or later. Its percussion is based on statistics from the [Groove MIDI Dataset](https://magenta.tensorflow.org/datasets/groove) (Google LLC) and the [Lakh MIDI Dataset](https://colinraffel.com/projects/lmd/) (Colin Raffel), both CC BY 4.0.</em>
