# Descartes

*René Descartes found a way to describe any position on a flat surface with a pair of numbers.*

**Descartes** is a drum sequencer for [VCV Rack](https://vcvrack.com) and the [4ms MetaModule](https://4mscompany.com/metamodule), based on Mutable Instruments Grids. Like Grids, it plays kick, snare and hat patterns from a two-dimensional map of rhythms. It adds four percussion parts that play around the kick, snare and hat, and drum fills made from the pattern that’s playing. An expander, [Comte](#comte), displays the pattern and freezes individual parts.

For a plain-language explanation of where the rhythms come from, see [**How Descartes makes its patterns**](Descartes-patterns.md).

---

## Controls

Every knob has a CV input that is added to the knob; 10 V spans the knob’s range, except at TEMPO.

### Transport

- **CLOCK:** an external clock, at 4 pulses per quarter note by default (see [**Settings**](#settings)). With no cable, Descartes runs on its own clock.
- **TEMPO:** the internal clock’s tempo, 20–240 BPM; default is 120. The CV input is 1 V/octave and can take the tempo down to 5 BPM or up to 480. With a clock patched, TEMPO is set by the clock, so if you unpatch it, Descartes carries on at the same tempo.
- **SWING:** delays every second sixteenth note. It works on the internal clock and an external one.
- **RUN:** starts and stops playback. With a cable patched, Descartes runs while the gate is high, and the button has no effect.
- **RESET:** returns to the start of the bar and restarts the bar count for EVERY. With a clock patched, the first step plays on the next clock pulse.
- **FREEZE:** repeats the current bar, ignoring changes to the pattern and density controls until you unfreeze. The button is lit while frozen. By default, unfreezing waits for the next bar, and the button blinks until then. The input freezes while a gate is high; it can take triggers instead (see [**Settings**](#settings)).

### Pattern

- **X** and **Y:** the position on the map, which sets the kick, snare and hat patterns. Nearby positions play similar patterns.
- **CHAOS:** adds random kick, snare and hat hits and accents, different each bar.
- **RATIO:** the balance between drums and percussion; default is 50%. At 0%, there is no percussion and the kick, snare and hat play as they would on Grids. Turning it up thins out the kick, snare and hat and adds percussion.
- **INTERPLAY:** how much the percussion parts avoid landing on the same step as the drums and each other; default is 100%, at noon. At 0%, they ignore each other. Turning it up moves percussion hits away from the drums, the kick and snare most of all, and spreads the percussion parts apart. Some hits still coincide at 200%. The amount of percussion stays about the same.
- **VARY:** varies the percussion at random each bar. VARY never changes the kick, snare and hat; CHAOS adds hits only to those, but the percussion often shifts in response.

### Density

- **KICK**, **SNARE**, **HAT:** how many hits each part plays. At 0%, the part is silent.
- **HAND**, **BELL**, **SHAKER:** the same for the percussion parts. HAND sets both the high and low hand. These have no effect when RATIO is at 0%.

### Fills

A fill replaces the end of a bar. Parts with their density at 0% stay silent in fills.

- **FILL:** the button or a trigger plays a fill at the end of the current bar, or of the next bar if it’s too late for this one. The button blinks while a fill is waiting and is lit while it plays. Pressing the button again cancels a waiting fill.
- **EVERY:** plays a fill automatically every 2, 4, 8, 16 or 32 bars, or Off (default).
- **LENGTH:** 1 to 4 beats; default is 2.
- **TYPE:** the kind of fill, or Random (default), which picks a different one each time. To leave types out of Random, check them under **Random fill skips** in the options menu.

The display below TYPE shows the name of the fill that’s playing or next, dimmed when none is coming. While you turn EVERY, LENGTH or TYPE, it shows that setting.

| Type | What it plays |
|---|---|
| **Cut** | Silence, then two snare hits |
| **Swap** | The hat and shaker rhythm on snare and hands, and the kick rhythm on the bell |
| **Threes** | Snare and kick in groups of three sixteenths |
| **Repeat** | The first eighth note of the fill, looped |
| **Rush** | The opening of the bar, in shorter and shorter loops |
| **Echo** | Repeats of the snare, hands and bell, three and six sixteenths later |
| **Gaps** | The hands, on every sixteenth the kick and snare leave empty |
| **Ratchet** | Snare and hat hits repeated two, three, then four times per sixteenth |
| **Roll** | A snare roll that doubles in speed at the end, with no kick |
| **Double** | The pattern at double speed, on top of the pattern itself |
| **Build** | Sixteenths on the hat, joined by the low hand, the snare and the kick |

### Outputs

Outputs are 10 V triggers by default, or gates (see [**Settings**](#settings)).

- **KICK**, **SNARE**, **HAT**, **HAND HI**, **HAND LO**, **BELL**, **SHAKER:** one output per part.
- **ACC:** accents for the kick, snare and hat, each beside its part.
- **BAR:** the first step of each bar.
- **FILL:** a gate that stays high while a fill plays.

---
<a id="euclidean"> </a>
## Euclidean mode

In Euclidean mode, set in the options menu, each part plays evenly spaced hits in its own loop, and loops of different lengths drift against each other.

- **X**, **Y** and **CHAOS** set the length of the kick, snare and hat loops, from 1 to 32 sixteenth notes.
- The density knobs set how many hits each loop has.
- **ACC** outputs fire on the first step of each loop.
- The percussion parts play in the gaps of another part: HAND LO and BELL follow the kick’s loop, HAND HI the snare’s, and SHAKER the hat’s. At 0% INTERPLAY they can also land on that part’s hits; above 100%, they also drop hits that land on any kick, snare or hat.
- **VARY** moves some percussion hits to a neighboring free step each bar.

---
<a id="settings"> </a>
## Settings

In the options menu:

- **Clock resolution:** **4 PPQN** (default), **8 PPQN** or **24 PPQN**, for the CLOCK input. At 4 PPQN, the map’s few thirty-second notes don’t play.
- **Outputs:** **Triggers** (default) or **Gates**.
- **Wait for bar to unfreeze:** on by default. When off, unfreezing takes effect at once. Applies to Comte’s FREEZE buttons as well.
- **FREEZE input takes:** **Gate** (default) freezes while the gate is high; with **Trigger**, each trigger acts like a press of the button.
- **Random fill skips:** fill types that Random never picks; none are checked by default. You can still choose a checked type with TYPE. If all are checked, Random picks from all of them.
- **Euclidean mode:** off by default (see [**Euclidean mode**](#euclidean)).

---
<a id="comte"> </a>
## Comte

*The philosopher Auguste Comte held that knowledge comes from what can be observed.*

**Comte** is an expander for Descartes that shows the current bar and freezes individual parts.

### Setup

- **VCV Rack:** place Comte directly beside Descartes, on either side. Between two, it shows the one on its left.
- **MetaModule** (firmware 2.4 or later): add Comte to the patch, then attach it from Descartes’s **Expanders…** menu. Tap the display to see it full screen.

### Display

Each part has a row, and each column is a thirty-second note. The display shows the bar as it will play with the controls where they are now. Accented hits are brighter, and a vertical highlight marks the step that’s playing. An upcoming fill appears in place on a lighter background, with its name at the top. **FROZEN** and **EUCLID** appear at the top when those are on, and a frozen part’s name is outlined.

### FREEZE

Each row has a FREEZE button and input, which freeze that part while the others keep following the controls. A frozen part plays on through fills. If you freeze it during a fill, it repeats its part of the fill every bar.

### Settings

- **FREEZE inputs take:** **Gate** (default) or **Trigger**.
- **Keep played steps:** off by default. When on, the steps already played in this bar show what actually played, instead of changing as you turn knobs.
- **Color scheme:** the same seven schemes as [Lucarne](Lucarne.md#color-schemes). In VCV, **Make default** uses the current scheme for every new Comte.

<hr>

<em>Descartes is based on the source code of [Mutable Instruments Grids](https://github.com/pichenettes/eurorack/tree/master/grids), designed and written by Émilie Gillet and released under the GNU GPL, version 3 or later. Its percussion is based on statistics from the [Groove MIDI Dataset](https://magenta.tensorflow.org/datasets/groove) (Google LLC) and the [Lakh MIDI Dataset](https://colinraffel.com/projects/lmd/) (Colin Raffel), both CC BY 4.0.</em>
