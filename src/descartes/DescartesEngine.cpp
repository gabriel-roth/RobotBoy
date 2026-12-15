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

// engine.py interp_index: v 0..vmax over `points` evenly spaced points ->
// index and weight 0..256.
inline void interpIndex(int v, int points, int vmax, int& i, int& w) {
	int num = v * (points - 1);
	i = num / vmax;
	w = (num % vmax) * 256 / vmax;
	if (i >= points - 1) {
		i = points - 2;
		w = 256;
	}
}

inline int lerp256(int p, int q, int w) {
	return (p * (256 - w) + q * w) >> 8;
}

// One node's threshold in INTERPLAY slice `k`, bilinear over skeleton fill
// (0..255) and amount (0..510).
uint8_t nodeThreshold(int node, int slot, uint8_t fill, int amount, int k) {
	int fi, fw, ai, aw;
	interpIndex(fill, kThresholdFills, 255, fi, fw);
	interpIndex(amount, kThresholdAmounts, kThresholdAmountMax, ai, aw);
	const uint8_t(*t)[kThresholdAmounts][kThresholdInterplays] = kPercThreshold[node][slot];
	int lo = lerp256(t[fi][ai][k], t[fi][ai + 1][k], aw);
	int hi = lerp256(t[fi + 1][ai][k], t[fi + 1][ai + 1][k], aw);
	return lerp256(lo, hi, fw);
}

// Threshold in INTERPLAY slice k, the four nodes blended like ReadDrumMap.
uint8_t sliceThreshold(int slot, uint8_t fill, int amount, uint8_t x, uint8_t y, int k) {
	uint8_t i = x >> 6;
	uint8_t j = y >> 6;
	uint8_t fx = x << 2;
	uint8_t fy = y << 2;
	uint8_t a = nodeThreshold(i * 5 + j, slot, fill, amount, k);
	uint8_t b = nodeThreshold((i + 1) * 5 + j, slot, fill, amount, k);
	uint8_t c = nodeThreshold(i * 5 + j + 1, slot, fill, amount, k);
	uint8_t d = nodeThreshold((i + 1) * 5 + j + 1, slot, fill, amount, k);
	return u8Mix(u8Mix(a, b, fx), u8Mix(c, d, fx), fy);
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

uint8_t percAmount(uint8_t ratio) {
	return ratio * ratio / 255;
}

int interplayPenalty(int p, int strict, int interplay) {
	int v;
	if (interplay <= 100)
		v = p * interplay / 100;
	else if (strict >= p)
		v = p + (strict - p) * (interplay - 100) / 100;
	else
		v = p - (p - strict) * (interplay - 100) / 100;
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

int scaledAmount(uint8_t amount, int scale) {
	if (scale < 0)
		scale = 0;
	if (scale > 200)
		scale = 200;
	return amount * scale / 100;
}

int percThreshold(int slot, uint8_t fill, int amount, uint8_t x, uint8_t y, int interplay) {
	if (interplay < 0)
		interplay = 0;
	if (interplay > 200)
		interplay = 200;
	int k = interplay <= 100 ? 0 : 1;
	int w = interplay <= 100 ? interplay * 256 / 100 : (interplay - 100) * 256 / 100;
	return lerp256(sliceThreshold(slot, fill, amount, x, y, k), sliceThreshold(slot, fill, amount, x, y, k + 1), w);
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
	uint8_t amount = percAmount(s.ratio);
	if (amount == 0)
		return;

	int fillSum = 0;
	for (uint8_t i = 0; i < kNumParts; i++)
		fillSum += effectiveFill(s.fill[i], tu.sparseFloor[i], s.ratio);
	uint8_t fill = fillSum / 3;
	int sixteenth = step >> 1;
	uint8_t ksh = out.triggers & 0x07;
	int context = ksh + 8 * sixteenth;
	// INTERPLAY blends every penalty between 0 (I = 0), the fitted value
	// (100) and its strict target (200).
	int interplay = s.interplay > 200 ? 200 : s.interplay;
	int kshPen[kNumPercOutputs][kNumParts];
	int pairPen[kNumPercOutputs][kNumPercOutputs];
	for (int i = 0; i < kNumPercOutputs; i++) {
		for (int p = 0; p < kNumParts; p++)
			kshPen[i][p] = interplayPenalty(tu.ksh[i][p], p == 2 ? tu.strictH : tu.strictKs, interplay);
		for (int j = 0; j < kNumPercOutputs; j++)
			pairPen[i][j] = i == j ? 0 : interplayPenalty(tu.pair[i][j], tu.strictPair, interplay);
	}
	// Margin order (engine.py, order 'margin'): each output's margin is its
	// level + jitter - threshold - its K/S/H penalties. Outputs are decided
	// highest margin first, ties in slot order (HAND HI, HAND LO, BELL,
	// SHAKER); one fires if its margin minus pair[i][j] for every output j
	// already fired on the step is above 0. An output scaled to amount 0
	// never fires and blocks nothing.
	int margin[kNumPercOutputs];
	int order[kNumPercOutputs];
	int numActive = 0;
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		int a = scaledAmount(amount, tu.densityScale[slot]);
		if (a == 0)
			continue;
		int kshPenalty = 0;
		for (int p = 0; p < kNumParts; p++)
			if (ksh & (1 << p))
				kshPenalty += kshPen[slot][p];
		margin[slot] = percLevel(slot, context, s.x, s.y) + jitter[slot][sixteenth] -
		               percThreshold(slot, fill, a, s.x, s.y, interplay) - kshPenalty;
		// Insertion by margin, descending; equal margins keep slot order
		int k = numActive++;
		while (k > 0 && margin[order[k - 1]] < margin[slot]) {
			order[k] = order[k - 1];
			k--;
		}
		order[k] = slot;
	}
	uint8_t fired = 0;
	for (int k = 0; k < numActive; k++) {
		int i = order[k];
		int m = margin[i];
		for (int j = 0; j < kNumPercOutputs; j++)
			if (fired & (1 << j))
				m -= pairPen[i][j];
		if (m > 0) {
			fired |= 1 << i;
			out.triggers |= 1 << (3 + i);
		}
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
	// Reset is a bar start: a pending unfreeze goes live
	if (frozen_ && unfreezePending_)
		unfreeze();
	step_ = 0;
	pulse_ = 0;
	playedMask_ = 0;
	for (uint8_t i = 0; i < kNumParts; i++)
		euclideanStep_[i] = 0;
	lastStep_ = -1;
}

StepOutput Engine::tick(const Settings& s, uint8_t numTicks) {
	StepOutput out = {false, 0, 0};

	// Firmware Evaluate(): the generator advances on every tick, before the
	// pulse check; a step is evaluated only when the pulse counter is 0.
	kshRng_ = lfsrUpdate(kshRng_);
	// Wait-for-bar turned off while an unfreeze was pending: release now
	if (frozen_ && unfreezePending_ && !waitForBar_)
		unfreeze();
	if (pulse_ == 0) {
		// A pending unfreeze goes live at the bar start
		if (step_ == 0 && frozen_ && unfreezePending_)
			unfreeze();
		const Settings& e = effective(s);
		out.evaluated = true;
		lastStep_ = step_;
		// The live draws, frozen or not, as an engine that never froze would
		// make them (it draws in drum mode only)
		if (!s.euclidean)
			drawBarRandomness(s);
		if (e.euclidean) {
			evaluateEuclidean(e, out);
		} else {
			evalDrums(step_, e, effectiveTuning(), effectivePerturbation(), out);
			evalPercussion(step_, e, effectiveTuning(), effectiveJitter(), out);
		}
		// Record what played; a new bar starts empty
		if (step_ == 0)
			playedMask_ = 0;
		played_.triggers[step_] = out.triggers;
		played_.accents[step_] = out.accents;
		playedMask_ |= uint32_t(1) << step_;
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
	// JITTER sets the spread only, never the number or order of draws
	// (slot-major, as engine.py)
	int spread = s.jitter;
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

void Engine::pressFreeze(const Settings& live) {
	if (!frozen_)
		freeze(live);
	else if (unfreezePending_)
		unfreezePending_ = false;  // cancel: stay frozen
	else if (waitForBar_)
		unfreezePending_ = true;
	else
		unfreeze();
}

void Engine::freeze(const Settings& live) {
	frozenState_.settings = live;
	frozenState_.tuning = tuning_;
	for (int i = 0; i < kNumParts; i++)
		frozenState_.perturbation[i] = perturbation_[i];
	for (int slot = 0; slot < kNumPercOutputs; slot++)
		for (int k = 0; k < 16; k++)
			frozenState_.jitter[slot][k] = jitter_[slot][k];
	frozen_ = true;
	unfreezePending_ = false;
	freezeVersion_++;
}

void Engine::unfreeze() {
	// The live draws were kept up to date while frozen
	frozen_ = false;
	unfreezePending_ = false;
	freezeVersion_++;
}

void Engine::restoreFrozen(const FrozenState& f) {
	frozenState_ = f;
	frozen_ = true;
	unfreezePending_ = false;
	freezeVersion_++;
}

void Engine::preview(const Settings& live, Preview& out) const {
	const Settings& s = effective(live);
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
			evalDrums(k, s, effectiveTuning(), effectivePerturbation(), o);
			evalPercussion(k, s, effectiveTuning(), effectiveJitter(), o);
		}
		out.triggers[k] = o.triggers;
		out.accents[k] = o.accents;
	}
}

}  // namespace descartes
