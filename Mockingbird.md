# Mockingbird

*The northern mockingbird copies the phrases of other birds and repeats each one several times before moving on.*

**Mockingbird** is a step recorder for [VCV Rack](https://vcvrack.com): record a stepped CV source, such as another sequencer, and it becomes an editable step sequencer. It finds the steps, the source's clock and swing, and the loop, so a random pattern you like can be kept, corrected, rotated to start where you hear it begin, and played back on a clock or with the rhythm it was recorded with. Sequences are saved in the patch and can be saved as files.

Mockingbird is a sibling of Robot Boy’s complex modulators: [Skylark](Skylark.md), [Weaver](Weaver.md) and [Lyrebird](Lyrebird.md).

<img src="screenshots/Mockingbird.png" alt="Mockingbird module" height="500">

---

## Clocking

One rule sets how a sequence is recorded and how it plays:

| | Records | Plays |
|---|---|---|
| TRIGGER in patched | one step per trigger | one step per trigger |
| Unpatched, **Detect steps automatically** (default) | a step each time the input jumps and settles; then the clock, swing and loop are worked out | each step’s recorded duration, scaled by TEMPO |
| Unpatched, **Use internal clock** | the input’s value at each TEMPO tick | one step per TEMPO tick |

The choice between the last two is in the context menu (see [**Settings**](#settings)).

---

## Controls

### RECORD

- **IN:** the source, ±10 V. With no sequence, and while recording, OUT follows IN.
- **TRIGGER:** with a cable, records one step per trigger and clocks playback.
- **RECORD:** the button or a gate starts recording a new sequence, replacing the current one; press again to stop. A new recording sets LENGTH to full. When recording stops, the display reports what was found (`LOOP 16`, `NO CLOCK FOUND`, `NOT STEPPED`, `FULL`). Up to 256 steps.
- **SEQUENCE:**
    - **SAVE** (the center button)**:** saves the steps LENGTH plays, with their timing, to the current folder as `Sequence NNN.json`. Direction, TEMPO and settings are not saved. If a file already holds the same steps, nothing is written.
    - **‹ ›:** load the previous or next file in the current folder. A loaded sequence plays whole (LENGTH goes to full).
    - **Red button:** deletes the saved file that matches the current sequence. Press twice within 3 s. The sequence itself stays.

### PLAY

- **RESET:** the button or a trigger goes back to step 1. With TRIGGER patched, at the next trigger.
- **DIRECTION:** each press steps through Forward (green), Ping-pong (yellow), Random (white) and Reverse (blue). CV adds one mode per 2.5 V.
- **LENGTH:** plays only the first steps of the sequence, from 1 step to all of them. Default is all. CV adds to the knob: 10 V spans the sequence.
- **DOUBLE:** repeats the steps LENGTH plays, so the sequence is twice as long, then sets LENGTH to full. If the result would be over 256 steps, the display flashes `SEQUENCE TOO LONG`.
- **SHIFT ‹ ›:** rotates the sequence one step, so step 1 can be moved to where you hear the loop begin.
- **TEMPO:** 20–300 BPM, default 120. With **Use internal clock**, the clock rate (see **Steps per bar**). With **Detect steps automatically**, scales the recorded rhythm: a detected recording sets TEMPO to its own tempo, so it first plays at the recorded rate. No effect with TRIGGER patched.

### EDIT

- **SELECT:** picks the step to edit, across the whole sequence. CV adds to the knob: 10 V spans the sequence.
- **EDIT:** sets the selected step’s value. The knob’s travel spans the **Range** in Continuous and Chromatic, and the matching set from lowest to highest in Matching. EDIT takes over a step only once it passes through the step’s current value, so a step never jumps to where the knob happens to be; after a new SELECT, a recording or any other change to the step, turn EDIT through the value again. A voltage typed into the knob’s menu sets the step directly. CV adds to the knob: 10 V spans the travel.

### OUT

- **TRIGGER:** a trigger at each step.
- **OUT:** the current step’s value.

---

## Display

Steps are drawn as columns: pink while recording, blue in playback, with the steps beyond LENGTH dimmed, the selected step white and a marker under the playing step. The header shows the step count, clock source, edit mode and direction, and in Detect the tempo and swing. The selected step’s value is shown in volts (Continuous) or as a note name and cents. In Matching, the matching set is drawn as faint lines. The name of a saved file matching the sequence is shown at bottom left.

---

## Mockingbird Chick

**Mockingbird Chick** is an expander that adds eight more edit cursors. Place it directly to Mockingbird’s right; a second Chick goes to the first one’s right. A third is ignored. Its buttons light up when it is attached.

Each of its eight rows is one channel:

- **ON:** takes the channel in or out. Lit in the channel’s color while on.
- **SELECT:** the step the channel edits. Defaults to steps 1–8 on the first Chick and 9–16 on the second, so with an 8- or 16-step sequence SELECT can be left alone. A channel whose step is past the end of the sequence does nothing.
- **EDIT:** edits the channel’s step as Mockingbird’s own EDIT does, using Mockingbird’s **Edit mode**.
- **CV:** Edit CV, as on Mockingbird.

Each channel’s step shows on Mockingbird’s display in the channel’s color: the whole column with one Chick, the top half for the first Chick and the bottom half for the second with two. A Chick edit shows its step and value in the readout for two seconds. If two cursors are on the same step, only the later one edits it: Mockingbird’s own first, then the first Chick’s rows 1–8, then the second Chick’s.

---

## Files

The current folder is `RobotBoy/Mockingbird` in the Rack user folder, or the folder of the last **Save sequence as…**. Files added outside Rack appear the next time ‹ or › is pressed.

Undo (Ctrl+Z) covers recordings, edits, shifts, DOUBLE and loading a file, and restores LENGTH with them.

---
<a id="settings"> </a>
## Settings

- **Range:** the span of EDIT’s travel in Continuous and Chromatic: ±5 V (default), ±10 V, 0–5 V or 0–10 V.
- **Steps per bar:** steps per bar of TEMPO with **Use internal clock**: 1, 2, 3, 4, 6, 8, 12 or 16 (default 16).
- **Detect threshold:** the smallest jump recorded as a new step: 10 mV, 1/4, 1/2, 1 (default) or 2 semitones.
- **Slew tolerance:** how long a slewed input may take to settle: Short (2 ms, default), Medium (10 ms) or Long (40 ms).
- **When Trigger unpatched:** **Detect steps automatically** (default) or **Use internal clock** (see [**Clocking**](#clocking)).
- **Record buttons:** **Latch** (default) or **Press** (records only while held).
- **Detect loops:** trims a recording to one cycle when it repeats (default on). Applies to the next recording.
- **Stop at loop:** stops recording when the first loop is found (default off).
- **Edit mode:** **Continuous** (any value), **Chromatic** (semitones, default) or **Matching** (only values already in the sequence, plus values set in the other modes).
- **Color-blind mode:** labels the edited columns on the display: E for EDIT’s step, the channel number for a Chick’s (underlined for the second Chick). Applies to every Mockingbird and is kept between patches (default off).
- **Rescale display on note changes:** on (default), the display’s scale follows the sequence’s values, changing only when an edit leaves it or the values shrink well inside it. Off, the scale is fixed to the Range.
- **Undo loop trim:** rebuilds the sequence from the whole recording. Edits since the recording are lost.
- **Rebuild without grid:** rebuilds the sequence as one step per detected change, without the inferred clock. Edits since the recording are lost.
- **Undo:** swaps back to the sequence before the last recording, rebuild or file load; select again to redo.
- **Save sequence as…:** file dialog.
