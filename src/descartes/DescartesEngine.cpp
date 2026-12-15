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
#include "PercTables.hpp"

namespace descartes {

namespace {

constexpr uint8_t kNumParts = 3;
constexpr uint8_t kPulsesPerStep = 3;  // 24 PPQN: 8 steps per quarter note
constexpr uint8_t kStepsPerPattern = 32;
static_assert(kNumPercParts == kNumPercOutputs, "PercTables.cpp slots != percussion outputs");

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

// engine.py interp_index: v 0..255 over `points` evenly spaced points ->
// index and weight 0..256.
inline void interpIndex(int v, int points, int& i, int& w) {
	int num = v * (points - 1);
	i = num / 255;
	w = (num % 255) * 256 / 255;
	if (i >= points - 1) {
		i = points - 2;
		w = 256;
	}
}

inline int lerp256(int p, int q, int w) {
	return (p * (256 - w) + q * w) >> 8;
}

// One node's threshold, bilinear over skeleton fill and amount.
uint8_t nodeThreshold(int node, int slot, uint8_t fill, uint8_t amount) {
	int fi, fw, ai, aw;
	interpIndex(fill, kThresholdFills, fi, fw);
	interpIndex(amount, kThresholdAmounts, ai, aw);
	const uint8_t(*t)[kThresholdAmounts] = kPercThreshold[node][slot];
	int lo = lerp256(t[fi][ai], t[fi][ai + 1], aw);
	int hi = lerp256(t[fi + 1][ai], t[fi + 1][ai + 1], aw);
	return lerp256(lo, hi, fw);
}

// Percussion level for a slot and context, the four nodes blended like
// ReadDrumMap.
uint8_t percLevel(int slot, int context, uint8_t x, uint8_t y) {
	uint8_t i = x >> 6;
	uint8_t j = y >> 6;
	uint8_t fx = x << 2;
	uint8_t fy = y << 2;
	uint8_t a = kPercTable[i * 5 + j][slot][context];
	uint8_t b = kPercTable[(i + 1) * 5 + j][slot][context];
	uint8_t c = kPercTable[i * 5 + j + 1][slot][context];
	uint8_t d = kPercTable[(i + 1) * 5 + j + 1][slot][context];
	return u8Mix(u8Mix(a, b, fx), u8Mix(c, d, fx), fy);
}

}  // namespace

uint8_t effectiveFill(uint8_t fill, uint8_t floor, uint8_t ratio) {
	if (ratio == 0)
		return fill;
	// Proportional thinning: never above fill, fill * floor / 255 at Ratio
	// 255. Non-negative operands, so it truncates like engine.py's //.
	return int(fill) * (65025 - int(ratio) * (255 - int(floor))) / 65025;
}

uint8_t percAmount(uint8_t ratio, const uint8_t fill[3], int curve) {
	int mean = (fill[0] + fill[1] + fill[2]) / 3;
	int room = (65025 - mean * (255 - ratio)) * 255 / 65025;  // 1 - D (1 - r), 0..255
	if (curve < 1)
		curve = 1;
	if (curve > 3)
		curve = 3;
	// ratio * room^p / 255^p; p = 2 is engine.py's ratio * room * room / 65025
	int64_t num = ratio, den = 1;
	for (int k = 0; k < curve; k++) {
		num *= room;
		den *= 255;
	}
	return uint8_t(num / den);
}

Tuning withInterplay(const Tuning& t, int percent) {
	Tuning out = t;
	if (percent < 0)
		percent = 0;
	for (int j = 0; j < kNumPercOutputs; j++)
		for (int s = 0; s < kNumPercOutputs; s++) {
			int v = t.pair[j][s] * percent / 100;
			out.pair[j][s] = v > 255 ? 255 : uint8_t(v);
		}
	return out;
}

uint8_t scaledAmount(uint8_t amount, int scale) {
	int a = amount * scale / 100;
	return a > 255 ? 255 : uint8_t(a);
}

int percThreshold(int slot, uint8_t fill, uint8_t amount, uint8_t x, uint8_t y) {
	uint8_t i = x >> 6;
	uint8_t j = y >> 6;
	uint8_t fx = x << 2;
	uint8_t fy = y << 2;
	uint8_t a = nodeThreshold(i * 5 + j, slot, fill, amount);
	uint8_t b = nodeThreshold((i + 1) * 5 + j, slot, fill, amount);
	uint8_t c = nodeThreshold(i * 5 + j + 1, slot, fill, amount);
	uint8_t d = nodeThreshold((i + 1) * 5 + j + 1, slot, fill, amount);
	return u8Mix(u8Mix(a, b, fx), u8Mix(c, d, fx), fy);
}

namespace {

// Step evaluation shared by tick() and preview(): pure functions of the step,
// the settings and the bar's random draws.
void evalDrums(uint8_t step, const Settings& s, const Tuning& tu, const uint8_t perturbation[3], StepOutput& out) {
	for (uint8_t i = 0; i < kNumParts; i++) {
		uint8_t level = readDrumMap(step, i, s.x, s.y);
		if (level < 255 - perturbation[i])
			level += perturbation[i];
		else
			level = 255;
		uint8_t threshold = ~effectiveFill(s.fill[i], tu.sparseFloor[i], s.ratio);
		if (level > threshold) {
			out.triggers |= 1 << i;
			if (level > 192)
				out.accents |= 1 << i;
		}
	}
}

// Euclidean part i at counter value `counter` (reduced modulo the length here;
// the engine's own wrap is lazy). Even steps only.
void evalEuclidean(uint8_t step, const Settings& s, const int counters[3], StepOutput& out) {
	if (step & 1)
		return;
	const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
	for (uint8_t i = 0; i < kNumParts; i++) {
		int length = (lengths[i] >> 3) + 1;
		uint8_t density = s.fill[i] >> 3;
		uint16_t address = (length - 1) * 32 + density;
		int c = ((counters[i] % length) + length) % length;
		uint32_t stepMask = uint32_t(1) << c;
		if (grids::lut_res_euclidean[address] & stepMask)
			out.triggers |= 1 << i;
		if (c == 0)
			out.accents |= 1 << i;
	}
}

void evalPercussion(uint8_t step, const Settings& s, const Tuning& tu, const int8_t jitter[kNumPercOutputs][16],
                    StepOutput& out) {
	// Sixteenth notes only; amount 0 (always at Ratio 0) plays no percussion.
	if (step & 1)
		return;
	uint8_t amount = percAmount(s.ratio, s.fill, tu.amountCurve);
	if (amount == 0)
		return;

	int fillSum = 0;
	for (uint8_t i = 0; i < kNumParts; i++)
		fillSum += effectiveFill(s.fill[i], tu.sparseFloor[i], s.ratio);
	uint8_t fill = fillSum / 3;
	int sixteenth = step >> 1;
	uint8_t ksh = out.triggers & 0x07;
	int context = ksh + 8 * sixteenth;
	// Evaluated in order HAND HI, HAND LO, BELL, SHAKER: each loses the pair
	// penalty of every earlier output that fired, and its K/S/H penalties.
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		// An output scaled to amount 0 is silent, like the whole layer at 0
		uint8_t a = scaledAmount(amount, tu.densityScale[slot]);
		if (a == 0)
			continue;
		int penalty = 0;
		for (int j = 0; j < slot; j++)
			if (out.triggers & (1 << (3 + j)))
				penalty += tu.pair[j][slot];
		for (int p = 0; p < kNumParts; p++)
			if (ksh & (1 << p))
				penalty += tu.ksh[slot][p];
		int level = percLevel(slot, context, s.x, s.y) + jitter[slot][sixteenth] - penalty;
		if (level > percThreshold(slot, fill, a, s.x, s.y))
			out.triggers |= 1 << (3 + slot);
	}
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
	lastStep_ = -1;
}

StepOutput Engine::tick(const Settings& s, uint8_t numTicks) {
	StepOutput out = {false, 0, 0};

	// Firmware Evaluate(): the generator advances on every tick, before the
	// pulse check; a step is evaluated only when the pulse counter is 0.
	kshRng_ = lfsrUpdate(kshRng_);
	if (pulse_ == 0) {
		out.evaluated = true;
		lastStep_ = step_;
		if (s.euclidean) {
			evaluateEuclidean(s, out);
		} else {
			drawBarRandomness(s);
			evalDrums(step_, s, tuning_, perturbation_, out);
			evalPercussion(step_, s, tuning_, jitter_, out);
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

void Engine::drawBarRandomness(const Settings& s) {
	if (step_ != 0)
		return;
	// One random boost per part for the cycle (K/S/H generator), and a jitter
	// per percussion slot and sixteenth (the percussion generator, whatever
	// Ratio is; the K/S/H stream is separate and unaffected).
	uint8_t randomness = s.chaos >> 2;
	for (uint8_t i = 0; i < kNumParts; i++)
		perturbation_[i] = u8u8MulShift8(lfsrByte(kshRng_), randomness);
	// The jitter scale changes the spread only, never the number or order of
	// draws (slot-major, as engine.py)
	int spread = (s.chaos >> 2) * tuning_.jitterScale / 100;
	for (int slot = 0; slot < kNumPercOutputs; slot++)
		for (int k = 0; k < 16; k++)
			jitter_[slot][k] = ((lfsrByte(percRng_) * spread) >> 8) - (spread >> 1);
}

void Engine::evaluateEuclidean(const Settings& s, StepOutput& out) {
	// Refresh only on sixteenth notes; wrap the counters in place, as the
	// firmware does (they are uint8_t and would otherwise overflow unevenly).
	if (step_ & 1)
		return;
	const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
	int counters[kNumParts];
	for (uint8_t i = 0; i < kNumParts; i++) {
		uint8_t length = (lengths[i] >> 3) + 1;
		while (euclideanStep_[i] >= length)
			euclideanStep_[i] -= length;
		counters[i] = euclideanStep_[i];
	}
	evalEuclidean(step_, s, counters, out);
}

void Engine::preview(const Settings& s, Preview& out) const {
	for (uint8_t k = 0; k < kStepsPerPattern; k++) {
		StepOutput o = {true, 0, 0};
		if (s.euclidean) {
			const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
			int counters[kNumParts];
			for (uint8_t i = 0; i < kNumParts; i++) {
				int length = (lengths[i] >> 3) + 1;
				int c = euclideanStep_[i] % length;
				int n = 0;
				if (k >= step_) {
					for (int e = step_; e < k; e++)
						if (!(e & 1))
							n++;
					c += n;
				} else {
					for (int e = k; e < step_; e++)
						if (!(e & 1))
							n++;
					c -= n;
				}
				counters[i] = c;
			}
			evalEuclidean(k, s, counters, o);
		} else {
			evalDrums(k, s, tuning_, perturbation_, o);
			evalPercussion(k, s, tuning_, jitter_, o);
		}
		out.triggers[k] = o.triggers;
		out.accents[k] = o.accents;
	}
}

}  // namespace descartes
