#include "StepSequence.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace shapes {

namespace {

constexpr float kSetGap = 0.005f;
constexpr double kPickupTolerance = 0.005;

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
