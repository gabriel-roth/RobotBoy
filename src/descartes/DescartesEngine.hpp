// Copyright 2011 Emilie Gillet.
//
// Author: Emilie Gillet (emilie.o.gillet@gmail.com)
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
// -----------------------------------------------------------------------------
// Descartes (Robot Boy): Grids' PatternGenerator (grids/pattern_generator.cc)
// as an instance, drum-map and Euclidean modes, plus a percussion layer. Rack-
// free, integer-only, no allocation. See NOTICE.md.

#pragma once

#include <cstdint>

namespace descartes {

// 8-bit controls, as Grids reads them. In Euclidean mode x, y and chaos are the
// kick, snare and hat lengths (the firmware's settings union).
// The VARY knob's spread at full CW (engine.py JITTER_MAX): the old
// maximum, Chaos 255 at a 200 % jitter scale.
constexpr int kJitterMax = 126;

struct Settings {
	uint8_t x = 128, y = 128, chaos = 0;
	uint8_t fill[3] = {128, 128, 128};
	uint8_t ratio = 0;
	// INTERPLAY, 0-200 %: where percussion lands relative to K/S/H and each
	// other (see interplayPenalty), not how much plays.
	uint8_t interplay = 100;
	// Percussion jitter spread, 0-kJitterMax (the VARY knob). Chaos moves
	// K/S/H only, as Grids.
	uint8_t jitter = 0;
	bool euclidean = false;
};

// Percussion outputs, in evaluation order (engine.py engine.FOUR slots).
enum PercOutput { kHandHi, kHandLo, kBell, kShaker, kNumPercOutputs };

// In Euclidean mode each percussion output plays in the rests of one K/S/H
// loop: HAND HI the snare's, HAND LO and BELL the kick's, SHAKER the hat's.
constexpr int kPercParent[kNumPercOutputs] = {1, 0, 0, 2};
// A percussion loop is its parent's repeated up to at least 16 steps.
constexpr int loopRepeats(int length) {
	return length >= 16 ? 1 : (15 + length) / length;
}

// K, S, H, then the percussion outputs: StepOutput's trigger bits.
constexpr int kNumChannels = 3 + kNumPercOutputs;

// The percussion model's adjustable values (the module's Tuning menu). The
// defaults are engine.FOUR and reproduce tools/descartes/engine.py exactly.
struct Tuning {
	// pair[i][j] = pair[j][i]: level taken off output i when output j has
	// already fired on the step (outputs are decided highest margin first;
	// engine.FOUR PAIR_4, symmetric). Keep it symmetric: setPair() does.
	uint8_t pair[kNumPercOutputs][kNumPercOutputs] = {
		{0, 74, 22, 30},
		{74, 0, 1, 11},
		{22, 1, 0, 18},
		{30, 11, 18, 0},
	};
	void setPair(int i, int j, uint8_t v) {
		pair[i][j] = v;
		pair[j][i] = v;
	}
	// ksh[s][p]: level taken off output s when K/S/H part p fired (KSH_4).
	uint8_t ksh[kNumPercOutputs][3] = {
		{0, 0, 0},
		{0, 0, 0},
		{160, 140, 0},
		{0, 69, 0},
	};
	// Per output, percent of the percussion amount it plays at (0-200; 100 =
	// as trained). The defaults are the module's density knobs at noon
	// (engine.py DENSITY_4).
	uint8_t densityScale[kNumPercOutputs] = {100, 100, 70, 130};
	// K/S/H fill at Ratio max for a fully dense part: Ratio thins each part
	// proportionally toward fill * floor / 255 (engine.py SPARSE_FLOOR).
	uint8_t sparseFloor[3] = {77, 64, 64};
	// INTERPLAY's strict targets, the penalties at 200 % where they're higher
	// than the values above (engine.py
	// STRICT_4): strictKs for every vs-K and vs-S entry, strictH for every
	// vs-H entry, strictPair for every pair.
	uint8_t strictKs = 85;
	uint8_t strictH = 34;
	uint8_t strictPair = 46;
};

// A density knob (0-1) as a density scale, piecewise linear: 0 -> 0 %,
// noon -> `atNoon` %, full CW -> 200 %. Rounded to the nearest percent.
inline uint8_t densityScaleFromKnob(float knob, int atNoon) {
	if (knob <= 0.f)
		return 0;
	if (knob >= 1.f)
		return 200;
	float v = knob <= 0.5f ? atNoon * knob * 2.f : atNoon + (200 - atNoon) * (knob - 0.5f) * 2.f;
	return uint8_t(v + 0.5f);
}

// One penalty at INTERPLAY `interplay` (0-200 %): p * I / 100 up to 100,
// then from p toward `strict`, reached at 200, or still p if strict is lower.
// Clamped 0-255 (engine.py
// interplay_penalty).
int interplayPenalty(int p, int strict, int interplay);

// triggers: bits 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER. accents: bits 0-2 = K, S, H; in
// Euclidean mode these are the firmware's per-part reset bits (step 0 of each
// part's cycle), which Grids puts on its accent outputs.
struct StepOutput {
	bool evaluated;
	uint8_t triggers;
	uint8_t accents;
};

// Percussion layer, as tools/descartes/engine.py (effective_fill, perc_amount,
// perc_threshold).
// K/S/H fill thinned by Ratio: fill * (65025 - ratio * (255 - floor)) / 65025.
// Ratio 0 leaves it untouched; never above fill.
uint8_t effectiveFill(uint8_t fill, uint8_t floor, uint8_t ratio);
// Percussion amount 0..255, set by Ratio alone: two straight lines, through a
// quarter at noon, so the knob's bottom third is heard too.
uint8_t percAmount(uint8_t ratio);
// An output's amount at `scale` percent (0-200): amount * scale / 100, no
// clamp, so 0..510 (the threshold table's amount axis).
int scaledAmount(uint8_t amount, int scale);
// Threshold for percussion slot 0..3 at skeleton fill and amount (0..510),
// blended over the four drum-map nodes around x, y like the levels, then
// linearly between the INTERPLAY slices around `interplay` (0-200).
int percThreshold(int slot, uint8_t fill, int amount, uint8_t x, uint8_t y, int interplay = 100);

// A const picture of the 32-step bar: StepOutput's trigger and accent bits for
// every step, as the engine would play it with the settings given and the
// current bar's random draws. In Euclidean mode the odd steps are empty.
struct Preview {
	uint8_t triggers[32];
	uint8_t accents[32];
};

// FREEZE: everything the pattern depends on, latched when it freezes. The
// Settings as read, the Tuning, and the bar's random draws (K/S/H
// perturbation, percussion jitter).
struct FrozenState {
	Settings settings;
	Tuning tuning;
	uint8_t perturbation[3] = {};
	int8_t jitter[kNumPercOutputs][16] = {};
	int8_t euclideanDraws[kNumPercOutputs][16] = {};
};

// A channel held by its own FREEZE, whatever the settings do. Held in map
// mode: the bar's 32 steps. Held in Euclidean mode: its loop, running on from
// where it was, `triggers` bit 0 its first step.
struct HeldChannel {
	bool held = false;
	bool releasePending = false;
	bool euclidean = false;
	uint8_t length = 1;     // Euclidean loop, steps
	uint8_t full = 1;       // the same repeated (loopRepeats); percussion: = length
	uint8_t pos = 0;        // in `full`, at the next even step
	uint32_t triggers = 0;
	uint32_t accents = 0;   // map mode; a Euclidean accent is the loop's first step
	// Hits that give way to K/S/H (INTERPLAY over 100 %), and the K/S/H loops
	// as they were when it was frozen, running on: the live ones don't count.
	uint32_t yield = 0;
	uint32_t ksh[3] = {};
	uint8_t kshLength[3] = {1, 1, 1};
	uint8_t kshPos[3] = {};  // at the next even step
};

// The settings' Euclidean loops, as bit masks, and where they are.
struct EuclideanLoops {
	int length[3], full[3], pos[3];  // K, S, H; pos in `full`, at the next even step
	uint32_t ksh[3];                 // over length
	uint32_t perc[kNumPercOutputs], yield[kNumPercOutputs];  // over the parent's full
};

// Comte's "Keep played steps": the bits to show for `step`. Steps up to the
// play cursor that have played (bit set in playedMask) show what played; a
// step before the cursor that never played shows nothing; the rest, and the
// cursor's step before it has played, show the preview.
inline void keptStep(const Preview& preview, const Preview& played, uint32_t playedMask, int playStep, int step,
                     uint8_t& triggers, uint8_t& accents) {
	triggers = preview.triggers[step];
	accents = preview.accents[step];
	if (playStep < 0 || step > playStep)
		return;
	if (playedMask & (uint32_t(1) << step)) {
		triggers = played.triggers[step];
		accents = played.accents[step];
	}
	else if (step < playStep) {
		triggers = 0;
		accents = 0;
	}
}

// Clock resolution 0/1/2 (4, 8, 24 PPQN) -> ticks per clock (grids.cc
// ticks_granularity).
uint8_t ticksPerClock(int resolution);

class Engine {
public:
	static constexpr uint16_t kDefaultKshSeed = 0x21;
	static constexpr uint16_t kDefaultPercSeed = 0x5A5A;

	Engine();
	// kshSeed: the firmware's random generator (K/S/H Chaos); percSeed: the
	// percussion jitter's own generator.
	void seed(uint16_t kshSeed, uint16_t percSeed);
	// Step and pulse to 0 (firmware Reset()); the next tick plays step 0.
	void reset();
	// Firmware TickClock(numTicks): evaluate (a step only when the pulse counter
	// is 0, else evaluated = false and no outputs), then advance. Settings are
	// read at evaluation time.
	StepOutput tick(const Settings& s, uint8_t numTicks);
	// The same without playing anything: a step whose time has gone by
	void skip(uint8_t numTicks);
	// What the next tick would play, if it starts a step. Advances nothing.
	StepOutput peek(const Settings& s) const;
	uint8_t step() const { return step_; }
	// Where the next tick falls in the bar, in 24 PPQN ticks (0-95)
	int ticks() const { return step_ * 3 + pulse_; }
	// The step most recently evaluated by tick(); -1 after construction and
	// reset().
	int8_t lastStep() const { return lastStep_; }
	// The whole bar with settings `s`, from the draws stored at the last step 0
	// (zeros before any); Euclidean counters are projected forward from the
	// next step and backward for earlier ones. Advances nothing.
	void preview(const Settings& s, Preview& out) const;
	// Takes effect at once for the levels, thresholds and fills; the jitter
	// scale applies from the next bar's draws.
	void setTuning(const Tuning& t) { tuning_ = t; }
	const Tuning& tuning() const { return tuning_; }

	// FREEZE. Frozen, the engine plays from the state latched at freezing
	// (FrozenState) whatever Settings tick() and preview() are given, so
	// every bar repeats; the clock, step and Euclidean counters run on. The
	// random generators keep drawing from the live Settings at each bar start
	// (unused while frozen), so once unfrozen the engine is exactly one that
	// never froze: live Settings at once, and that bar's live draws.
	// The FREEZE button: frozen -> unfreeze (pending until the next bar start
	// if wait-for-bar is on), pending -> cancel (stay frozen), live -> freeze
	// at once with `live` latched.
	void pressFreeze(const Settings& live);
	void freeze(const Settings& live);
	void unfreeze();
	// Unfreezing waits for the next bar start (step 0, or reset). Turned off
	// while an unfreeze is pending, the next tick releases it.
	void setWaitForBar(bool wait) { waitForBar_ = wait; }
	bool frozen() const { return frozen_; }
	bool unfreezePending() const { return frozen_ && unfreezePending_; }
	const FrozenState& frozenState() const { return frozenState_; }

	// What the engine actually output on each step of the current bar, in the
	// Preview layout; playedMask() bit k is set once step k has been
	// evaluated this bar. Cleared at the bar start (step 0) and on reset.
	const Preview& played() const { return played_; }
	uint32_t playedMask() const { return playedMask_; }
	// A frozen patch reloading: frozen with `f` latched, nothing pending
	void restoreFrozen(const FrozenState& f);
	// Changes whenever frozen(), frozenState() or a held channel does (not for a pending
	// unfreeze, which saves as frozen)
	uint32_t freezeVersion() const { return freezeVersion_; }

	// FREEZE per channel (0-6, StepOutput's trigger bits). On: hold what the
	// channel plays now and repeat it; the live percussion still hears it.
	// Off: release, at the bar start if wait-for-bar is on, and never while
	// the main FREEZE is on. Call it with the wanted state as often as you
	// like.
	void setChannelFreeze(int channel, bool on, const Settings& live);
	uint8_t heldChannels() const;       // bit per channel, releasing ones included
	uint8_t releasingChannels() const;
	const HeldChannel& heldChannel(int channel) const { return held_[channel]; }
	// A patch reloading; starts from the loop's first step. Bad values clear it.
	void restoreChannel(int channel, const HeldChannel& h);

private:
	void advance(uint8_t numTicks);
	void releaseChannels();
	void wrapEuclideanCounters(const Settings& s);
	void buildLoops(const Settings& s, EuclideanLoops& l) const;
	// `offset`: sixteenths from the loops' positions to `step`
	void evalHeld(int channel, uint8_t step, int offset, StepOutput& out) const;
	void evalMap(uint8_t step, int offset, const Settings& s, StepOutput& out) const;
	void evalEuclidean(uint8_t step, int offset, const EuclideanLoops& l, StepOutput& out) const;
	const int8_t (*effectiveEuclideanDraws() const)[16] {
		return frozen_ ? frozenState_.euclideanDraws : euclideanDraws_;
	}
	void drawBarRandomness(const Settings& s);
	const Settings& effective(const Settings& live) const { return frozen_ ? frozenState_.settings : live; }
	const Tuning& effectiveTuning() const { return frozen_ ? frozenState_.tuning : tuning_; }
	const uint8_t* effectivePerturbation() const { return frozen_ ? frozenState_.perturbation : perturbation_; }
	const int8_t (*effectiveJitter() const)[16] { return frozen_ ? frozenState_.jitter : jitter_; }

	uint16_t kshRng_;
	uint16_t percRng_;
	uint8_t pulse_ = 0;
	uint8_t step_ = 0;
	int8_t lastStep_ = -1;
	uint8_t euclideanStep_[3] = {};
	uint8_t euclideanRepeat_[3] = {};  // which repeat of the loop, for its percussion
	HeldChannel held_[kNumChannels];
	uint8_t perturbation_[3] = {};
	int8_t jitter_[kNumPercOutputs][16] = {};  // percussion slot x sixteenth, drawn at step 0
	int8_t euclideanDraws_[kNumPercOutputs][16] = {};  // the same for Euclidean mode, unscaled
	Tuning tuning_;
	bool frozen_ = false;
	bool unfreezePending_ = false;
	bool waitForBar_ = true;
	FrozenState frozenState_;
	uint32_t freezeVersion_ = 0;
	Preview played_ = {};
	uint32_t playedMask_ = 0;
};

}  // namespace descartes
