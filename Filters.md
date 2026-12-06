# Robot Boy filters: MF-20, Onbetap, Vespid

Robot Boy includes three filters, each modeling a famous analog filter with a strong personality: the Korg MS-20, the Soviet Polivoks, and the EDP Wasp. Each is modeled from the behavior of the original circuit — the way it distorts and rings — rather than a clean filter with a distortion stage added.

The MS-20 has two filters in series and screams when pushed. The Polivoks has an inverse relationship between drive and resonance — the harder you push the input, the *less* it rings. The Wasp sits right at the edge of self-oscillation and can be nudged over it.

- [What all three share](#what-all-three-share)
- [MF-20 — the Korg MS-20 filter](#mf-20--the-korg-ms-20-filter)
- [Onbetap — the Formanta Polivoks filter](#onbetap--the-formanta-polivoks-filter)
- [Vespid — the EDP Wasp filter](#vespid--the-edp-wasp-filter)

---

## What all three share

All of this holds for MF-20, Onbetap, and Vespid; the sections below cover only what's specific to each.

- **Stereo audio in and out.** The right input is normalled to the left, so patching **In L** alone fills both sides.
- **Polyphonic** on both [VCV Rack](https://vcvrack.com) and the [4ms MetaModule](https://4mscompany.com/metamodule) (up to four channels on MetaModule).
- **Cutoff** spans 20 Hz – 20 kHz, and every cutoff CV input tracks **1 V/octave.**
- The options listed under each filter below are in the context menu in VCV Rack, or under Options on MetaModule.
- **All three models have been improved.** The original models are still available in the context menu as **Classic** versions, and patches made with earlier versions open on them.

---

## MF-20 — the Korg MS-20 filter

<img src="screenshots/MF-20.png" alt="MF-20 module" height="420">

### The original

The **Korg MS-20** (1978) is a semi-modular monophonic synth that became one of the most sampled and cloned instruments ever made. Much of its reputation rests on its filter, which is unusually aggressive at high resonance and cuts through a mix.

Korg built it two ways: early units (1978–79) used a Korg-made chip, the **Korg-35,** in a Sallen-Key design; later units switched to the more common **LM13600** transconductance amplifier. The Korg-35 is edgier and rawer; the later chip is smoother, especially at maximum resonance. MF-20 models both.

### How it works

The signal passes through the **high-pass filter first, then the low-pass.** Sweeping them against each other opens a band or a notch, which is where a lot of the MS-20's vocal, wah-like sounds come from. Both filters self-oscillate cleanly at maximum resonance, so either can be played as a raw sine-ish voice (with Limit resonance off).

The two cutoffs have independent knobs. To sweep them together the way the MS-20's shared cutoff modulation does, turn **Total** or patch its input — it moves both at once, holding the band or notch shape while shifting it up and down.

### Controls

- **HP Cutoff** — high-pass cutoff, default 200 Hz.
- **HP Peak** — high-pass resonance, default 60%. Self-oscillates at 100% with Limit resonance off.
- **LP Cutoff** — low-pass cutoff, default 1 kHz.
- **Total** — shifts both cutoffs together, ±5 octaves, default 0.
- **LP Peak** — low-pass resonance, default 85%. Self-oscillates at 100% with Limit resonance off.
- **Drive** — 1× to 8×, default 3×. 1× is clean; raising it drives the input into hard clipping, up to 36 dB of gain.

### I/O

- **LP Cutoff CV** and **HP Cutoff CV** — modulate each cutoff independently.
- **Total Cutoff CV** — sweeps **both** cutoffs together — the input to use for sweeps that keep the band or notch intact.
- **Drive CV** — adds to the Drive knob, scaled by the attenuverter beside it; 5 V at full sweeps the whole range. It reads only the first channel of a polyphonic cable.

Peak has no CV input: the MS-20 had no resonance modulation.

### Context menu

- **Filter revision**:
  - **OTA** (default) — the later LM13600 design. Clean, with the resonance rolling off as the level rises.
  - **Korg35** — the early chip. Dirtier, with strong even harmonics and resonance that collapses quickly with level.
- **Limit resonance** — off by default. Keeps the filters below self-oscillation; turn it off and they self-oscillate at the top of the knob, starting by themselves.
- **Quality** — higher settings reduce aliasing at hot levels and use more CPU. Default High.

MF-20 delays the signal slightly.

### Under the hood

Each filter is a zero-delay-feedback (TPT) state-variable section, high-pass then low-pass, run oversampled. The resonance feedback saturates on the section's own low-pass output, the way the MS-20's Sallen-Key loop feeds back a clipped copy of its output; a slightly asymmetric curve gives the even-order harmonics behind the original's character.

### Sources

- Stinchcombe, T. (2006). [*A Study of the Korg MS10 & MS20 Filters*](https://www.timstinchcombe.co.uk/synth/MS20_study.pdf) — circuit analysis of both filter revisions.
- Huovilainen, A. (2010). [*Design of a Scalable Polyphony-MIDI Synthesizer for a Low Cost DSP*](https://aaltodoc.aalto.fi/server/api/core/bitstreams/38b49bc4-2587-4e26-9851-8e05e06894da/content) — the zero-delay-feedback filter discretization.

---

## Onbetap — the Formanta Polivoks filter

<img src="screenshots/Onbetap.png" alt="Onbetap module" height="420">

### The original

The **Polivoks** (1982) is the best-known synthesizer to come out of the Soviet Union. It was designed by engineer Vladimir Kuzmin at the Formanta radio factory — its industrial look styled by his wife, Olimpiada, after Soviet military radios — and built in the tens of thousands for the domestic market, almost unknown in the West until long after the USSR was gone. (Kuzmin died in June 2026.)

Its filter is famous for an extreme, slightly unstable resonance and a thick, buzzy distortion, and the circuit behind it is genuinely unusual: Soviet op-amp chips run in an unconventional way, with **no capacitors** in the usual filter positions. Onbetap models that behavior directly.

### Behavior worth knowing

These behaviors run counter to what most filters do, and they are the heart of the Polivoks sound:

- **Drive fights resonance.** On most filters, pushing the input harder makes the resonance ring louder. Here it's the reverse: a loud signal rings *less* than a quiet one at the same resonance setting. Play softly and it howls; push hard and the peak ducks while the tone thickens.
- **Resonance builds gradually.** The resonance grows smoothly across the knob and the filter self-oscillates only at the very top. The oscillation is a clean, near-sine tone that tracks the cutoff. At very low cutoffs (below about 30 Hz) it is slow to start.
- **No bass loss at high resonance.** The low end stays present under the sound even with resonance pushed hard.

### Controls

Cutoff, Q, Drive, Amp drive and Mode each have an attenuverter and a CV input beside them.

- **Cutoff** — default 1 kHz.
- **Q** (resonance) — default 65%; self-oscillation only at the very top of the knob. Its CV input covers the full range from a 0–5 V envelope at full attenuverter.
- **Drive** — 0–100% into the filter core. Adds asymmetric-clipping grit and ducks the resonance as you push it.
- **Amp drive** — 0–100%, default 60%, a gain stage after the filter, and the main source of grit. At 0 it is transparent.
- **Mode** — a five-position knob: **Lowpass** (12 dB/oct), **Bandpass** (6 dB/oct — the circuit's two native outputs), **Highpass**, **Notch**, and **Peak**. Lowpass and Bandpass match the original hardware; the other three are new, from the same core. Mode changes crossfade over 5 ms to avoid clicks (except in Vintage — see below). Its CV input steps through the modes at 1 V per mode (0–5 V covers all five at full attenuverter), added to the knob.

### Context menu

- **Character** — **Tamed,** a calibrated, stable version of the circuit; or **Vintage** (default), which layers in the imperfections of a real, aging unit: a slow drift of cutoff (independent per channel), a fixed mismatch between the two filter stages, a per-unit DC offset that produces a thump on fast cutoff sweeps, and a hard (unfaded) mode switch.
- **Oversampling** — **CPU efficient** (2×, default) or **high quality** (4×). The Polivoks core's own distortion stage generates harmonics that can alias back into the audible range at high drive and resonance; 4× pushes that aliasing further down at the cost of more CPU.

### Under the hood

The model was derived from factory Polivoks schematics, the Erica Synths DIY Polivoks VCF, and the physics of the К140УД12 programmable op-amp (there are no RC time constants in the core — cutoff is set by the op-amps' own bias current), not from a generic filter-plus-saturator.

### Sources

- Marc Bareille, [*Polivoks VCF*](http://m.bareille.free.fr/modular1/vcf_polivoks/vcf_polivoks.htm) — build-verified circuit analysis, with a [redrawn schematic (PDF)](http://m.bareille.free.fr/modular1/vcf_polivoks/polivoks_schem.pdf) and a scan of the [original factory schematic](http://m.bareille.free.fr/modular1/vcf_polivoks/vcf_polivoks_sh0.gif).
- Erica Synths, [DIY Polivoks VCF schematic](https://github.com/erica-synths/diy-eurorack) — a component-for-component redraw of the factory circuit.
- [К140УД12 / КР140УД12 datasheet](https://rudatasheet.ru/microchips/k140ud12_kr140ud12/) and Texas Instruments, [*Application Note 71: Micropower Circuits Using the LM4250 Programmable Op Amp*](https://www.ti.com/lit/an/snoa652b/snoa652b.pdf) — the programmable-op-amp physics behind bias-current-set cutoff (the К140УД12 is a Soviet µA776 copy; the LM4250 is its Western analogue).

---

## Vespid — the EDP Wasp filter

<img src="screenshots/Vespid-c.png" alt="Vespid module (charcoal)" height="420">
<img src="screenshots/Vespid-y.png" alt="Vespid module (gold)" height="420">

### The original

The **Wasp** synthesizer (1978) was made by **Electronic Dream Plant,** a small British company run by musician Adrian Wagner and engineer Chris Huggett. It was famously make-do: cheap, light, in a black-and-yellow plastic case (hence the name) with a flat touch-plate keyboard and a built-in speaker. It became a cult favorite, used by Devo and the Eurythmics.

Its filter is famous for *how* it was built: to save money, EDP used cheap digital logic chips — meant for on/off switching — as analog amplifiers, well outside their intended use. The result is a gritty, buzzy character all its own. It's been cloned many times, best known as **Doepfer's A-124;** Vespid models both the original and the A-124's modification.

### How it works

Vespid is a multimode state-variable filter, giving you **low-pass, band-pass, and high-pass** as a stereo pair each, plus a **Mix** output that crossfades from low-pass, through a notch at center, to high-pass, set by the **Mix** knob. So you can pull three responses at once, or morph between low and high on one control (with CV).

The original Wasp sits right at the verge of self-oscillation — enough to whistle and chirp, with only a quiet oscillation at the very top of Res. Doepfer's clone added a mod that pushes it over. Vespid models both, switchable in the context menu.

### Controls

- **Freq** — cutoff, default 1.5 kHz.
- **Res** — resonance, default 40%.
- **Drive** — a 30 dB gain sweep into the filter, default 50%, level-staged per Character mode to match the hardware each models. At drive 0, **German** is a hot Eurorack signal into a Doepfer-style circuit — clean, with clipping just up the knob; **British** reproduces the original Wasp's own oscillator level into its +5 V circuit — already lightly overdriven, the classic "dirty Wasp" rasp. Pushing either further shifts the clipping from ragged and asymmetric toward a harder, odd-harmonic squareness.
- **Mix** — crossfades the **Mix** output: fully counter-clockwise (default) is low-pass, center is a notch, fully clockwise is high-pass. It affects only the Mix output; the dedicated LP/BP/HP outputs are always available unblended.

### I/O

Alone among the three filters, Vespid has four outputs, each a stereo pair and all live at once: **HP**, **BP**, and **LP** carry the three filter responses unblended, and **Mix** carries the LP–notch–HP crossfade set by the Mix knob. **Freq**, **Res**, **Drive**, and **Mix** each have a CV input.

### Context menu

- **Character**:
  - **British** (default): the original 1978 Wasp. Gentle minimum resonance, a smooth resonance taper, earlier saturation, and a quiet self-oscillation at the very top of Res.
  - **German**: the A-124-style self-oscillating mod. HP level matches LP, resonance stays tame at high cutoffs, and self-oscillation stays in tune. It doesn't self-oscillate below about 240 Hz cutoff.
- **Panel** — **Charcoal** (default) or **Gold** faceplate (VCV Rack only).

### Under the hood

Vespid models the Wasp's CMOS-inverter state-variable filter — the logic chips run as amplifiers, plus the diode resonance limiter and supply-rail clipping that shape its sound — following the DAFx-2022 model by Köper, Holters, Esqueda, and Parker. **British** runs the circuit on a +5 V supply (as the original Wasp did); **German** raises it to +12 V, which lets it self-oscillate at lower Res, bounded by the rails.

### Sources

- Köper, L., Holters, M., Esqueda, F., & Parker, J. D. (2022). [*A Virtual Analog Model of the EDP Wasp VCF*](https://www.dafx.de/paper-archive/2022/papers/DAFx20in22_paper_34.pdf) — Proc. 25th Int. Conf. on Digital Audio Effects (DAFx20in22), Vienna. The model Vespid is built on, including the CD4069 inverter transfer curves and the resonance network at both supply voltages.

---
