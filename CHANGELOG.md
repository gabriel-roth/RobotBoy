# Changelog

What's new in Robot Boy, newest first. For how anything works, see the module manuals linked from the [README](README.md).

## Unreleased

- New for Mockingbird: a CLOCK output, which copies the CLOCK input or, with nothing patched, sends the internal clock.
- Mockingbird's TRIGGER input is now labeled CLOCK, its TRIGGER output TRIG, and its STEP TRIG button SET TRIG.
- Fixed an issue where loading a Mockingbird sequence with some step triggers off didn't show the trigger dots.
- New module: Frames, an expander for Loooop and Löp that saves and recalls keyframes of the playhead knobs.
- New module: Tape, an expander for Loooop and Löp that starts, stops, slows, and reverses the loop like a tape machine, with tape saturation and wear.
- New module: Reels, an expander for Loooop and Löp that loads WAV files, switches between them, and saves recordings. In VCV Rack, it also keeps the looper's recording with the patch.
- New for Loooop: a RESET button and trigger input, which trigger all four playheads at once.
- Initializing Loooop or Löp no longer erases the recording, and sends the playheads back to its start.
- Fixed an issue where bypassing Loooop or Löp sent a mono input to only one output.
- Fixed an issue where Skylark's DRIFT, Weaver's random waves, and both modules' random trimpots did the same thing on every reset with One-shot on Reset on.
- Fixed an issue where bypassing Skylark, Weaver, Lyrebird, Tune, Mockingbird, Chick, or Cuckoo in VCV Rack didn't dim the display.
- On MetaModule, the settings for Loooop and Löp are now in the options menu instead of the list of controls.
- New features for Cuckoo: a NOTES control that limits how many different notes a random sequence uses, a BIAS control that favors low or high notes, and a display that shows both.
- Cuckoo is wider, and shows scale names in full.

## [2.7.3] — 2026-12-26

VCV Rack only.

- On Linux and Windows, fixed an issue where Vespid's highs were too quiet.

## [2.7.2] — 2026-12-22

- New option for Mockingbird: limit the EDIT knob and CV to a range around the sequence's notes.
- Mockingbird's Range option is now called Voltage range, and Chick's Edit knob range is now Edit knob/CV range.
- Fixed an issue where a voltage already on a Mockingbird or Cuckoo jack when a patch opened could change the sequence.
- Fixed an issue where a sequence waiting for the clock wasn't saved with the patch.
- Fixed an issue where opening a patch could add steps to Mockingbird's sequence when Cuckoo was attached, or change a step.

## [2.7.1] — 2026-12-21

MetaModule only.

- Fixed an issue where MetaModule could crash when Mockingbird, Lyrebird or Weaver was removed while reading its files.

## [2.7.0] — 2026-12-17

On MetaModule, firmware 2.4.2 or later is recommended.

- New module: Descartes, a drum sequencer based on Mutable Instruments Grids, with added percussion and fills.
- New module: Comte, an expander that shows Descartes's pattern and freezes or mutes individual parts.
- New module: Cuckoo, an expander for Mockingbird that generates random sequences and allows quantizer control.
- New features for Mockingbird: a SEQUENCE input that steps to the next or previous saved sequence, and an EOC trigger output.
- Mockingbird can wait for the next clock before changing sequences, and does by default.
- Loading a sequence in Mockingbird restarts playback at step 1.
- Mockingbird's options menu can rename and duplicate sequences.
- With TRIGGER patched, Mockingbird's TEMPO follows the incoming triggers, so playback carries on at their tempo if they stop.
- If you've edited a saved sequence in Mockingbird, Previous now goes back to the saved version first.
- Robot Boy is now licensed under the GNU GPL, version 3 or later.

## [2.6.0] — 2026-12-06

On MetaModule, firmware 2.4.2 or later is recommended.

- New modules: Mockingbird, a step recorder that turns a stepped CV source into an editable sequence, and Chick, an expander for Mockingbird that adds knob and CV control for multiple steps.
- All three filters have received major sonic improvements, clearer panel layouts, and more characterful default settings. (The inferior old sounds are preserved in classic modes so existing patches sound the same.)
- MF-20 has a new Total knob that moves both cutoffs together and a new Drive CV input.
- Onbetap has a new Amp drive control after the filter, and a new Mode CV input.
- Skylark and Weaver have a One-shot on Reset option.

## [2.5.1] — 2026-11-19

- Fixed an issue where Vespid could blow up when its cutoff was modulated hard.
- Fixed an issue where Vespid, MF-20, Loooop and Löp could output voltages beyond Eurorack levels.

## [2.5.0] — 2026-11-14

On MetaModule, firmware 2.4.2 or later is recommended.

- New module: Skylark, a tempo-synced modulator that loops and bends structured gestures.
- New module: Weaver, a tempo-synced modulator that combines three simple operators into one shape.
- New module: Lyrebird, a gesture and CV recorder.
- New module: Tune, a tuner and scope.

## [2.4.1] — 2026-10-23

VCV only. MetaModule users can stay on 2.4.0.

- Fixed an issue where Rack could crash on quit after the module browser had been opened.

## [2.4.0] — 2026-10-21

On VCV, this release also includes everything from 2.3.0.

### Lucarne color schemes

Lucarne now comes in seven color schemes. Pick one from the options menu and it's saved with your patch.

Lucarne saves different color schemes for Particules and Retours. On VCV you can set the current scheme as the default.

### Also

- Lucarne with Particules: grains now vanish the moment they stop sounding instead of fading out slowly, which is more accurate and easier to read.
- Lucarne with Retours: assorted display improvements.
- Lucarne on MetaModule: colors look brighter and more vivid.
- Particules and Retours use less CPU when Reverb is at 0.

## [2.3.0] — 2026-10-15 (MetaModule)

This release is for MetaModule only while we wait for the VCV library release. VCV will get these features in 2.4.0.

- Particules and Retours use much less CPU in the Cold digital and Scorched cassette Quality settings on MetaModule. On VCV they're also faster in every Quality setting when Rack isn't running at 48 kHz.
- Changing Quality, or plugging or unplugging an audio input, no longer causes a CPU spike that could make MetaModule drop audio.
- Ondes's anti-aliasing uses less CPU.
- Particules and Retours now list their controls in panel order on MetaModule (firmware 2.4 or later).

### Lucarne

- Lucarne works on either side of Particules or Retours now.
- Less zooming in and out with Retours.
- Fixed an issue where echo markers would switch colors with Retours when clocked.
- Revised the Retours panel key.
- Bypassing Lucarne turns it all the way off.
- The "Add from the Expanders menu" message now fits on the display on MetaModule.

## [2.2.1] — 2026-10-18

Corrected the tags in the VCV Library listing, so Loooop and Löp are filed under `Recording` and Ondes under `Oscillator`.

## [2.2.0] — 2026-10-14

### Beads source code

*Particules, Retours, and Ondes now run the authentic Beads code!*

When these modules were designed, that code was closed-source, so the modules reconstructed Beads's functionality using original code.

In October 2026, Beads creator Émilie Gillet released the [source code](https://github.com/pichenettes/eurorack/tree/master/beads). Our modules should now sound and respond exactly as Beads does.

Your patches still load, but anything made with 2.1 or earlier will sound and play differently. If you need the old sound, [Robot Boy 2.2.0 Classic](https://github.com/gabriel-roth/RobotBoy/releases/tag/classic-2.2.0) has a **Classic mode** switch that preserves the old engines.

### New features:
- **Particules** gets Beads's **Seed** button: press once to play grains only while it's held; hold it for four seconds to go back.
- **Particules** and **Retours** each now have a designated **Gate** output — you no longer have to give up an audio channel if you want a trigger for each grain or repeat.
- **Retours** gets Beads's **Filter** and **Reverb** controls, each with its own CV input.

### New module: Lucarne

**Lucarne** is a display expander that shows what's going on inside Particules and Retours. Put it next to Particules to see the buffer and every grain as it plays. Put it next to Retours to watch your audio scroll by, with a flashing marker for each echo. On MetaModule, add it from the module's Expanders menu (firmware 2.4 or later).

### Also

- **Ondes** has a new **Anti-aliasing** option. It's off by default, so out of the box Ondes sounds just like Beads.
- Undo and redo now work for context-menu changes in every module.
- Particules has a Quality setting in its context menu, like Retours.
- The tooltips are clearer, and the small knobs under the main controls are now called attenurandomizers, as in the manuals.

## [2.1.0] — 2026-10-03

- On MetaModule, Loooop's long parameter list is now grouped by playhead (firmware 2.4 or later).

## [2.0.0] — 2026-09-01

First public release.
