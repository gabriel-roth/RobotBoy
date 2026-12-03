#include "StepSequence.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace shapes {

namespace {

constexpr float kSetGap = 0.005f;
constexpr double kDeadband = 0.02;
constexpr double kMoveThreshold = 0.002;
// The least room a hold gets, so a knob near its end still edits
constexpr double kMinRoom = 0.02;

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

// Distance for t turns of a hold with room turns left: rate per turn at
// first, then a cubic on top so that t == room covers limit
double reach(double t, double room, double rate, double limit) {
	double lin = rate * t;
	double excess = limit - rate * room;
	if (excess <= 0.0)
		return lin;
	double u = t / room;
	return lin + excess * u * u * u;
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

float relativeEdit(const StepSequence& s, float base, double turns, double room, EditMode mode) {
	double sign = turns < 0.0 ? -1.0 : 1.0;
	double t = std::fabs(turns);
	room = std::max(room, kMinRoom);
	double b = clampV(base);
	switch (mode) {
		case EditMode::Continuous:
		case EditMode::Chromatic: {
			double limit = sign > 0.0 ? 10.0 - b : b + 10.0;
			float v = clampV(b + sign * reach(t, room, 2.0, limit));
			return mode == EditMode::Chromatic ? clampV(quantizeSemitone(v)) : v;
		}
		case EditMode::Matching: {
			if (s.setCount == 0)
				return clampV(base);
			long idx0 = nearestIndex(s, base);
			double limit = (double) (sign > 0.0 ? s.setCount - 1 - idx0 : idx0);
			long idx = idx0 + (long) sign * std::lround(reach(t, room, 24.0, limit));
			idx = std::clamp(idx, 0L, (long) s.setCount - 1);
			return clampV(s.set[idx]);
		}
	}
	return base;
}

void setStep(StepSequence& s, int i, float v, EditMode mode) {
	if (i < 0 || i >= s.count)
		return;
	v = clampV(v);
	s.values[i] = v;
	if (mode != EditMode::Matching)
		addToSet(s, v);
}

void rotate(StepSequence& s, int dir) {
	int n = s.count;
	if (n < 2)
		return;
	if (dir < 0) {
		float v = s.values[0], d = s.durations[0];
		for (int i = 0; i < n - 1; i++) {
			s.values[i] = s.values[i + 1];
			s.durations[i] = s.durations[i + 1];
		}
		s.values[n - 1] = v;
		s.durations[n - 1] = d;
	}
	else {
		float v = s.values[n - 1], d = s.durations[n - 1];
		for (int i = n - 1; i > 0; i--) {
			s.values[i] = s.values[i - 1];
			s.durations[i] = s.durations[i - 1];
		}
		s.values[0] = v;
		s.durations[0] = d;
	}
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
	}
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

void EditKnob::reference(double knob) {
	ref = knob;
	lastWrite = knob;
	held = false;
	moved = false;
}

bool EditKnob::update(double knob, double& turns) {
	double d = knob - ref;
	if (!held) {
		if (std::fabs(d) <= kDeadband)
			return false;
		held = true;
		sign = d < 0 ? -1.0 : 1.0;
		double r = std::clamp(ref, 0.0, 1.0);
		room = std::max((sign > 0 ? 1.0 - r : r) - kDeadband, kMinRoom);
		moved = true;  // the first write is always due
		turns = d - sign * kDeadband;
		return true;
	}
	turns = d - sign * kDeadband;
	moved = std::fabs(knob - lastWrite) > kMoveThreshold;
	return true;
}

void EditKnob::wrote(double knob) {
	lastWrite = knob;
}

}  // namespace shapes
