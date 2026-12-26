#include "StepSequence.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace shapes {

namespace {

constexpr float kSetGap = 0.005f;

float clampV(double v) {
	return (float) std::clamp(v, -10.0, 10.0);
}

// Index of the set entry nearest v; the set must not be empty
int nearestIndex(const StepSequence& s, float v) {
	int best = 0;
	float bestD = std::fabs(s.set[0] - v);
	for (int i = 1; i < s.setCount; i++) {
		float d = std::fabs(s.set[i] - v);
		if (d < bestD) {
			bestD = d;
			best = i;
		}
	}
	return best;
}

}  // namespace

void addToSet(StepSequence& s, float v) {
	if (s.setCount >= kMaxSet)
		return;
	int at = 0;
	while (at < s.setCount && s.set[at] < v)
		at++;
	if (at > 0 && v - s.set[at - 1] < kSetGap)
		return;
	if (at < s.setCount && s.set[at] - v < kSetGap)
		return;
	for (int i = s.setCount; i > at; i--)
		s.set[i] = s.set[i - 1];
	s.set[at] = v;
	s.setCount++;
}

StepSequence defaultSequence() {
	StepSequence s;
	s.count = 8;
	for (int i = 0; i < s.count; i++)
		s.durations[i] = (float) (60.0 / (4.0 * s.tempoBpm));
	resetMatchingSet(s);
	return s;
}

void resetMatchingSet(StepSequence& s) {
	s.setCount = 0;
	for (int i = 0; i < s.count; i++)
		addToSet(s, s.values[i]);
}

float quantizeSemitone(float v) {
	return (float) (std::round(v * 12.0) / 12.0);
}

float nudge(const StepSequence& s, float v, int dir, EditMode mode) {
	const double up = dir >= 0 ? 1.0 : -1.0;
	switch (mode) {
		case EditMode::Continuous:
			return clampV(v + up * 0.01);
		case EditMode::Chromatic: {
			// The epsilon keeps a value sitting on a semitone from counting as just off it
			double st = v * 12.0;
			double n = up > 0 ? std::floor(st + 1e-4) + 1.0 : std::ceil(st - 1e-4) - 1.0;
			return clampV(n / 12.0);
		}
		case EditMode::Matching: {
			const float eps = 1e-4f;
			if (up > 0) {
				for (int i = 0; i < s.setCount; i++)
					if (s.set[i] > v + eps)
						return clampV(s.set[i]);
			}
			else {
				for (int i = s.setCount - 1; i >= 0; i--)
					if (s.set[i] < v - eps)
						return clampV(s.set[i]);
			}
			return v;
		}
	}
	return v;
}

float valueForKnob(const StepSequence& s, double knob, EditMode mode, double lo, double hi) {
	knob = std::clamp(knob, 0.0, 1.0);
	switch (mode) {
		case EditMode::Continuous:
			return clampV(lo + knob * (hi - lo));
		case EditMode::Chromatic:
			return clampV(std::clamp((double) quantizeSemitone(clampV(lo + knob * (hi - lo))), lo, hi));
		case EditMode::Matching: {
			if (s.setCount == 0)
				return 0.f;
			long idx = std::lround(knob * (s.setCount - 1));
			return clampV(s.set[std::clamp(idx, 0L, (long) s.setCount - 1)]);
		}
	}
	return 0.f;
}

double knobForValue(const StepSequence& s, float v, EditMode mode, double lo, double hi) {
	if (mode == EditMode::Matching) {
		if (s.setCount < 2)
			return 0.5;
		return (double) nearestIndex(s, v) / (s.setCount - 1);
	}
	if (hi <= lo)
		return 0.5;
	return std::clamp((v - lo) / (hi - lo), 0.0, 1.0);
}

void setStep(StepSequence& s, int i, float v, EditMode mode) {
	if (i < 0 || i >= s.count)
		return;
	v = clampV(v);
	s.values[i] = v;
	if (mode != EditMode::Matching)
		addToSet(s, v);
}

void rotate(StepSequence& s, int dir, int span) {
	int n = span > 0 && span < s.count ? span : s.count;
	if (n < 2)
		return;
	if (dir < 0) {
		float v = s.values[0], d = s.durations[0];
		bool t = s.trigOff[0];
		for (int i = 0; i < n - 1; i++) {
			s.values[i] = s.values[i + 1];
			s.durations[i] = s.durations[i + 1];
			s.trigOff[i] = s.trigOff[i + 1];
		}
		s.values[n - 1] = v;
		s.durations[n - 1] = d;
		s.trigOff[n - 1] = t;
	}
	else {
		float v = s.values[n - 1], d = s.durations[n - 1];
		bool t = s.trigOff[n - 1];
		for (int i = n - 1; i > 0; i--) {
			s.values[i] = s.values[i - 1];
			s.durations[i] = s.durations[i - 1];
			s.trigOff[i] = s.trigOff[i - 1];
		}
		s.values[0] = v;
		s.durations[0] = d;
		s.trigOff[0] = t;
	}
}

void toggleTrig(StepSequence& s, int i) {
	if (i < 0 || i >= s.count)
		return;
	s.trigOff[i] = !s.trigOff[i];
	s.trigRow = true;
}

bool anyTrigOff(const StepSequence& s) {
	int n = std::min(std::max(s.count, 0), kMaxSteps);
	for (int i = 0; i < n; i++)
		if (s.trigOff[i])
			return true;
	return false;
}

bool sameSequence(const StepSequence& a, const StepSequence& b) {
	if (a.count != b.count || a.setCount != b.setCount || a.tempoBpm != b.tempoBpm || a.refBpm != b.refBpm || a.swing != b.swing
	    || a.grid != b.grid || a.trigRow != b.trigRow)
		return false;
	int n = std::clamp(a.count, 0, kMaxSteps);
	for (int i = 0; i < n; i++)
		if (a.values[i] != b.values[i] || a.durations[i] != b.durations[i] || a.trigOff[i] != b.trigOff[i])
			return false;
	int m = std::clamp(a.setCount, 0, kMaxSet);
	for (int i = 0; i < m; i++)
		if (a.set[i] != b.set[i])
			return false;
	return true;
}

void truncateAfter(StepSequence& s, int i) {
	if (i < 0 || i + 1 >= s.count)
		return;
	s.count = i + 1;
}

void editWindow(const StepSequence& s, double width, double lo, double hi, double& wLo, double& wHi) {
	wLo = lo;
	wHi = hi;
	if (width <= 0.0 || s.count <= 0 || hi <= lo)
		return;
	double sLo = s.values[0], sHi = s.values[0];
	for (int i = 1; i < s.count; i++) {
		sLo = std::min(sLo, (double) s.values[i]);
		sHi = std::max(sHi, (double) s.values[i]);
	}
	double w = std::max(width, sHi - sLo);
	if (w >= hi - lo)
		return;
	double a = 0.5 * (sLo + sHi) - 0.5 * w;
	a = std::clamp(a, lo, hi - w);
	wLo = a;
	wHi = a + w;
}

void cuckooWindow(double range, double base, double lo, double hi, double& wLo, double& wHi) {
	double span = std::max(hi - lo, 0.0);
	double r = std::clamp(range, 0.0, 1.0) * span;
	wLo = lo + std::clamp(base, 0.0, 1.0) * (span - r);
	wHi = wLo + r;
}

void cuckooPitchWindow(double range, double base, double lo, double hi, double& wLo, double& wHi) {
	// In semitones from 0 V
	double floor = std::ceil(lo * 12.0 - 1e-6), top = std::min(std::floor(hi * 12.0 + 1e-6), 48.0);
	double b0 = std::max(-36.0, floor), b1 = std::max(b0, std::min(12.0, top));
	double bottom = std::round(b0 + std::clamp(base, 0.0, 1.0) * (b1 - b0));
	double r = std::round(std::clamp(range, 0.0, 1.0) * kCuckooPitchSpan);
	wLo = bottom / 12.0;
	wHi = std::max(bottom, std::min(bottom + r, top)) / 12.0;
}

namespace {

// splitmix64: small, seedable and the same on every platform
struct Rng {
	uint64_t x;
	uint64_t next() {
		uint64_t z = (x += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		return z ^ (z >> 31);
	}
	// 0 <= u < 1
	double unit() {
		return (next() >> 11) * (1.0 / 9007199254740992.0);
	}
	int below(int n) {
		return std::min((int) (unit() * n), n - 1);
	}
};

}  // namespace

bool randomizeSteps(StepSequence& s, int length, double wLo, double wHi, EditMode mode, uint64_t seed) {
	if (s.count <= 0)
		return false;
	if (length > 0 && length < s.count)
		s.count = length;
	if (wHi < wLo)
		std::swap(wLo, wHi);
	Rng rng{seed};
	double mid = 0.5 * (wLo + wHi);
	if (mode == EditMode::Matching && s.setCount > 0) {
		int first = 0;
		while (first < s.setCount && s.set[first] < wLo - 1e-6)
			first++;
		int last = first;
		while (last < s.setCount && s.set[last] <= wHi + 1e-6)
			last++;
		int inside = last - first;
		float nearest = s.set[nearestIndex(s, (float) mid)];
		for (int i = 0; i < s.count; i++)
			s.values[i] = inside > 0 ? s.set[first + rng.below(inside)] : nearest;
		return true;
	}
	if (mode == EditMode::Chromatic) {
		int k0 = (int) std::ceil(wLo * 12.0 - 1e-6), k1 = (int) std::floor(wHi * 12.0 + 1e-6);
		for (int i = 0; i < s.count; i++) {
			int k = k1 >= k0 ? k0 + rng.below(k1 - k0 + 1) : (int) std::lround(mid * 12.0);
			s.values[i] = clampV(k / 12.0);
		}
	}
	else {
		for (int i = 0; i < s.count; i++)
			s.values[i] = clampV(wLo + rng.unit() * (wHi - wLo));
	}
	resetMatchingSet(s);
	return true;
}

namespace {

// At full BIAS the fifth of the window nearest the end gets about 80% of the steps
constexpr double kBiasDepth = 8.0;
constexpr double kSemitoneSlack = 1e-6;

bool inScale(int semitone, const PoolOptions& o) {
	int degree = ((semitone - o.root) % 12 + 12) % 12;
	return !o.scale || (o.scale >> degree & 1);
}

// Entries of the matching set inside the window: first to last - 1
void setInside(const float* set, int setCount, double wLo, double wHi, int& first, int& last) {
	first = 0;
	while (first < setCount && set[first] < wLo - kSemitoneSlack)
		first++;
	last = first;
	while (last < setCount && set[last] <= wHi + kSemitoneSlack)
		last++;
}

bool anyVoltage(int setCount, EditMode mode, const PoolOptions& o) {
	if (mode == EditMode::Matching)
		return setCount <= 0;
	return mode == EditMode::Continuous && !o.scale;
}

}  // namespace

int poolSize(const float* set, int setCount, double wLo, double wHi, EditMode mode, const PoolOptions& o) {
	if (anyVoltage(setCount, mode, o))
		return std::clamp((int) std::lround((wHi - wLo) * 12.0) + 1, 1, kMaxPool);
	int n = 0;
	if (mode == EditMode::Matching) {
		int first, last;
		setInside(set, setCount, wLo, wHi, first, last);
		n = last - first;
	}
	else {
		int k1 = (int) std::floor(wHi * 12.0 + kSemitoneSlack);
		for (int k = (int) std::ceil(wLo * 12.0 - kSemitoneSlack); k <= k1; k++)
			n += inScale(k, o);
	}
	return std::clamp(n, 1, kMaxPool);
}

int poolPicks(double notes, int size) {
	return 1 + (int) std::lround(std::clamp(notes, 0.0, 1.0) * (std::max(size, 1) - 1));
}

double biasWeight(double bias, double x) {
	bias = std::clamp(bias, -1.0, 1.0);
	x = std::clamp(x, 0.0, 1.0);
	return std::exp(-kBiasDepth * std::fabs(bias) * (bias < 0.0 ? x : 1.0 - x));
}

void makePool(NotePool& p, const float* set, int setCount, double wLo, double wHi, EditMode mode, const PoolOptions& o, uint32_t seed) {
	if (wHi < wLo)
		std::swap(wLo, wHi);
	Rng rng{seed};
	p.lo = wLo;
	p.hi = wHi;
	p.continuous = anyVoltage(setCount, mode, o);
	p.count = poolSize(set, setCount, wLo, wHi, mode, o);
	p.picked = mode == EditMode::Matching && !p.continuous ? p.count : poolPicks(o.notes, p.count);
	if (p.continuous) {
		int n = p.listed();
		for (int i = 0; i < n; i++) {
			double x = o.spread ? (i + rng.unit()) / n : rng.unit();
			p.values[i] = clampV(wLo + x * (wHi - wLo));
			p.use[i] = true;
		}
		std::sort(p.values, p.values + n);
		return;
	}
	double mid = 0.5 * (wLo + wHi);
	int n = 0;
	if (mode == EditMode::Matching) {
		int first, last;
		setInside(set, setCount, wLo, wHi, first, last);
		for (int i = first; i < last && n < kMaxPool; i++)
			p.values[n++] = set[i];
		if (n == 0) {
			p.values[n++] = *std::min_element(set, set + setCount, [mid](float a, float b) {
				return std::fabs(a - mid) < std::fabs(b - mid);
			});
		}
	}
	else {
		int k1 = (int) std::floor(wHi * 12.0 + kSemitoneSlack);
		for (int k = (int) std::ceil(wLo * 12.0 - kSemitoneSlack); k <= k1 && n < kMaxPool; k++)
			if (inScale(k, o))
				p.values[n++] = clampV(k / 12.0);
		if (n == 0) {
			// Every scale has a note within an octave
			int m = (int) std::lround(mid * 12.0), best = m;
			for (int d = 0; d < 12; d++) {
				if (inScale(m + d, o) || inScale(m - d, o)) {
					best = inScale(m + d, o) ? m + d : m - d;
					break;
				}
			}
			p.values[n++] = clampV(best / 12.0);
		}
	}
	std::fill(p.use, p.use + n, false);
	if (o.spread) {
		// One from each of picked runs of neighbors, as near equal as they go
		for (int i = 0; i < p.picked; i++) {
			int from = i * n / p.picked, to = (i + 1) * n / p.picked;
			p.use[from + rng.below(to - from)] = true;
		}
	}
	else {
		// Every set of picked values equally likely
		int left = p.picked;
		for (int i = 0; i < n && left > 0; i++) {
			if (rng.unit() * (n - i) < left) {
				p.use[i] = true;
				left--;
			}
		}
	}
}

bool randomizeFromPool(StepSequence& s, double wLo, double wHi, EditMode mode, const PoolOptions& o, uint32_t poolSeed, uint64_t seed) {
	if (o.plain() || (mode == EditMode::Matching && o.bias == 0.0))
		return randomizeSteps(s, 0, wLo, wHi, mode, seed);
	if (s.count <= 0)
		return false;
	NotePool p;
	makePool(p, s.set, s.setCount, wLo, wHi, mode, o, poolSeed);
	Rng rng{seed};
	double width = p.hi - p.lo;
	if (p.listed() == 0) {
		// Any voltage, spread as biasWeight says: its running total, turned round
		double q = kBiasDepth * std::clamp(o.bias, -1.0, 1.0);
		for (int i = 0; i < s.count; i++) {
			double u = rng.unit();
			double x = std::fabs(q) < 1e-6 ? u : std::log1p(u * std::expm1(q)) / q;
			s.values[i] = clampV(p.lo + std::clamp(x, 0.0, 1.0) * width);
		}
	}
	else {
		// The picked values, moved to the front, with the running total of
		// their weights
		float totals[kMaxPool], total = 0.f;
		int n = 0;
		for (int i = 0; i < p.listed(); i++) {
			if (!p.use[i])
				continue;
			total += (float) biasWeight(o.bias, width > 0.0 ? (p.values[i] - p.lo) / width : 0.0);
			p.values[n] = p.values[i];
			totals[n++] = total;
		}
		for (int i = 0; i < s.count; i++) {
			int at = (int) (std::upper_bound(totals, totals + n, (float) (rng.unit() * total)) - totals);
			s.values[i] = p.values[std::min(at, n - 1)];
		}
	}
	// Matching keeps its set
	if (mode != EditMode::Matching || p.continuous)
		resetMatchingSet(s);
	return true;
}

bool doubleSteps(StepSequence& s, int length) {
	int n = s.count;
	if (length > 0 && length < n)
		n = length;
	if (n <= 0 || 2 * n > kMaxSteps)
		return false;
	for (int i = 0; i < n; i++) {
		s.values[n + i] = s.values[i];
		s.durations[n + i] = s.durations[i];
		s.trigOff[n + i] = s.trigOff[i];
	}
	for (int i = 2 * n; i < kMaxSteps; i++)
		s.trigOff[i] = false;
	s.count = 2 * n;
	return true;
}

bool padSteps(StepSequence& s, int count) {
	count = std::min(count, kMaxSteps);
	int n = s.count;
	if (n >= count)
		return false;
	float d = (float) (60.0 / (4.0 * s.tempoBpm));
	if (n > 0) {
		float sorted[kMaxSteps];
		std::copy(s.durations, s.durations + n, sorted);
		std::nth_element(sorted, sorted + n / 2, sorted + n);
		d = sorted[n / 2];
	}
	for (int i = n; i < count; i++) {
		s.values[i] = 0.f;
		s.durations[i] = d;
		s.trigOff[i] = false;
	}
	s.count = count;
	return true;
}

int noteName(float v, char* out, size_t n) {
	static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	long cents = std::lround((double) v * 1200.0);
	long semis = std::lround(cents / 100.0);
	long rem = cents - semis * 100;
	long oct = (long) std::floor(semis / 12.0);
	int name = (int) (semis - oct * 12);
	return snprintf(out, n, "%s%ld %c%ldc", names[name], oct + 4, rem < 0 ? '-' : '+', std::labs(rem));
}

void Pickup::disarm() {
	side = 0;
	caught = false;
}

bool Pickup::update(double knob, double target) {
	if (caught)
		return true;
	double d = knob - target;
	if (std::fabs(d) <= kPickupTolerance)
		return caught = true;
	int now = d < 0 ? -1 : 1;
	if (side == 0)
		side = now;
	else if (now != side)
		caught = true;
	return caught;
}

}  // namespace shapes
