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

#include <initializer_list>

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
	return ratio < 128 ? ratio / 2 : 64 + (ratio - 128) * 191 / 127;
}

int interplayPenalty(int p, int strict, int interplay) {
	int v;
	if (interplay <= 100)
		v = p * interplay / 100;
	else
		v = p + (strict > p ? strict - p : 0) * (interplay - 100) / 100;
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
	// Slices at 0, 50, 100 and 200
	int k = interplay <= 50 ? 0 : interplay <= 100 ? 1 : 2;
	int w = k < 2 ? (interplay - 50 * k) * 256 / 50 : (interplay - 100) * 256 / 100;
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

// Grids' Euclidean pattern: `length` steps as bits, the first step bit 0.
uint32_t euclideanMask(int length, int density) {
	return grids::lut_res_euclidean[(length - 1) * 32 + density];
}

// A K/S/H loop's density index, thinned by Ratio. Ratio 0 is the firmware's.
// Thinning never silences a loop that had a hit.
int thinnedDensity(int length, uint8_t fill, uint8_t floor, uint8_t ratio) {
	int full = fill >> 3;
	int d = effectiveFill(fill, floor, ratio) >> 3;
	while (d < full && !euclideanMask(length, d))
		d++;
	return d;
}

// Hits per step at amount 255 and a density scale of 100 %, in percent:
// matched to the drum map's average hit counts.
const uint8_t kEuclideanWeight[kNumPercOutputs] = {28, 19, 26, 52};

// How far into a gap the hits start, in eighths: HAND HI a quarter in, the
// others half, so equal loops don't double.
const uint8_t kEuclideanPhase[kNumPercOutputs] = {2, 4, 4, 4};

inline int bitCount(uint32_t m) {
	int n = 0;
	for (; m; m &= m - 1)
		n++;
	return n;
}

inline int wrap(int v, int length) {
	return ((v % length) + length) % length;
}

// `share` percent of the hits in `mask`, spread evenly among them.
uint32_t shareOfHits(uint32_t mask, int share) {
	int total = bitCount(mask);
	int take = (total * share + 50) / 100;
	uint32_t out = 0;
	for (int step = 0, k = 0; step < 32; step++) {
		if (!(mask & (uint32_t(1) << step)))
			continue;
		if ((k + 1) * take / total > k * take / total)
			out |= uint32_t(1) << step;
		k++;
	}
	return out;
}

// `hits` hits spread evenly over the steps of a `length`-step loop that
// aren't in `blocked`; all of those steps if there are fewer.
uint32_t spreadHits(int length, uint32_t blocked, int hits, int phase) {
	uint8_t open[32];
	int n = 0;
	for (int step = 0; step < length; step++)
		if (!(blocked & (uint32_t(1) << step)))
			open[n++] = step;
	if (hits > n)
		hits = n;
	uint32_t out = 0;
	for (int k = 0; k < hits; k++)
		out |= uint32_t(1) << open[(k * n * 8 + n * phase) / (hits * 8)];
	return out;
}

// VARY: each hit moves to the next or previous step outside `blocked` if
// its draw is inside the knob's range and that step isn't already a hit.
uint32_t jitterHits(int length, uint32_t hits, uint32_t blocked, uint8_t jitter, const int8_t draws[16]) {
	int range = jitter * 3 / 5;
	if (!range)
		return hits;
	uint32_t out = hits;
	for (int step = 0, k = 0; step < length; step++) {
		if (!(hits & (uint32_t(1) << step)))
			continue;
		int draw = draws[k++ & 15];
		if ((draw < 0 ? -draw : draw) >= range)
			continue;
		int to = step;
		do {
			to = wrap(to + (draw < 0 ? -1 : 1), length);
		} while (to != step && (blocked & (uint32_t(1) << to)));
		if (out & (uint32_t(1) << to))
			continue;
		out &= ~(uint32_t(1) << step);
		out |= uint32_t(1) << to;
	}
	return out;
}

// Hits that land on `taken` move on to the next step that's open and free;
// with none left they are dropped.
uint32_t stepAside(int length, uint32_t hits, uint32_t blocked, uint32_t taken) {
	uint32_t out = hits & ~taken;
	for (int step = 0; step < length; step++) {
		if (!(hits & taken & (uint32_t(1) << step)))
			continue;
		for (int n = 1; n < length; n++) {
			uint32_t to = uint32_t(1) << wrap(step + n, length);
			if (!((blocked | taken | out) & to)) {
				out |= to;
				break;
			}
		}
	}
	return out;
}

// `held`: percussion outputs whose hits are already in `out` (channel FREEZE);
// the others leave room for them.
void evalPercussion(uint8_t step, const Settings& s, const Tuning& tu, const int8_t jitter[kNumPercOutputs][16],
                    uint8_t held, StepOutput& out) {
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
	//
	// A held output's hit takes its turn at its live margin, so freezing it
	// changes nothing by itself; if it wouldn't play live now, it goes first
	// and the others make room for it.
	const uint8_t heldFired = (out.triggers >> 3) & held;
	uint8_t fired = 0;
	int margin[kNumPercOutputs];
	int order[kNumPercOutputs];
	int numActive = 0;
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		int a = scaledAmount(amount, tu.densityScale[slot]);
		const uint8_t bit = 1 << slot;
		if ((held & bit) && !(heldFired & bit))
			continue;
		if (a == 0) {
			fired |= heldFired & bit;
			continue;
		}
		int kshPenalty = 0;
		for (int p = 0; p < kNumParts; p++)
			if (ksh & (1 << p))
				kshPenalty += kshPen[slot][p];
		margin[slot] = percLevel(slot, context, s.x, s.y) + jitter[slot][sixteenth] -
		               percThreshold(slot, fill, a, s.x, s.y, interplay) - kshPenalty;
		if ((heldFired & bit) && margin[slot] <= 0) {
			fired |= bit;
			continue;
		}
		// Insertion by margin, descending; equal margins keep slot order
		int k = numActive++;
		while (k > 0 && margin[order[k - 1]] < margin[slot]) {
			order[k] = order[k - 1];
			k--;
		}
		order[k] = slot;
	}
	for (int k = 0; k < numActive; k++) {
		int i = order[k];
		int m = margin[i];
		for (int j = 0; j < kNumPercOutputs; j++)
			if (fired & (1 << j))
				m -= pairPen[i][j];
		if (m > 0 || (heldFired & (1 << i))) {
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
	for (uint8_t i = 0; i < kNumParts; i++) {
		euclideanStep_[i] = 0;
		euclideanRepeat_[i] = 0;
	}
	for (HeldChannel& h : held_) {
		h.pos = 0;
		for (uint8_t& p : h.kshPos)
			p = 0;
	}
	releaseChannels();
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
		if (step_ == 0 || !waitForBar_)
			releaseChannels();
		// The live draws, frozen or not, as an engine that never froze would
		// make them
		drawBarRandomness(s);
		if (e.euclidean) {
			wrapEuclideanCounters(e);
			EuclideanLoops loops;
			buildLoops(e, loops);
			evalEuclidean(step_, 0, loops, out);
		} else {
			evalMap(step_, 0, e, out);
		}
		// Record what played; a new bar starts empty
		if (step_ == 0)
			playedMask_ = 0;
		played_.triggers[step_] = out.triggers;
		played_.accents[step_] = out.accents;
		playedMask_ |= uint32_t(1) << step_;
	}
	advance(numTicks);
	return out;
}

void Engine::skip(uint8_t numTicks) {
	kshRng_ = lfsrUpdate(kshRng_);
	advance(numTicks);
}

void Engine::advance(uint8_t numTicks) {
	// Firmware TickClock(): advance, the Euclidean counters on even steps.
	pulse_ += numTicks;
	while (pulse_ >= kPulsesPerStep) {
		pulse_ -= kPulsesPerStep;
		if (!(step_ & 1)) {
			for (uint8_t i = 0; i < kNumParts; i++)
				++euclideanStep_[i];
			for (HeldChannel& h : held_) {
				if (++h.pos >= h.full)
					h.pos = 0;
				for (int i = 0; i < kNumParts; i++)
					if (++h.kshPos[i] >= h.kshLength[i])
						h.kshPos[i] = 0;
			}
		}
		++step_;
	}
	if (step_ >= kStepsPerPattern)
		step_ -= kStepsPerPattern;
}

StepOutput Engine::peek(const Settings& live) const {
	StepOutput out = {pulse_ == 0, 0, 0};
	if (pulse_ != 0)
		return out;
	const Settings& s = effective(live);
	// Sixteenths from the loops' positions, as in preview()
	const int offset = (step_ >> 1) - ((step_ + 1) >> 1);
	if (s.euclidean) {
		EuclideanLoops loops;
		buildLoops(s, loops);
		evalEuclidean(step_, offset, loops, out);
	} else {
		evalMap(step_, offset, s, out);
	}
	return out;
}

void Engine::drawBarRandomness(const Settings& s) {
	if (step_ != 0)
		return;
	if (s.euclidean) {
		// The firmware draws nothing here, so only the percussion generator
		// runs: a byte per slot and hit, scaled by VARY when it's used
		for (int slot = 0; slot < kNumPercOutputs; slot++)
			for (int k = 0; k < 16; k++)
				euclideanDraws_[slot][k] = int8_t(int(lfsrByte(percRng_)) - 128);
		return;
	}
	// One random boost per part for the cycle (K/S/H generator), and a jitter
	// per percussion slot and sixteenth (the percussion generator, whatever
	// Ratio is; the K/S/H stream is separate and unaffected).
	uint8_t randomness = s.chaos >> 2;
	for (uint8_t i = 0; i < kNumParts; i++)
		perturbation_[i] = u8u8MulShift8(lfsrByte(kshRng_), randomness);
	// VARY sets the spread only, never the number or order of draws
	// (slot-major, as engine.py)
	int spread = s.jitter;
	for (int slot = 0; slot < kNumPercOutputs; slot++)
		for (int k = 0; k < 16; k++)
			jitter_[slot][k] = ((lfsrByte(percRng_) * spread) >> 8) - (spread >> 1);
}

void Engine::wrapEuclideanCounters(const Settings& s) {
	// Refresh only on sixteenth notes; wrap the counters in place, as the
	// firmware does (they are uint8_t and would otherwise overflow unevenly).
	if (step_ & 1)
		return;
	const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
	for (uint8_t i = 0; i < kNumParts; i++) {
		uint8_t length = (lengths[i] >> 3) + 1;
		while (euclideanStep_[i] >= length) {
			euclideanStep_[i] -= length;
			euclideanRepeat_[i]++;
		}
		euclideanRepeat_[i] %= loopRepeats(length);
	}
}

void Engine::buildLoops(const Settings& s, EuclideanLoops& l) const {
	const Tuning& tu = effectiveTuning();
	const uint8_t lengths[kNumParts] = {s.x, s.y, s.chaos};
	uint32_t parent[kNumParts];  // the K/S/H hits over the whole `full` steps
	for (int i = 0; i < kNumParts; i++) {
		const HeldChannel& h = held_[i];
		if (h.held && h.euclidean) {
			l.length[i] = h.length;
			l.full[i] = h.full;
			l.ksh[i] = h.triggers;
			l.pos[i] = h.pos;
		} else if (h.held) {
			// Held in map mode: its sixteenths are a 16-step loop on the bar
			l.length[i] = l.full[i] = 16;
			l.ksh[i] = 0;
			for (int k = 0; k < 16; k++)
				if (h.triggers & (uint32_t(1) << (2 * k)))
					l.ksh[i] |= uint32_t(1) << k;
			l.pos[i] = ((step_ + 1) >> 1) & 15;
		} else {
			int length = (lengths[i] >> 3) + 1;
			l.length[i] = length;
			l.full[i] = length * loopRepeats(length);
			l.ksh[i] = euclideanMask(length, thinnedDensity(length, s.fill[i], tu.sparseFloor[i], s.ratio));
			l.pos[i] = (euclideanRepeat_[i] * length + euclideanStep_[i]) % l.full[i];
		}
		parent[i] = 0;
		for (int k = 0; k < l.full[i]; k++)
			if (l.ksh[i] & (uint32_t(1) << (k % l.length[i])))
				parent[i] |= uint32_t(1) << k;
	}

	uint8_t amount = percAmount(s.ratio);
	int interplay = s.interplay > 200 ? 200 : s.interplay;
	uint32_t blocked[kNumParts];  // by INTERPLAY, all of the parent's hits from 100 %
	for (int i = 0; i < kNumParts; i++)
		blocked[i] = shareOfHits(parent[i], interplay > 100 ? 100 : interplay);
	auto place = [&](int slot, uint32_t taken) {
		int p = kPercParent[slot];
		int a = scaledAmount(amount, tu.densityScale[slot]);
		int hits = (l.full[p] * kEuclideanWeight[slot] * a + 12750) / 25500;
		return spreadHits(l.full[p], blocked[p] | taken, hits, kEuclideanPhase[slot]);
	};
	l.perc[kHandHi] = place(kHandHi, 0);
	l.perc[kHandLo] = place(kHandLo, 0);
	l.perc[kBell] = place(kBell, l.perc[kHandLo]);
	l.perc[kShaker] = place(kShaker, 0);
	// Both are placed before either is moved, so VARY on one doesn't
	// rearrange the other
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		int p = kPercParent[slot];
		uint32_t taken = slot == kHandLo ? l.perc[kBell] : slot == kBell ? l.perc[kHandLo] : 0;
		l.perc[slot] = jitterHits(l.full[p], l.perc[slot], blocked[p] | taken, s.jitter, effectiveEuclideanDraws()[slot]);
	}
	// A held HAND LO or BELL has its own hits: the other makes room for
	// those, if its loop is the same length. Nothing moves while they are
	// where the live ones would be, so freezing one changes nothing.
	for (int slot : {int(kHandLo), int(kBell)}) {
		const HeldChannel& h = held_[kNumParts + (slot == kHandLo ? kBell : kHandLo)];
		if (!h.held || !h.euclidean || h.full != l.full[0])
			continue;
		uint32_t taken = 0;
		for (int k = 0; k < h.full; k++)
			if (h.triggers & (uint32_t(1) << wrap(k + h.pos - l.pos[0], h.full)))
				taken |= uint32_t(1) << k;
		l.perc[slot] = stepAside(l.full[0], l.perc[slot], blocked[0], taken);
	}
	for (int slot = 0; slot < kNumPercOutputs; slot++)
		l.yield[slot] = interplay > 100 ? shareOfHits(l.perc[slot], interplay - 100) : 0;
}

void Engine::evalHeld(int channel, uint8_t step, int offset, StepOutput& out) const {
	const HeldChannel& h = held_[channel];
	const uint8_t bit = 1 << channel;
	if (!h.euclidean) {
		if (h.triggers & (uint32_t(1) << step))
			out.triggers |= bit;
		if (h.accents & (uint32_t(1) << step))
			out.accents |= bit;
		return;
	}
	if (step & 1)
		return;
	int p = wrap(h.pos + offset, h.full) % h.length;
	bool fires = h.triggers & (uint32_t(1) << p);
	if (fires && (h.yield & (uint32_t(1) << p)))
		for (int i = 0; i < kNumParts; i++)
			if (h.ksh[i] & (uint32_t(1) << wrap(h.kshPos[i] + offset, h.kshLength[i])))
				fires = false;
	if (fires)
		out.triggers |= bit;
	if (channel < kNumParts && p == 0)
		out.accents |= bit;
}

void Engine::evalMap(uint8_t step, int offset, const Settings& s, StepOutput& out) const {
	evalDrums(step, s, effectiveTuning(), effectivePerturbation(), out);
	for (int c = 0; c < kNumParts; c++) {
		if (!held_[c].held)
			continue;
		out.triggers &= ~(1 << c);
		out.accents &= ~(1 << c);
		evalHeld(c, step, offset, out);
	}
	uint8_t heldPerc = 0;
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		if (!held_[kNumParts + slot].held)
			continue;
		heldPerc |= 1 << slot;
		evalHeld(kNumParts + slot, step, offset, out);
	}
	evalPercussion(step, s, effectiveTuning(), effectiveJitter(), heldPerc, out);
}

void Engine::evalEuclidean(uint8_t step, int offset, const EuclideanLoops& l, StepOutput& out) const {
	// Sixteenth notes only; a channel held in map mode keeps its 32nds
	const bool sixteenth = !(step & 1);
	for (int c = 0; c < kNumParts; c++) {
		if (held_[c].held) {
			evalHeld(c, step, offset, out);
		} else if (sixteenth) {
			int p = wrap(l.pos[c] + offset, l.full[c]) % l.length[c];
			if (l.ksh[c] & (uint32_t(1) << p))
				out.triggers |= 1 << c;
			if (p == 0)
				out.accents |= 1 << c;
		}
	}
	const bool ksh = out.triggers & 0x07;
	for (int slot = 0; slot < kNumPercOutputs; slot++) {
		if (held_[kNumParts + slot].held) {
			evalHeld(kNumParts + slot, step, offset, out);
		} else if (sixteenth) {
			int i = kPercParent[slot];
			uint32_t bit = uint32_t(1) << wrap(l.pos[i] + offset, l.full[i]);
			if ((l.perc[slot] & bit) && !((l.yield[slot] & bit) && ksh))
				out.triggers |= 1 << (kNumParts + slot);
		}
	}
}

void Engine::setChannelFreeze(int channel, bool on, const Settings& live) {
	if (channel < 0 || channel >= kNumChannels)
		return;
	HeldChannel& h = held_[channel];
	if (h.held) {
		h.releasePending = !on;
		if (!waitForBar_)
			releaseChannels();
		return;
	}
	if (!on)
		return;
	// What the channel is playing now, the other held channels included
	const Settings& s = effective(live);
	HeldChannel n;
	n.held = true;
	n.euclidean = s.euclidean;
	if (s.euclidean) {
		EuclideanLoops l;
		buildLoops(s, l);
		if (channel < kNumParts) {
			n.length = l.length[channel];
			n.full = l.full[channel];
			n.pos = l.pos[channel];
			n.triggers = l.ksh[channel];
		} else {
			int slot = channel - kNumParts;
			int i = kPercParent[slot];
			n.length = n.full = l.full[i];
			n.pos = l.pos[i];
			n.triggers = l.perc[slot];
			n.yield = l.yield[slot];
			for (int p = 0; p < kNumParts; p++) {
				n.ksh[p] = l.ksh[p];
				n.kshLength[p] = l.length[p];
				n.kshPos[p] = l.pos[p] % l.length[p];
			}
		}
	} else {
		Preview p;
		preview(live, p);
		for (int k = 0; k < kStepsPerPattern; k++) {
			if (p.triggers[k] & (1 << channel))
				n.triggers |= uint32_t(1) << k;
			if (p.accents[k] & (1 << channel))
				n.accents |= uint32_t(1) << k;
		}
	}
	h = n;
	freezeVersion_++;
}

// Under the main FREEZE nothing changes, so releases wait for it.
void Engine::releaseChannels() {
	if (frozen_)
		return;
	for (HeldChannel& h : held_) {
		if (h.held && h.releasePending) {
			h = HeldChannel();
			freezeVersion_++;
		}
	}
}

void Engine::restoreChannel(int channel, const HeldChannel& h) {
	if (channel < 0 || channel >= kNumChannels)
		return;
	HeldChannel n = h;
	if (n.length < 1 || n.length > 32 || n.full < n.length || n.full > 32 || n.full % n.length)
		n = HeldChannel();
	n.pos = 0;
	for (int i = 0; i < kNumParts; i++) {
		n.kshPos[i] = 0;
		if (n.kshLength[i] < 1 || n.kshLength[i] > 32) {
			n.kshLength[i] = 1;
			n.ksh[i] = 0;
		}
	}
	n.releasePending = false;
	held_[channel] = n;
	freezeVersion_++;
}

uint8_t Engine::heldChannels() const {
	uint8_t m = 0;
	for (int c = 0; c < kNumChannels; c++)
		m |= held_[c].held << c;
	return m;
}

uint8_t Engine::releasingChannels() const {
	uint8_t m = 0;
	for (int c = 0; c < kNumChannels; c++)
		m |= (held_[c].held && held_[c].releasePending) << c;
	return m;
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
		for (int k = 0; k < 16; k++) {
			frozenState_.jitter[slot][k] = jitter_[slot][k];
			frozenState_.euclideanDraws[slot][k] = euclideanDraws_[slot][k];
		}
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
	EuclideanLoops loops;
	if (s.euclidean)
		buildLoops(s, loops);
	// Sixteenths from the loops' positions (the next even step's) to step k
	const int next = (step_ + 1) >> 1;
	for (uint8_t k = 0; k < kStepsPerPattern; k++) {
		StepOutput o = {true, 0, 0};
		const int offset = (k >> 1) - next;
		if (s.euclidean)
			evalEuclidean(k, offset, loops, o);
		else
			evalMap(k, offset, s, o);
		out.triggers[k] = o.triggers;
		out.accents[k] = o.accents;
	}
}

}  // namespace descartes
