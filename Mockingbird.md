# Mockingbird

*The northern mockingbird copies the phrases of other birds and repeats each one several times before moving on.*

**Mockingbird** is a step recorder for [VCV Rack](https://vcvrack.com): record a stepped CV source, such as output from another sequencer or a random voltage generator, and it becomes editable. Sequences can be saved as files, so you can build a library of found sequences.

<img src="screenshots/Mockingbird.png" alt="Mockingbird module" height="500">

---

## Basic use

1. Patch a stepped CV source, such as a stepped random signal from a sample and hold module, to **IN**. 
2. Press **RECORD**, let the source play for as long as you want to capture, and press **RECORD** again. If the source repeated itself, Mockingbird keeps one cycle of the loop; otherwise it keeps everything, up to 256 steps.
3. Patch **OUT** to a VCO’s pitch input and **TRIGGER** out to an envelope. The sequence plays continuously.
4. You can adjust the sequence in various ways:
	* Use **DIRECTION** to change the playback order. 
	* To change a note, pick it with **SELECT**, then turn **EDIT** through the note’s current value and on to the new one. 
	* **SHIFT** moves the pattern left or right.
	* **LENGTH** shortens the sequence.
	* **STEP TRIG** turns the trigger on the selected step off or on.
5. Press **SAVE** to keep the sequence for future use.

---

## Clocking

**When a cable is patched to the TRIGGER input:** Mockingbird records and plays back one step for each trigger received. 

**When no cable is patched:** by default, Mockingbird automatically detects step changes to the input signal and records a step for each new value. Playback follows the recorded timing, scaled by TEMPO. To make recording follow the internal clock as well, change the "When Trigger unpatched" setting in the context menu to "Use internal clock" (see [**Settings**](#settings)).

---

## The display

The display shows the sequence as a row of columns, one per step, with a line of text above about how it's playing. Here it is with two Chicks attached.

<img src="screenshots/MockingbirdDisplay.png" alt="Mockingbird's display, with numbered callouts" width="815">

1. **How it's playing:** steps played out of the total (just the total when LENGTH plays them all), then the clock source, Edit mode and direction.
2. **Tempo:** the tempo the sequence is playing at, plus its swing if it has any.
3. **The selected step** and its value, as a note and cents (volts in Continuous mode). On MetaModule, this is on a line of its own.
4. **SELECT's mark** is a white line under the step SELECT has picked. Its column is white.
5. **Columns** rise or fall from 0 V. The scale adjusts to fit the sequence.
6. **Steps past LENGTH** are dimmed.
7. **Chick channels:** a step a Chick is editing takes that channel's color.
8. **Which Chick:** with more than one Chick, a run of steps edited by the same Chick gets a bracket with that Chick's number...
9. ...and any other Chick-edited step gets the number next to its column. Here, steps 1-8 are selected by the first Chick, and steps 9 and 10 are selected by Chick 2.
10. **The playhead** sits under the step that's playing. On the selected step, SELECT's mark breaks around it.
11. **Trigger dots** appear once you've used STEP TRIG: filled where the step sends a trigger, hollow where it doesn't.
12. **The sequence's name,** when it matches a saved file. Messages, such as SAVED, show here for a moment.

The display shows up to 64 steps at a time. In longer sequences, it shows the page that holds the selected step, and the bottom right corner says which steps those are.

While recording, the columns turn pink and show the incoming steps, and the bottom line reads REC. 

---

## Controls

### RECORD

- **IN:** the source, ±10 V. With no sequence, and while recording, OUT follows IN.
- **TRIGGER:** with a cable, records one step per trigger and clocks playback.
- **RECORD:** the button or a gate starts recording a new sequence, up to 256 steps, replacing the current one; press again to stop (see [**Settings**](#settings)).
- **SEQUENCE:**
    - **SAVE** (the center button)**:** saves the steps up to LENGTH, with their timing and trigger settings, to the current folder. Direction, TEMPO, and settings are not saved. If a file already holds the same steps, nothing is written.
    - **‹ ›:** load the previous or next file in the current folder.
    - **Red button:** Two presses delete the saved file that matches the current sequence. The sequence itself stays in the live sequencer. On MetaModule, which can't delete files, the file is emptied instead: it leaves the list but stays on the card until you delete it from a computer.

### PLAY

- **RESET:** the button or a trigger sets the sequencer back to step 1. With TRIGGER patched, resets wait for the next trigger.
- **DIRECTION** (the two-headed arrow)**:** steps through Forward (green), Ping-pong (yellow), Random (white) and Reverse (blue). 
- **STEP CV:** 0–5 V picks the step each clock plays, from step 1 to the last step LENGTH plays. With **STEP CV waits for clock** on (the default), clocks still set the timing, and each clock starts a step, even the same one again; turned off, a step starts whenever the CV moves to a new one, and clocks are ignored. While STEP CV is patched, DIRECTION, RESET and **One-shot on Reset** are ignored.
- **LENGTH:** plays only the first part of the sequence, from 1 step to all of them. 
- **SHIFT ‹ ›:** rotates the sequence one step left or right. Use it to set step 1 to the point where you hear the loop begin. By default it rotates only the steps LENGTH plays (see **Shift only notes up to Length**).
- **ADD:** duplicates the steps up to LENGTH, so the sequence becomes twice as long, then sets LENGTH to full. 
- **TEMPO:** 20–300 BPM, default 120. With **Use internal clock**, the clock rate (see **Steps per bar**). With **Detect steps automatically**, scales the recorded rhythm: a detected recording sets TEMPO to its own tempo, so it first plays at the recorded rate; if the recording has no steady beat, the display shows the speed instead (SPEED 100% is the recorded rate). No effect with TRIGGER patched: the display shows the tempo of the incoming triggers.

### EDIT

- **SELECT:** picks the step to edit, across the whole sequence. The display marks it with a white line under the plot, even when a Chick is editing that step. Right-click it to type a step number.
- **EDIT:** sets the selected step’s value, according to the Edit mode set in the context menu (see [**Settings**](#settings)). EDIT takes over a step only once it passes through the step’s current value, so a step never jumps to where the knob happens to be; after a new SELECT, a recording or any other change to the step, turn EDIT through the value again. Its tooltip shows the step's value in volts; right-click it to type a new value.
- **STEP TRIG:** turns the selected step's trigger off, or back on. A step with its trigger off sends no pulse from TRIGGER out, but OUT still changes to its value. After the first press, the display shows a dot under each step, filled where the trigger is on and hollow where it's off, until the next recording.

### OUT

- **TRIGGER:** outputs a trigger at each step, except steps whose trigger is off (see **STEP TRIG**). With no sequence, and while recording, it follows the TRIGGER input; while recording with nothing in TRIGGER, it fires once for each step recorded.
- **OUT:** the current step’s value.

---

## Chick

**Chick** is an expander that adds eight more edit cursors. Place up to eight Chicks directly to Mockingbird’s right, side by side, to connect.

<img src="screenshots/MockingbirdChick.png" alt="Chick module" height="500">

The buttons beside the title act on every channel's SELECT: the circular arrow resets them all to their defaults, and the down and up buttons move them all down or up 8 steps, wrapping around between 1 and 64.

Each of Chick's eight rows is one channel:

- **ON:** turns the channel's edit cursor on or off; lit in the channel's color.
- **Readout:** the step the channel's SELECT picks, in the channel's color; dimmed while the channel is off, the step is past the end of the sequence, or the Chick isn't connected. While Mockingbird plays that step, the readout lights up in the channel's color.
- **SELECT:** pick a step for editing. Each Chick's range starts 8 steps after the one before it: the first Chick picks steps 1 to 64, the second 9 to 72, and so on. By default, they pick 1-8, 9-16 and so on, so with enough Chicks you can ignore the SELECT knobs. Right-click to type a step number.
- **EDIT:** sets the channel’s step to wherever the knob points, using Mockingbird’s **Edit mode** and Chick's **Edit knob range**. Unlike Mockingbird’s EDIT, it doesn’t wait to pass through the step’s value: the knob moves by itself to show its step’s value whenever the step changes in any other way (a new SELECT, the 8 buttons, Mockingbird’s EDIT, a recording, SHIFT, Undo). With CV patched, the knob stays where you put it. When it changes its step, by the knob, CV or typing, Mockingbird's display shows that step and its value in the channel's color, until 2 seconds after the last change. On MetaModule the knob never moves by itself. As on Mockingbird, the tooltip shows the value in volts and you can type one in.
- **CV:** Edit CV, as on Mockingbird, scaled by the knob beside the jack (0–100%, default 100%).

Each channel has a color, and each channel’s selected step shows on Mockingbird’s display in that color. With more than one Chick, the display also shows which Chick edits each step: a run of four or more steps edited by the same Chick gets a bracket under the plot with the Chick's number, and any other step shows the Chick's number by its column.

Note that only one edit channel can control a step. If two or more cursors have the same step selected, the first one gets precedence: the first Chick, starting with channel 1 and moving down to channel 8, then the second Chick in the same order, and so on, then the EDIT knob on Mockingbird. Only the channel color for the channel that's actively editing the step is displayed on the step. 

Color-impaired users may wish to try **Color-blind mode** (see [**Settings**](#settings)).

Chick's context menu has one setting, **Edit knob range**: the span of its EDIT knobs in Continuous and Chromatic, **Follow Mockingbird** (Mockingbird's **Range**, the default) or ±0.5 V to ±10 V. ±0.5 V covers one octave.

---
<a id="settings"> </a>
## Settings

The context menu starts with actions on the sequence, then settings grouped by the panel section they affect.

- **Undo:** swaps back to the sequence before the last recording, rebuild or file load; select again to redo.
- **Save sequence as…:** file dialog.
- **Undo loop trim:** rebuilds the sequence from the whole recording. Edits since the recording are lost.
- **Rebuild without grid:** rebuilds the sequence as one step per detected change, without the inferred clock. Edits since the recording are lost.

**RECORD**

- **Record mode:** **Latch** (starts recording when the button is pressed or the CV input receives a trigger, stops with the next press or trigger; the default), **Press** (records while the button is held down, or while the CV input receives a high gate).
- **Detect loops:** trims a recording to one cycle when it repeats (default on).
- **Stop at loop:** stops recording when the first loop is found (default off).
- **Detect threshold:** the smallest jump recorded as a new step: 10 mV, 1/4, 1/2, 1 (default) or 2 semitones.
- **Slew tolerance:** how long a slewed input may take to settle: Short (2 ms, default), Medium (10 ms) or Long (40 ms).

**PLAY**

- **When Trigger unpatched:** **Detect steps automatically** (default) or **Use internal clock** (see [**Clocking**](#clocking)).
- **Steps per bar:** steps per bar of TEMPO with **Use internal clock**, and how the display turns triggers at TRIGGER into a tempo: 1, 2, 3, 4, 6, 8, 12 or 16 (default 16).
- **STEP CV waits for clock:** on by default. See **STEP CV**.
- **One-shot on Reset:** off by default. When on, RESET plays one pass through the sequence (the LENGTH steps once; in Ping-pong, there and back to step 1), then playback stops until the next RESET. With TRIGGER patched, the pass starts on the first trigger after RESET. Turning it on returns to step 1 and waits for RESET; turning it off restarts playback.
- **Shift only notes up to Length:** SHIFT rotates only the steps LENGTH plays, leaving the rest in place (default on). Off, it rotates the whole sequence.

**EDIT**

- **Edit mode:** **Continuous** (any value), **Chromatic** (semitones, default) or **Matching** (only values already in the sequence).
- **Range:** the span of the EDIT knob, and of the Edit knobs of any Chick set to **Follow Mockingbird**, in Continuous and Chromatic: ±5 V, ±10 V (default), 0–5 V or 0–10 V.
- **Lock steps once triggered:** OUT holds each step at the value it had when the step began, even while an EDIT knob or CV changes it (default off). The change takes effect the next time the step plays.

**OUT**

- **Quantize output:** moves OUT to the nearest note of a scale: Chromatic, the seven modes, Harmonic and Melodic minor, three pentatonics, Blues or Whole tone (default Off). A note exactly between two scale notes goes up. The sequence keeps its own values, so the display doesn't change.
- **Quantizer root:** the scale's root note, C to B (default C).
- **Idle output:** what OUT holds after a one-shot pass: **0 V** (default), **Last value**, or **First value**.

**DISPLAY**

- **Rescale display on note changes:** on (default), the display’s scale follows the sequence’s values, changing only when an edit leaves it or the values shrink well inside it. Off, the scale is fixed to the Range setting.
- **Color-blind mode:** labels the edited columns on the display: E for the step selected on Mockingbird, the channel number for a step selected by a Chick. A Chick number by a column is then underlined, to tell it from the channel number. Applies to every Mockingbird and is saved between patches (default off).
