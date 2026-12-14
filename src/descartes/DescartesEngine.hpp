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
struct Settings {
	uint8_t x = 128, y = 128, chaos = 0;
	uint8_t fill[3] = {128, 128, 128};
	uint8_t ratio = 0;
	bool euclidean = false;
};

// triggers: bits 0-5 = K, S, H, P1, P2, P3. accents: bits 0-2 = K, S, H; in
// Euclidean mode these are the firmware's per-part reset bits (step 0 of each
// part's cycle), which Grids puts on its accent outputs.
struct StepOutput {
	bool evaluated;
	uint8_t triggers;
	uint8_t accents;
};

// Percussion layer, as tools/descartes/engine.py (effective_fill, perc_amount,
// perc_threshold).
// K/S/H fill faded toward `floor` by Ratio; Ratio 0 leaves it untouched.
uint8_t effectiveFill(uint8_t fill, uint8_t floor, uint8_t ratio);
// Percussion amount 0..255: full at Ratio max, less room over busy fills.
uint8_t percAmount(uint8_t ratio, const uint8_t fill[3]);
// Threshold for percussion slot 0..2 at skeleton fill and amount, blended
// over the four drum-map nodes around x, y like the levels.
int percThreshold(int slot, uint8_t fill, uint8_t amount, uint8_t x, uint8_t y);

// A const picture of the 32-step bar: StepOutput's trigger and accent bits for
// every step, as the engine would play it with the settings given and the
// current bar's random draws. In Euclidean mode the odd steps are empty.
struct Preview {
	uint8_t triggers[32];
	uint8_t accents[32];
};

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
	uint8_t step() const { return step_; }
	// The step most recently evaluated by tick(); -1 after construction and
	// reset().
	int8_t lastStep() const { return lastStep_; }
	// The whole bar with settings `s`, from the draws stored at the last step 0
	// (zeros before any); Euclidean counters are projected forward from the
	// next step and backward for earlier ones. Advances nothing.
	void preview(const Settings& s, Preview& out) const;

private:
	void drawBarRandomness(const Settings& s);
	void evaluateEuclidean(const Settings& s, StepOutput& out);

	uint16_t kshRng_;
	uint16_t percRng_;
	uint8_t pulse_ = 0;
	uint8_t step_ = 0;
	int8_t lastStep_ = -1;
	uint8_t euclideanStep_[3] = {};
	uint8_t perturbation_[3] = {};
	int8_t jitter_[3][16] = {};  // percussion slot x sixteenth, drawn at step 0
};

}  // namespace descartes
