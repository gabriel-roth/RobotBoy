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
// Descartes (Robot Boy): port of grids/pattern_generator.cc. See NOTICE.md.

#include "DescartesEngine.hpp"
#include "GridsResources.hpp"

namespace descartes {

namespace {

constexpr uint8_t kNumParts = 3;
constexpr uint8_t kPulsesPerStep = 3;  // 24 PPQN: 8 steps per quarter note
constexpr uint8_t kStepsPerPattern = 32;

// avrlib op.h
inline uint8_t u8Mix(uint8_t a, uint8_t b, uint8_t balance) {
	return (a * (255 - balance) + b * balance) >> 8;
}

inline uint8_t u8u8MulShift8(uint8_t a, uint8_t b) {
	return (a * b) >> 8;
}

// avrlib Random: 16-bit Galois LFSR, x^16 + x^14 + x^13 + x^11.
inline uint16_t lfsrUpdate(uint16_t s) {
	return (s >> 1) ^ (-(s & 1) & 0xB400);
}

inline uint8_t lfsrByte(uint16_t& s) {
	s = lfsrUpdate(s);
	return s >> 8;
}

// grids ReadDrumMap. x, y = 255 reads node pair i + 1 = 4, the last column/row.
uint8_t readDrumMap(uint8_t step, uint8_t part, uint8_t x, uint8_t y) {
	uint8_t i = x >> 6;
	uint8_t j = y >> 6;
	const uint8_t* aMap = grids::drum_map[i][j];
	const uint8_t* bMap = grids::drum_map[i + 1][j];
	const uint8_t* cMap = grids::drum_map[i][j + 1];
	const uint8_t* dMap = grids::drum_map[i + 1][j + 1];
	uint8_t offset = part * kStepsPerPattern + step;
	uint8_t fx = x << 2;
	uint8_t fy = y << 2;
	return u8Mix(u8Mix(aMap[offset], bMap[offset], fx), u8Mix(cMap[offset], dMap[offset], fx), fy);
}

}  // namespace

uint8_t ticksPerClock(int resolution) {
	static const uint8_t kTicks[3] = {6, 3, 1};
	if (resolution < 0)
		resolution = 0;
	if (resolution > 2)
		resolution = 2;
	return kTicks[resolution];
}

Engine::Engine() {
	seed(kDefaultKshSeed, kDefaultPercSeed);
}

void Engine::seed(uint16_t kshSeed, uint16_t percSeed) {
	kshRng_ = kshSeed;
	percRng_ = percSeed;
}

void Engine::reset() {
	step_ = 0;
	pulse_ = 0;
	for (uint8_t i = 0; i < kNumParts; i++)
		euclideanStep_[i] = 0;
}

StepOutput Engine::tick(const Settings& s, uint8_t numTicks) {
	StepOutput out = {false, 0, 0};

	// Firmware Evaluate(): the generator advances on every tick, before the
	// pulse check; a step is evaluated only when the pulse counter is 0.
	kshRng_ = lfsrUpdate(kshRng_);
	if (pulse_ == 0) {
		out.evaluated = true;
		if (s.euclidean) {
			evaluateEuclidean(s, out);
		} else {
			evaluateDrums(s, out);
			evaluatePercussion(s, out);
		}
	}

	// Firmware TickClock(): advance, the Euclidean counters on even steps.
	pulse_ += numTicks;
	while (pulse_ >= kPulsesPerStep) {
		pulse_ -= kPulsesPerStep;
		if (!(step_ & 1)) {
			for (uint8_t i = 0; i < kNumParts; i++)
				++euclideanStep_[i];
		}
		++step_;
	}
	if (step_ >= kStepsPerPattern)
		step_ -= kStepsPerPattern;
	return out;
}

void Engine::evaluateDrums(const Settings& s, StepOutput& out) {
	// At the start of a pattern, one random boost per part for the cycle.
	if (step_ == 0) {
		uint8_t randomness = s.chaos >> 2;
		for (uint8_t i = 0; i < kNumParts; i++)
			perturbation_[i] = u8u8MulShift8(lfsrByte(kshRng_), randomness);
	}

	for (uint8_t i = 0; i < kNumParts; i++) {
		uint8_t level = readDrumMap(step_, i, s.x, s.y);
		if (level < 255 - perturbation_[i])
			level += perturbation_[i];
		else
			level = 255;
		uint8_t threshold = ~s.fill[i];
		if (level > threshold) {
			out.triggers |= 1 << i;
			if (level > 192)
				out.accents |= 1 << i;
		}
	}
}

void Engine::evaluateEuclidean(const Settings& s, StepOutput& out) {
	// Refresh only on sixteenth notes.
	if (step_ & 1)
		return;

	const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
	for (uint8_t i = 0; i < kNumParts; i++) {
		uint8_t length = (lengths[i] >> 3) + 1;
		uint8_t density = s.fill[i] >> 3;
		uint16_t address = (length - 1) * 32 + density;
		while (euclideanStep_[i] >= length)
			euclideanStep_[i] -= length;
		uint32_t stepMask = uint32_t(1) << euclideanStep_[i];
		if (grids::lut_res_euclidean[address] & stepMask)
			out.triggers |= 1 << i;
		if (euclideanStep_[i] == 0)
			out.accents |= 1 << i;
	}
}

void Engine::evaluatePercussion(const Settings& s, StepOutput& out) {
	// Percussion layer: Task 2. No hits yet.
	(void)s;
	(void)out;
}

}  // namespace descartes
