# Mockingbird

*The northern mockingbird copies the phrases of other birds and repeats each one several times before moving on.*

**Mockingbird** is a step recorder for [VCV Rack](https://vcvrack.com) and 4ms MetaModule: record a stepped CV source, such as output from another sequencer or a random voltage generator, and it becomes editable and saveable. Capture something you like, tweak something that’s not quite working, and build a library of found sequences.

**Chick** is an expander that gives you knob or CV control of each step of your sequence. **Cuckoo** is an expander that generates random sequences and gives more control of the output quantizer.

<img src="screenshots/Mockingbird.png" alt="Mockingbird module" height="500">

---

## Basic use

1. Patch a stepped CV source, such as a stepped random signal from a sample and hold module, to **IN**. 
2. Press **RECORD**, let the source play for a while, and press **RECORD** again. If the source repeated itself, Mockingbird keeps one cycle of the loop; otherwise it keeps everything, up to 256 steps.
3. Patch **OUT** to a VCO’s pitch input and **TRIG** to an envelope. The sequence plays continuously.
4. You can adjust the sequence in various ways:
	* Use **DIRECTION** to change the playback order. 
	* To change a note, pick it with **SELECT**, then turn **EDIT**. 
	* **SHIFT** moves the pattern left or right.
	* **LENGTH** shortens the sequence.
	* **SET TRIG** turns the trigger on the selected step off or on.
5. If you don’t like what you’ve got, record something else. When you’ve got something you like, press **SAVE**. 

---
<a id="clocking"> </a>
## Clocking

**When a cable is patched to the CLOCK input:** Mockingbird records and plays back one step for each trigger received. 

**When no cable is patched:** by default, Mockingbird automatically detects step changes and records a step for each new value. Playback follows the recorded timing, scaled by TEMPO. To make recording follow the internal clock, change the "When Clock unpatched" setting in the context menu to "Use internal clock" (see [**Settings**](#settings)).

---
<a id="the-display"> </a>
## The display

The display shows the sequence as a row of columns, one per step. Here’s how it might look with two Chicks attached.

<img src="screenshots/MockingbirdDisplay.png" alt="Mockingbird's display, with numbered callouts" width="815">

1. **How it's playing:** 24 steps played out of a total of 32, then the clock source (Detect), Edit mode (Chromatic), and direction (Forward).
2. **Tempo:** the tempo the sequence is playing at (118 BPM), plus its swing.
3. **The selected step** (21) and its value, as a note and cents (volts in Continuous mode).
4. **The SELECT indicator:** a white line under the step SELECT has picked. The selected step’s column is white.
5. **Columns** rise or fall from 0 V. The scale adjusts to fit the sequence.
6. **Steps past LENGTH** are dimmed.
7. **Chick channels:** a step selected by a Chick channel takes that channel's color.
8. **Which Chick:** with more than one Chick connected, a run of steps selected by the same Chick gets a bracket with that Chick's number...
9. ... and any other step selected by a Chick gets the number next to its column. Here, steps 1-8 are selected by the first Chick, and steps 9 and 10 are selected by Chick 2.
10. **The playhead** shows which step is playing. 
11. **Trigger dots** appear once you've used SET TRIG, or loaded a sequence with a trigger off: filled where the step sends a trigger, empty where it doesn't.
12. **The sequence's name,** when it matches a saved file.

The display shows up to 64 steps at a time. In longer sequences, it shows the page that holds the selected step, and the bottom right corner says which steps those are.

While recording, the columns turn pink and show the incoming steps, and the bottom line reads REC. 

---

## Controls

### RECORD

- **IN:** the source, ±10 V. With no sequence, and while recording, OUT follows IN.
- **CLOCK:** records one step per trigger and clocks playback.
- **RECORD:** the button or a gate starts recording a new sequence, up to 256 steps, replacing the current one; press again to stop (see [**Settings**](#settings)).
- **SEQUENCE:**
    - **SAVE** (the tray arrow)**:** saves the steps up to LENGTH, with their timing and triggers, to the current folder. Direction, TEMPO, and settings are not saved. (If a file already holds the same steps, nothing is written.)
    - **‹ ›:** load the previous or next file in the current folder; it plays from step 1. With **Sequence change waits for clock** on (the default), the change happens on the next clock.
    - **Jack** (between ‹ and ›)**:** a trigger loads the next file, and a negative trigger loads the previous file. (To generate a negative trigger, run your trigger source through an inverter.)
    - **Red button** (the cross)**:** two presses delete the saved file that matches the current sequence. The sequence itself stays in the live sequencer. (On MetaModule, which can't delete files, the file is emptied instead: it leaves the list but stays on the card until you delete it from a computer.)

### PLAY

- **RESET:** the button or a trigger sets the sequencer back to step 1. With CLOCK patched, resets wait for the next trigger.
- **DIRECTION** (the two-headed arrow)**:** steps through Forward (green), Ping-pong (yellow), Random (white) and Reverse (blue). 
- **STEP CV:** 0-5 V picks the step each clock plays, from step 1 to the last step LENGTH plays. With **STEP CV waits for clock** on (the default), clocks still set the timing, and each clock starts a step, even the same one again; turned off, a step starts whenever the CV moves to a new one, and clocks are ignored. While STEP CV is patched, DIRECTION, RESET and **One-shot on Reset** are ignored.
- **LENGTH:** plays only the first part of the sequence, from one step to all of them. 
- **SHIFT ‹ ›:** rotates the sequence one step left or right. Use it to set step 1 to the point where you hear the loop begin. By default it rotates only the steps before the LENGTH cutoff (see **Shift only notes up to Length**).
- **ADD:** duplicates the steps up to LENGTH and discards the steps after. 
- **TEMPO:** 20-300 BPM, default 120. With **Use internal clock**, the clock rate (see **Steps per bar**). With **Detect steps automatically**, scales the recorded rhythm: a detected recording sets TEMPO to its own tempo, so it first plays at the recorded rate; if the recording has no steady beat, the display shows the speed instead (SPEED 100% is the recorded rate). With CLOCK patched, TEMPO is set by the incoming triggers, so if they stop or you unpatch CLOCK, playback continues at the same tempo.

### EDIT

- **SELECT:** picks the step to edit with EDIT. The display marks it with a white line under the plot.
- **EDIT:** sets the selected step’s value, according to the Edit mode set in the context menu (see [**Settings**](#settings)). In VCV, EDIT takes over a step only once it passes through the step’s current value, so a step never jumps to where the knob happens to be; after a new SELECT, a recording or any other change to the step, turn EDIT through the value again. On MetaModule, any turn sets the step to where the knob points. EDIT works on the selected step even when a Chick channel has it too (see [**Chick**](#chick)).
- **SET TRIG:** turns the selected step's trigger off, or back on. A step with its trigger off sends no pulse from TRIG, but OUT still changes to its value. After the first press, the display shows a dot under each step, filled where the trigger is on and empty where it's off, until the next recording.

### OUT

- **CLOCK:** a copy of the CLOCK input. With nothing patched there, a trigger on each tick of the internal clock, set by TEMPO and **Steps per bar**, including with **Detect steps automatically**.
- **TRIG:** a trigger at each step, except steps whose trigger is off (see **SET TRIG**). With no sequence, and while recording, it follows the CLOCK input; while recording with nothing in CLOCK, it fires once for each step recorded.
- **EOC:** a trigger at the end of each pass through the sequence. Doesn’t fire on RESET or while STEP CV is patched.
- **OUT:** the current step’s value.

---
<a id="chick"> </a>
## Chick

**Chick** is an expander that adds eight more edit cursors. Mockingbird can have up to eight, on its right.

- **VCV Rack:** place them directly to Mockingbird’s right, side by side.
- **MetaModule** (firmware 2.4 or later): attach the first Chick on the right in Mockingbird’s **Expanders** menu, the second on the right in the first Chick’s own **Expanders** menu, and so on.

<img src="screenshots/MockingbirdChick.png" alt="Chick module" height="500">

The buttons beside the title act on every channel's SELECT:

- **Circular arrow:** resets every SELECT to its default.
- **Down and up:** move every SELECT down or up 8 steps, wrapping around between 1 and 64.

Each of Chick's eight rows is one channel:

- **ON:** turns the channel's edit cursor on or off.
- **Readout:** the selected step.
- **SELECT:** pick a step for editing. Each Chick's range starts 8 steps after the one before it: the first Chick picks steps 1 to 64, the second 9 to 72, and so on. By default, they pick 1-8, 9-16 and so on, so with enough Chicks you can ignore the SELECT knobs and edit every step.
- **EDIT:** sets the channel’s step to wherever the knob points, using Mockingbird’s **Edit mode** and Chick's **Edit knob/CV range**. With CV patched, the CV is added to the knob’s position.
- **CV:** Edit CV, as on Mockingbird, scaled by the trimpot beside the jack (0-100%, default 100%).

Each channel has a color, and each channel’s selected step shows on Mockingbird’s display in that color. With more than one Chick, the display also shows which Chick edits each step (see [**The display**](#the-display)).

Only one Chick channel can edit a step. If two or more channels have the same step selected, the first one gets precedence: the first Chick, from channel 1 to channel 8, then the second Chick in the same order, and so on. Mockingbird’s EDIT always edits the selected step, even when a Chick channel has it too: the last knob turned sets the value. The step shows the color of the Chick channel that’s editing it.

Color-impaired users may wish to try **Color-blind mode** (see [**Settings**](#settings)), which adds the Chick channel number, or “E” for Mockingbird’s EDIT knob, next to the selected step’s column.

Chick's context menu has one setting, **Edit knob/CV range**: the span of its EDIT knobs and their CV in Continuous and Chromatic, **Follow Mockingbird** (Mockingbird's **Edit knob/CV range**, the default) or ±0.5 V to ±10 V. ±0.5 V covers one octave.

---
<a id="cuckoo"> </a>
## Cuckoo

**Cuckoo** is an expander that writes random values into Mockingbird's sequence and sets its output quantizer. Place it directly to Mockingbird's left or right, or anywhere among the Chicks on its right, to connect. On MetaModule, attach it from the **Expanders** menu of Mockingbird or of a Chick.

<img src="screenshots/Cuckoo.png" alt="Cuckoo module" height="500">

When Cuckoo connects to a sequence of fewer than 16 steps, Mockingbird adds steps to make 16 and sets LENGTH so the playing sequence doesn't change.

- **RANDOM:** the button or a trigger picks a new set of notes and gives every step a random one of them. Step timing, step triggers and LENGTH stay as they are. Ignored while Mockingbird is recording.
- **RANGE:** the span of the random values, from 0 to 6 octaves (default one octave), up to C8 at most.
- **BASE:** the lowest random value, from C1 to C5 (-3 V to +1 V, default C3).
- **NOTES:** how many different notes RANDOM uses, from one to every note of the scale inside RANGE (the default).
- **BIAS:** makes low notes (left) or high notes (right) likelier. In the middle, the default, all are equally likely.
- **CV** (beside RANGE, NOTES, BASE and BIAS)**:** added to the knob; 0-10 V covers the whole travel of RANGE, NOTES and BASE, and ±5 V the whole travel of BIAS.
- **Display:** a bar for each note RANDOM uses, taller where it's likelier, and a dash for each note left out. The top line counts them, and the bottom line shows the ends of the range. Turning a knob shows its effect right away, but the sequence doesn't change until the next RANDOM.
- **SCALE:** sets Mockingbird's quantizer scale. CV is added to the knob; 0-10 V steps through the whole list.
- **ROOT:** sets Mockingbird's quantizer root. CV is added to the knob at 1 V/octave (1/12 V per semitone).

The random values follow Mockingbird's **Edit mode**: any voltage in Continuous, semitones in Chromatic, and values already in the sequence in Matching. With NOTES or BIAS away from its default, they're also notes of the scale, unless SCALE is Off or Edit mode is Matching. Matching ignores NOTES: to shuffle the same notes again, switch to Matching and press RANDOM.

Cuckoo's context menu has two settings:

- **Limit to pitch range** (on by default) keeps RANGE and BASE to values that suit 1 V/octave pitch, in semitone steps. Turned off, RANGE goes up to the whole of Mockingbird's **Voltage range** setting, and BASE runs from the bottom of it up to one RANGE below its top.
- **Spread notes across range** (on by default) picks NOTES's notes from equal parts of the range, so even a few cover all of it. Turned off, they can fall anywhere, sometimes close together.

While Cuckoo is connected, Mockingbird's **Quantize output** and **Quantizer root** menu items are disabled. When Cuckoo is disconnected, Mockingbird keeps the quantizer settings set by Cuckoo.

---
<a id="settings"> </a>
## Settings

- **Undo:** swaps back to the sequence before the last recording, rebuild or file load; select again to redo.
- **Save sequence as…:** file dialog.
- **Rename sequence…:** renames the current sequence and, optionally, moves the file to a different folder.
- **Duplicate sequence:** saves a second copy of the sequence, which becomes the active sequence.
- **Undo loop trim:** rebuilds the sequence from the whole recording. Edits since the recording are lost.
- **Rebuild without grid:** rebuilds the sequence as one step per detected change, without the inferred clock. Edits since the recording are lost.

**RECORD**

- **Record mode:** **Latch** (starts recording when the button is pressed or the CV input receives a trigger, stops with the next press or trigger; the default), **Press** (records while the button is held down, or while the CV input receives a high gate).
- **Detect loops:** trims a recording to one cycle when it repeats (default on).
- **Stop at loop:** stops recording when the first loop is found (default off).
- **Detect threshold:** the smallest jump recorded as a new step: 10 mV, 1/4, 1/2, 1 (default) or 2 semitones.
- **Slew tolerance:** how long a slewed input may take to settle: Short (2 ms, default), Medium (10 ms) or Long (40 ms).

**PLAY**

- **When Clock unpatched:** **Detect steps automatically** (default) or **Use internal clock** (see [**Clocking**](#clocking)).
- **Steps per bar:** steps per bar of TEMPO with **Use internal clock**, and how the display turns triggers at CLOCK into a tempo: 1, 2, 3, 4, 6, 8, 12 or 16 (default 16).
- **STEP CV waits for clock:** on by default. See **STEP CV**.
- **Sequence change waits for clock:** on by default. See **‹ ›**.
- **One-shot on Reset:** off by default. When on, RESET plays one pass through the sequence (the LENGTH steps once; in Ping-pong, there and back to step 1), then playback stops until the next RESET. With CLOCK patched, the pass starts on the first trigger after RESET. Turning it on returns to step 1 and waits for RESET; turning it off restarts playback.
- **Shift only notes up to Length:** SHIFT rotates only the steps LENGTH plays, leaving the rest in place (default on). Off, it rotates the whole sequence.

**EDIT**

- **Edit mode:** **Continuous** (any value), **Chromatic** (semitones, default) or **Matching** (only values already in the sequence).
- **Voltage range:** the span of the EDIT knob, and of the Edit knobs of any Chick set to **Follow Mockingbird**, in Continuous and Chromatic: ±5 V, ±10 V (default), 0-5 V or 0-10 V.
- **Edit knob/CV range:** narrows that span, for the knob and its CV, to a window centred between the sequence's lowest and highest steps: 1 V to 5 V (default 2 V), or **None** for the whole Voltage range. When the steps span more than the window, it runs from the lowest to the highest. It stays inside Voltage range, and doesn't move while a knob is being turned.
- **Lock steps once triggered:** OUT holds each step at the value it had when the step began, even while an EDIT knob or CV changes it (default off). The change takes effect the next time the step plays.

**OUT**

- **Quantize output:** moves OUT to the nearest note of a scale: Chromatic, the seven modes, Harmonic and Melodic minor, three pentatonics, Blues or Whole tone (default Off). A note exactly between two scale notes goes up. The sequence keeps its own values, so the display doesn't change.
- **Quantizer root:** the scale's root note, C to B (default C).

  While a Cuckoo is connected, its SCALE and ROOT set these two (see [**Cuckoo**](#cuckoo)).
- **Idle output:** what OUT holds after a one-shot pass: **0 V** (default), **Last value**, or **First value**.

**DISPLAY**

- **Rescale display on note changes:** on (default), the display’s scale follows the sequence’s values, changing only when an edit leaves it or the values shrink well inside it. Off, the scale is fixed to the Voltage range setting.
- **Color-blind mode:** labels the edited columns on the display: E for the step selected on Mockingbird, the channel number for a step selected by a Chick. A Chick number by a column is then underlined, to tell it from the channel number. Applies to every Mockingbird and is saved between patches (default off).
