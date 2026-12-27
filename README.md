# Robot Boy

**Robot Boy** is a plugin for [VCV Rack](https://vcvrack.com) and the [4ms MetaModule](https://4mscompany.com/metamodule). It contains:

* [Mutable Instruments Beads](#beads), split into three modules plus a visualizer.
* A [drum sequencer](#descartes) based on Mutable Instruments Grids, with added percussion and fills and a visualizer.
* A [step recorder](#mockingbird) that turns stepped CV into an editable sequence.
* A [stereo looper](#loopers) with four independent playheads, and its smaller sibling.
* Three [complex modulators](#modulators).
* Three characterful [filter emulations](#filters).
* And a [tuner](#tune).

---
<a id="beads"></a>
## Beads, in three modules and a visualizer

<img src="screenshots/Particules.png" alt="Particules module" height="300"> <img src="screenshots/Retours.png" alt="Retours module" height="300"> <img src="screenshots/Ondes.png" alt="Ondes module" height="300"> <img src="screenshots/Lucarne.png" alt="Lucarne module" height="300">

These modules split the Mutable Instruments Beads [source code](https://github.com/pichenettes/eurorack/tree/master/beads) into three parts and add a display expander.

- **[Particules](Particules.md):** Beads’s granular texture processor.
- **[Retours](Retours.md):** Beads’s hidden delay mode. 
- **[Ondes](Ondes.md):** Beads’s secret wavetable oscillator. 
- **[Lucarne](Lucarne.md):** A visualizer for Particules and Retours.

<a id="descartes"></a>
## Descartes & Comte

<img src="screenshots/Descartes.png" alt="Descartes module" height="300"> <img src="screenshots/Comte.png" alt="Comte module" height="300">

- **[Descartes](Descartes.md):** A drum sequencer based on Mutable Instruments Grids, with four added percussion parts and drum fills.
- **[Comte](Descartes.md#comte):** An expander for Descartes that displays the pattern and freezes or mutes individual parts.

<a id="mockingbird"></a>
## Mockingbird, Cuckoo, and Chick

<img src="screenshots/Mockingbird.png" alt="Mockingbird module" height="300"> <img src="screenshots/Cuckoo.png" alt="Cuckoo module" height="300"> <img src="screenshots/MockingbirdChick.png" alt="Chick module" height="300">

- **[Mockingbird](Mockingbird.md):** A step recorder: records stepped CV and plays it back as an editable step sequencer.
- **[Cuckoo](Mockingbird.md#cuckoo):** An expander for Mockingbird that generates random sequences and sets the quantizer.
- **[Chick](Mockingbird.md#chick):** An expander for Mockingbird with eight more edit cursors.

<a id="loopers"></a>
## Loooop + Löp

<img src="screenshots/Loooop.png" alt="Loooop module" height="300"> <img src="screenshots/Lop.png" alt="Löp module" height="300"> <img src="screenshots/Tape.png" alt="Tape module" height="300"> <img src="screenshots/Reels.png" alt="Reels module" height="300"> <img src="screenshots/Frames.png" alt="Frames module" height="300">

Capture a loop and play it back with four independent playheads, each with its own speed, position, length, and jitter. Löp is the single-playhead version. They have three expanders: **Tape** turns them into tape emulators, **Reels** saves and loads WAV files, and **Frames** lets you morph between keyframes of the knob settings. [**[Manual]**](Loooop.md)

<a id="modulators"></a>
## Complex modulators

<img src="screenshots/Skylark.png" alt="Skylark module" height="300"> <img src="screenshots/Weaver.png" alt="Weaver module" height="300"> <img src="screenshots/Lyrebird.png" alt="Lyrebird module" height="300">

Three tempo-synced modulation sources.

- **[Skylark](Skylark.md):** Structured gestures — a bouncing ball, a ratchet, a heartbeat, a chirp — looped and tweaked.
- **[Weaver](Weaver.md):** Three simple operators combined into one shape.
- **[Lyrebird](Lyrebird.md):** A gesture and CV recorder.

<a id="filters"></a>
## Filters

<img src="screenshots/MF-20.png" alt="MF-20 module" height="300"> <img src="screenshots/Onbetap.png" alt="Onbetap module" height="300"> <img src="screenshots/Vespid-c.png" alt="Vespid module (charcoal)" height="300"> <img src="screenshots/Vespid-y.png" alt="Vespid module (gold)" height="300">

Three stereo filters, each modeled on original circuits. [**[Manual]**](Filters.md)

- **[MF-20](Filters.md#mf-20--the-korg-ms-20-filter):** The Korg MS-20 filter, switchable between the OTA and Korg35 revisions.
- **[Onbetap](Filters.md#onbetap--the-formanta-polivoks-filter):** The Soviet Polivoks filter.
- **[Vespid](Filters.md#vespid--the-edp-wasp-filter):** The buzzy EDP Wasp filter, in its original British or reimplemented German flavors.

<a id="tune"></a>
## Tune

<img src="screenshots/Tune.png" alt="Tune module" height="300">

A tuner and scope with a V/oct output and an audio thru. [**[Manual]**](Tune.md)

## To install

- **VCV Rack:** download the `.vcvplugin` for your OS from [Releases](https://github.com/gabriel-roth/RobotBoy/releases), place it in `<Rack user folder>/plugins-<os>-<arch>/` (Rack menu: Help → Open User Folder), then restart Rack.
- **MetaModule** (firmware 2.3 or later; 2.4.2 or later recommended): download the `.mmplugin` from [Releases](https://github.com/gabriel-roth/RobotBoy/releases), copy it to a `metamodule-plugins` folder (or the root) of an SD card or USB drive, then Scan Disks on the device and select it.

## To build

- **VCV Rack:** requires the [Rack SDK](https://vcvrack.com/downloads).
  ```
  git clone https://github.com/gabriel-roth/RobotBoy
  cd RobotBoy
  make RACK_DIR=<path-to-Rack-SDK> dist
  ```
- **MetaModule:** requires an `arm-none-eabi` cross toolchain and a checkout of [metamodule-plugin-sdk](https://github.com/4ms/metamodule-plugin-sdk) (tag `api-v2.3.0` or later).
  ```
  cmake -S metamodule -B metamodule/build -DMETAMODULE_SDK_DIR=<path-to-metamodule-plugin-sdk>
  cmake --build metamodule/build
  ```
  Output: `metamodule/metamodule-plugins/RobotBoy.mmplugin`.

## License

Copyright © 2026 Gabriel Roth. Robot Boy is free software under the [GNU General Public License](LICENSE), version 3 or later. Releases up to 2.6.0 were under the MIT License.

It includes code by others, under licenses compatible with the GPL:

- **Mutable Instruments Beads, Clouds and stmlib** by Émilie Gillet, MIT ([notice](src/beads/vendor/NOTICE.md)).
- **Mutable Instruments Grids** by Émilie Gillet, GPL 3 or later ([notice](src/descartes/NOTICE.md)).
- **ChowDSP-VCV** by Jatin Chowdhury, GPL 3 or later: the models behind Tape's DRIVE and WEAR ([source](src/loooop/TapeSound.hpp)).
- **CV Funk Tuner** by Cody Geary, MIT ([notice](src/tune/NOTICE.md)).

## Repository layout

One source tree builds both the VCV Rack plugin and the MetaModule plugin.

- **The VCV Rack plugin** is laid out as usual: `Makefile`, `plugin.json`, `src/` and `res/` (panel SVGs) at the top level.
  - `src/beads/vendor/` is the Mutable Instruments Beads and stmlib code (MIT), vendored with RobotBoy's changes kept in one patch file (see its `NOTICE.md`). `src/beads/host/` adapts it for Particules, Retours and Ondes.
  - `src/descartes/` is Descartes's engine, which contains code from Mutable Instruments Grids (GPL; see its `NOTICE.md`).
- **`metamodule/`** builds the same sources for the 4ms MetaModule with CMake. It also holds the MetaModule panel images. The VCV build doesn't use it.
- **`panel-specs/`** holds the sources the panel SVGs in `res/` are generated from. Not needed to build.
- **`tests/`** has DSP unit tests and reference models. Not needed to build.
