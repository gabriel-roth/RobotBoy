# Loooop

**Loooop** is a stereo, RAM-based looper for [VCV Rack](https://vcvrack.com) and the [4ms MetaModule](https://4mscompany.com/metamodule). You feed it audio, capture a loop, and then play that loop back with **four independent playheads,** each with its own speed, position, window size, level, jitter, and stereo pan. One recorded phrase becomes four loops at four different speeds and lengths, layered into a single stereo mix. It's inspired by [Cutlasses Gloop](https://www.cutlasses.co.uk/product/gloop/).

<img src="screenshots/Loooop.png" alt="Loooop module" height="500">

A smaller single-playhead version, **Löp**, is described [at the end](#löp) of this document, along with three expanders: **[Frames](#frames)**, which saves and recalls the playhead knobs, **[Tape](#tape)**, a tape machine's transport and sound, and **[Reels](#reels)**, which plays WAV files and saves recordings.

---

## Quick start

1. **Patch some audio** into the **In L / In R** jacks at the bottom left. (Patch just one for mono — it feeds both sides.)
2. **Click Record**. The light turns on and Loooop starts capturing.
3. **Click Record again** to stop. The loop is now frozen and immediately starts playing back through all four heads. Monitor the output from **Mix L / Mix R** (bottom right).
4. Adjust the *Size* knobs, then experiment with *Position* and *Speed.*

> Loops can be up to **60 seconds** long. If you keep recording past that, Loooop stops on its own.

---

## The display

The strip across the top shows the recorded audio as a waveform. While recording, the captured audio is stretched across the full width, compressing as it grows. Once you have a loop, you'll see up to four colored **playhead markers** sweeping across it, along with a shaded band showing each head's *window* (the slice of the loop that head plays). It's the easiest way to see what Position, Size, and Speed are doing.

---

## The four playheads

All four heads read from the **same recorded loop**, but each has its own controls. At a given time, you might hear:

- Head 1 playing the whole loop forward at normal speed,
- Head 2 playing a short slice near the end, sped up,
- Head 3 running a chunk of the loop backward,
- Head 4 wandering randomly around the middle.

All four are summed into the **Mix** output, and each head also has its own outputs for independent processing.

### Per-head knobs

* **Size**: *How much* of the loop this head plays, from a tiny grain up to the whole thing. Small Size + moving Position = scrubbing/granular textures.
* **Position**: *Where* in the loop the head plays — the center of its window. Sweep it to scrub through the recording.
* **Speed**: Playback rate. `1` = normal, `2` = double speed / up an octave, `0` = frozen. Turn it **below zero to play backward**. Turning near `1` or `−1` snaps to exactly that value.
* **Jitter**: Random positioning: turn it up and the head jumps to a different spot each time it repeats.
* **Pan**: Where this head sits in the stereo **Mix**. It only affects the Mix outputs; the head's own **Out L / R** jacks are unchanged.
* **Level**: This head's volume in the mix outputs. (Defaults are set so all four heads at once add up to unity gain.)

> **Note that Position and Jitter need room to move.** At the **default Size (fully clockwise = the whole loop)**, a head's window already fills the entire recording, so there is nowhere for it to slide — **both knobs will seem to do nothing until you turn Size down.** (To jump the *playhead* around inside a full-size window instead, use the **Jump** input — see below.)

---

## Recording controls

The bottom row holds the global controls, left to right:

- **Record** — Starts and stops recording. The first press records a fresh loop; once a loop exists, pressing Record again **overdubs**, with the **Overdub** button deciding what happens to the audio already there. The red light shows when Loooop is recording.
- **Overdub** — A five-way button that selects one of the overdub modes:
    - **Layer** (blue, the default) — sound-on-sound: each overdub pass turns the existing material down slightly (about 1 dB per pass), so older layers gradually sink underneath newer ones.
    - **Decay** (orange) — like Layer, but older layers also lose a little high end on every pass, for tape-style degradation.
    - **Add** (green) — new audio sums with what's there at full level, forever, so it eventually clips and distorts.
    - **Replace** (red) — new audio **overwrites** the loop as the record head passes. Use this to punch in a new phrase over an old one.
    - **Lock** (flashing magenta) — overdubbing off. The Record button does nothing while a loop exists; the loop is untouchable until you **Clear** it or switch modes.
- **Clear** — Erases the loop. Initializing the module keeps the loop, resets the controls, and sends every playhead back to the start.
- **Reset** — Triggers all four playheads at once, just like a trigger at every head's **Trig** input: looping heads restart, and one-shot heads play once.
- **Grid** — Off (the default), 4, 8, 16, 32, or 64. When set, the loop is divided into that many equal segments, shown as vertical bars on the display, and every head's window snaps to them: **Size** becomes a whole number of segments and **Position** (including CV and **Jitter** offsets) lands on segment boundaries. Record a drum loop, set Grid to 16, and heads slice it cleanly on the beat.
- **Dry/Wet** — Sets the blend between incoming audio (dry) and loop playback (wet) at the Mix output. Fully clockwise = loop only. While recording the very first pass (before any loop exists), Wet monitors the incoming audio too, so Mix always lets you hear what's being recorded, regardless of this knob's position.

---

## Jacks and CV

Nearly every knob has an associated **CV input.** Positive or negative CV is added to the knob setting.

**Global jacks (bottom row):**

- **In L / In R** — audio in. Patch one for mono; it feeds both channels.
- **Record trigger** / **Clear trigger** — a trigger here does the same as clicking the Record / Clear buttons.
- **Reset trigger** — a trigger here does the same as clicking the Reset button.
- **Mix L / Mix R** — the combined stereo output of all heads plus the dry/wet blend.

**Per-head jacks:**

- **Speed / Position / Size / Level / Jitter / Pan CV** — modulate that head's knob. (Pan is bipolar: about −5V pushes hard left, +5V hard right, centered at 0V.)
- **Out L / Out R** — that head's isolated stereo output.
- **Trig** — retriggers the head (see below).
- **Jump** — a control voltage that snaps the playhead to a spot within its window (0V = start of window, 10V = end). Great for stutter and glitch driven by an LFO or sequencer. (Jump follows the *voltage*, not trigger edges: a bare trigger just drops the head back at the window start when the pulse falls, so hold the voltage between steps and amplify to the full 0–10V range.)

### Trigger jacks and one-shot mode

By default, a trigger at a head's **Trig** input restarts that head at the beginning of its window (for a head running at a reverse speed, that's the window's *end* — the start in playback order) — use it to sync heads to a clock.

Checking a playhead under **One-shot on trigger** in the context menu changes that: the head stays silent until triggered, then plays **through its window exactly once and stops**, ending with a short fade so it doesn't click. While it waits for a trigger, its lane on the display **dims** — so if a playhead ever seems dead, it's probably in one-shot mode.

---

## Context menu

Open the context menu on the panel in VCV Rack, or open Options on MetaModule:

- **When recording ends** — sets what happens when a recording pass closes. **Plays back** (the default) freezes the loop and starts playback. **Keeps overdubbing** freezes the loop length at that moment and rolls straight on into an overdub pass, so a single clock, trigger stream, or gate can capture a loop and keep layering it without a second command. (In **Lock** overdub mode, overdubbing is off, so it always just stops.)
- **Record jack** — Trigger (the default) or Gate. In **Trigger** mode, the **Record trigger** input works exactly like a second press of the Record button: a rising edge on the jack, or a press of the button, starts or closes a recording pass, following **When recording ends** above; jack and button fire independently, so either still works while the other is held. In **Gate** mode the jack drives recording directly: a pass opens on the rising edge and closes on the falling edge, with a rise during an open pass ignored. Combined with **Keeps overdubbing**, that gives a gate stream a three-step lifecycle — the first pulse records the loop and rolls into overdubbing when it falls, the second pulse's fall stops the overdub and leaves the loop playing, and every pulse after that is a plain overdub punch-in/punch-out. The Record button is always a simple press-to-toggle in either mode. (Gate thresholds differ by host: VCV registers high around 2 V and low around 0.1 V; MetaModule registers high above 1 V, with no separate falling threshold.)
- **Exclude from Grid** — lets a given playhead move freely even while **Grid** is on. Good for one drifting, texture-making playhead over an otherwise beat-sliced loop.
- **One-shot on trigger** — check a playhead to put it in one-shot mode (see above).
- **Speed CV = V/Oct** — makes a playhead's Speed CV input track **1 Volt per octave**, so you can play the loop chromatically from a keyboard or sequencer (speed then ranges much wider, up to ±16×).
- **Crossfade** — When on (the default), Loooop applies a tiny (\~5 ms) fade at each loop's wrap-around point to hide clicks, and gives **one-shot** passes a matching fade-out at the end instead of a hard stop. Turn it off for the raw, seam-exact repeat (useful for rhythmic clicks or very short grains).

---

## Patch ideas

- **Instant harmonizer:** record a sustained note, then set the four heads to different Speeds (e.g. 1, 1.5, 2, and −1) for chords and shimmer.
- **Granular cloud:** shrink every head's **Size** right down, crank **Jitter**, and slowly sweep **Position**.
- **Stutter machine:** patch an LFO or sequencer into a head's **Jump** input.
- **Random slicer:** clock a sample-and-hold on a random source and feed the stepped CV into **Jump** — each new voltage flings the playhead to a fresh spot in the window.
- **Wide moving field:** spread the four heads across the stereo image with their **Pan** knobs, or patch slow, phase-offset LFOs into the Pan CVs so they drift around each other.
- **Rhythmic re-slicer:** record a drum loop and set each head to **One-shot** with a small window. Trigger them from a sequencer to rearrange the beat, and turn on **Grid** so every slice lands exactly on a division.
- **Self-loading sampler:** patch the 4ms Basic WAV Player's audio outs into **In L / In R** and its **Play Gate** output into **Record trigger**, then set **Record jack** to **Gate** in the context menu. Play the file once and it records itself straight into the buffer, perfectly trimmed — the gate opens recording when playback starts and closes it when the file ends, leaving four heads ready to loooop it.
- **Separate processing:** take each head's own **Out L/R** into different reverbs, filters, or panners instead of using the combined Mix. Turn **Level** all the way CCW to remove a playhead from the Mix.

---

## Löp

**Löp** is Loooop with a **single playhead** instead of four. It works like one head of Loooop, minus the mixing controls — with only one head there are no Pan or Level knobs and no Exclude-from-Grid option.

Its **Speed** knob controls playback rate (`1` = normal, below zero = backward); turning near `1` or `−1` snaps to exactly that value, just like Loooop's playheads.

<img src="screenshots/Lop.png" alt="Löp module" height="500">

---

## Using several expanders

A looper can have one each of Frames, Tape, and Reels, on either side and in any order.

- **VCV Rack:** place them side by side, touching the looper or each other.
- **MetaModule:** a module's **Expanders** menu has one place on its left and one on its right, and every expander has that menu too. To use all three on one side, attach the first on the looper's right, the second on the first one's right, and the third on the second one's right. Or go left all the way.

---

## Frames

**Frames** is an expander for Loooop and Löp that saves the playhead knobs as **keyframes** and recalls them from buttons, triggers, or CV. In VCV Rack, place it beside the looper, on either side. On MetaModule, add it from the looper's **Expanders** menu.

<img src="screenshots/Frames.png" alt="Frames module" height="500">

A keyframe holds every playhead's Size, Position, Speed, Jitter, Pan, and Level (on Löp, the first four). Recalling one moves the knobs and restarts the playheads that are playing. CVs still add to the knobs. There's room for 64 keyframes, which are saved with the patch, and they still work after you record a new loop. Loooop and Löp each have their own: move Frames from one to the other and it shows only the keyframes made there. The others are kept, and come back when you move it back.

- **SAVE** — adds a keyframe with the current settings after the last one.
- **RESET** — goes back to the current keyframe as stored.
- **DELETE** — removes the current keyframe and recalls the next.
- **FIRST**, **<**, **>** — recall the first, previous or next keyframe. **<** and **>** wrap around.
- **SELECT** — recalls a keyframe by number. The knob's full turn covers the keyframes you've saved. Its **CV** adds to the knob, and 10 V covers all the keyframes.
- **GLIDE** — the time the knobs take to reach the new keyframe, up to 10 seconds. Its **CV** adds to the knob, and 10 V covers its whole range. The playheads restart as the glide begins. A knob you turn during a glide stays where you put it.

Every button except DELETE also has a trigger jack.

The display shows each playhead's window as a bar pointing the way it plays, in a stronger color the faster it goes. On Loooop, the bar's height shows Level, and a playhead at 0 has no bar. The bars follow the knobs, so they move during a glide. An outline marks where the keyframe has a bar if that's somewhere else: where the glide is going, or what you've changed since. Below are the keyframe's number and how many there are. A dot after them means the knobs have moved away from the keyframe.

In the options menu, **Recall** picks which knobs a keyframe moves, **Restart playheads** can be turned off to let them carry on from where they are, and **Delete all keyframes** clears the list. On MetaModule, a recalled knob won't match the physical knob mapped to it until you turn that knob.

---

## Tape

**Tape** is an expander for Loooop and Löp that makes the loop behave like a tape machine: it starts and stops with inertia, changes speed and direction, wobbles, saturates, and wears out. In VCV Rack, place it beside the looper, on either side. On MetaModule, add it from the looper's **Expanders** menu. A looper can have one each of Frames, Tape, and Reels, on either side and in any order. See [Using several expanders](#using-several-expanders).

<img src="screenshots/Tape.png" alt="Tape module" height="500">

The tape speed multiplies the **Speed** of every playhead, so four playheads at different speeds keep their relationship as the tape slows down or reverses. The playheads fade out as the tape stops. Recording isn't affected.

- **SPEED** — sets the tape speed, from double speed in reverse (-2x) to double speed forward (2x). A speed chosen while paused takes effect when you press PLAY. Its **CV** turns the knob, one semitone per speed from 0 V. It acts when the voltage changes, so you can still use the knob. The options menu has other voltage ranges.
- **SCRUB** — pulls the tape by hand, forward to the right and backward to the left, faster the faster you turn it. The whole knob covers 2 seconds of tape. Only its movement counts, not where it points. Once you stop turning, the tape goes back to what it was doing. 5 V at its jack pulls the tape as far as a full turn of the knob. Pause the tape to have the CV alone move it.
- **PLAY** — plays and pauses. Its jack takes a trigger, or, from the options menu, a gate that plays while it's high and pauses while it's low. While a gate is patched, the button does nothing. The button is lit while the tape plays, and stays dark if there's no looper beside Tape.
- **REVERSE** — changes direction at once, without inertia, and turns the SPEED knob to match.
- **WOW** — varies the speed by up to 10%. 5 V at its jack adds a full turn of the knob, for up to 20%.
- **DRIVE** — tape saturation and compression, at about the same loudness all the way up. 5 V at its jack adds a full turn of the knob.
- **WEAR** — ages the tape. The highs get duller and the lows fuller, and the sound grows less steady. Hiss joins in from about a third of the way up, and dropouts from about 60%. 5 V at its jack adds a full turn of the knob.
- **INERTIA** — the time the tape takes to reach a new speed, 0.1 to 2 seconds. 5 V at its jack adds 2 seconds.

DRIVE and WEAR color the loop in the looper's mix. They don't affect the dry signal, the recording, or Loooop's separate playhead outputs. With both at 0 the sound is untouched. WEAR follows the tape speed: slow tape is duller, and fast tape brighter.

The options menu sets the **Wow rate** and turns **Tape hiss** on or off. **Superfast** adds -4x and 4x to the ends of the SPEED knob. On MetaModule the knob always has those positions, but they run at 2x until you turn Superfast on.

---

## Reels

**Reels** is an expander for Loooop and Löp that loads WAV files into eight slots, switches between them, and saves your recordings to files. In VCV Rack, place it beside the looper, on either side. On MetaModule, add it from the looper's **Expanders** menu. A looper can have one each of Frames, Tape, and Reels, on either side and in any order. See [Using several expanders](#using-several-expanders).

<img src="screenshots/Reels.png" alt="Reels module" height="500">

The display lists the slots under **TAKE**, the looper's own recording. The looper plays whichever row is highlighted. A row that's only outlined is about to play. All the looper's controls work on a slot as they do on a recording.

- **TAKE** — goes back to the looper's own recording.
- **<**, **>** — go to the slots on either side that have a file loaded, around the ends. They skip TAKE.
- **SELECT** — chooses a slot. Its **CV** adds one slot per semitone from 0 V. It acts when the control moves, so you can still use the buttons.
- **SAVE** — writes the recording to a new WAV file. The file takes the first empty slot, the looper carries on from there, and TAKE is empty again. If there's no empty slot, the file is only saved to disk. During a recording, it saves when the recording ends.
- **LOAD** — chooses a WAV file for the first empty slot. It doesn't change what's playing.
- **CLEAR** — empties the current slot and moves to the next loaded one. It doesn't delete the file.
- **RAND** — jumps to another loaded slot at random.

TAKE, <, >, SAVE, and RAND have trigger inputs.

**In VCV Rack** you can also click a row to play it, click an empty row to load a file, and drop files on the display.

### Recording with Reels

Recording never changes a slot or its file. **Record** on an empty TAKE makes a new loop there. While a slot plays, **Record** copies it to TAKE and overdubs the copy, which replaces the recording that was there. **TAKE** shows UNSAVED while it holds a recording that isn't in a file. The looper's **Clear** erases TAKE and goes there.

A slot longer than the looper's 60 seconds plays in full, but can't be overdubbed.

**In VCV Rack**, the recording in TAKE is kept in the patch when you save the patch or quit, and it's back when you open it again. This makes the patch file bigger, by up to about 23 MB for a full 60 seconds at 48 kHz. On MetaModule, use **SAVE** to keep a recording.

### Files

Reels plays WAV files of 8 to 64 bits at any sample rate, in mono or stereo. It uses the first two channels of files with more. It keeps them in memory as 16-bit audio at the engine's sample rate, and saves recordings as 32-bit stereo.

All the slots together hold 60 minutes of stereo at 48 kHz in VCV Rack, and 8 minutes on MetaModule. Mono files take half the room. A file that doesn't fit shows NO ROOM, and loads when there's room for it.

Recordings are saved as `Loop 001.wav` and so on, in `RobotBoy/Reels` in the Rack user folder, or on the MetaModule's SD card (or USB drive, if there's no card).

A patch stores where the slots' files are, not their audio. If a file has moved, Reels looks for one with the same name in `RobotBoy/Reels` and, on MetaModule, beside the patch.

### Options menu

- **When switching** — **Restart now** (the default) starts the new slot from the playheads' start positions. **Keep position** carries on from the same time in the new slot. **Wait for loop end** switches when playhead 1 finishes its pass.
- **Slot 1** to **Slot 8** — play, load, reload, or clear a slot. Reload also looks again for a file that wasn't found.
- **Load folder** — fills the empty slots with a folder's WAV files, in alphabetical order.
- **Clear all slots** — empties them. The files stay.
