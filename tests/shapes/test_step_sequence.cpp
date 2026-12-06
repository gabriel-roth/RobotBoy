// Mockingbird step sequence model: matching set, nudges, relative edits, rotation, note names
#include "shapes/StepSequence.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <type_traits>

using namespace shapes;

static bool near(double a, double b, double eps = 1e-5) {
	return std::fabs(a - b) < eps;
}

static void podCopy() {
	static_assert(std::is_trivially_copyable_v<StepSequence>);
	StepSequence s;
	assert(s.empty());
	s.count = 1;
	assert(!s.empty());
}

static void matchingSetDedupes() {
	StepSequence s;
	float v[] = {0.f, 0.003f, 1.f, 1.f};
	s.count = 4;
	for (int i = 0; i < 4; i++)
		s.values[i] = v[i];
	resetMatchingSet(s);
	assert(s.setCount == 2);
	assert(near(s.set[0], 0) && near(s.set[1], 1));
}

static void nudgeContinuous() {
	StepSequence s;
	assert(near(nudge(s, 0.5f, 1, EditMode::Continuous), 0.51));
	assert(near(nudge(s, 0.5f, -1, EditMode::Continuous), 0.49));
	assert(nudge(s, 10.f, 1, EditMode::Continuous) == 10.f);
	assert(nudge(s, -10.f, -1, EditMode::Continuous) == -10.f);
}

static void nudgeChromatic() {
	StepSequence s;
	assert(near(nudge(s, 0.04f, 1, EditMode::Chromatic), 1.0 / 12));
	assert(near(nudge(s, 0.04f, -1, EditMode::Chromatic), 0));
	assert(near(nudge(s, 1.f / 12, 1, EditMode::Chromatic), 2.0 / 12));
	assert(near(nudge(s, 1.f / 12, -1, EditMode::Chromatic), 0));
}

static void nudgeMatching() {
	StepSequence s;
	s.setCount = 3;
	s.set[0] = 0;
	s.set[1] = 0.5f;
	s.set[2] = 1;
	assert(near(nudge(s, 0.5f, 1, EditMode::Matching), 1));
	assert(near(nudge(s, 0.5f, -1, EditMode::Matching), 0));
	assert(near(nudge(s, 1.f, 1, EditMode::Matching), 1));
	assert(near(nudge(s, 0.f, -1, EditMode::Matching), 0));
	assert(near(nudge(s, 0.2f, 1, EditMode::Matching), 0.5));
	StepSequence e;
	assert(near(nudge(e, 0.3f, 1, EditMode::Matching), 0.3));
}

// EDIT is absolute: the knob's travel spans +-10 V, or the matching set
static void knobMapping() {
	StepSequence s;
	for (int i = 0; i < 5; i++)
		s.set[i] = i * 0.5f;
	s.setCount = 5;
	assert(valueForKnob(s, 0.0, EditMode::Continuous) == -10.f);
	assert(valueForKnob(s, 1.0, EditMode::Continuous) == 10.f);
	assert(near(valueForKnob(s, 0.5, EditMode::Continuous), 0.0));
	assert(near(valueForKnob(s, 0.5 + 0.26 / 20.0, EditMode::Chromatic), 3.0 / 12.0));
	assert(valueForKnob(s, 1.5, EditMode::Continuous) == 10.f);
	assert(near(valueForKnob(s, 0.0, EditMode::Matching), 0.0));
	assert(near(valueForKnob(s, 1.0, EditMode::Matching), 2.0));
	assert(near(valueForKnob(s, 0.6, EditMode::Matching), 1.0));
	assert(near(knobForValue(s, 0.f, EditMode::Continuous), 0.5));
	assert(near(knobForValue(s, -10.f, EditMode::Chromatic), 0.0));
	assert(near(knobForValue(s, 1.f, EditMode::Matching), 0.5));
	// Not in the set: the nearest entry
	assert(near(knobForValue(s, 1.9f, EditMode::Matching), 1.0));
	// Round trips
	for (float v : {-9.5f, -1.f, 0.25f, 7.f})
		assert(near(valueForKnob(s, knobForValue(s, v, EditMode::Continuous), EditMode::Continuous), v, 1e-4));
	// A narrower range: the travel spans lo..hi; values outside sit at the ends
	assert(near(valueForKnob(s, 0.0, EditMode::Continuous, 0.0, 5.0), 0.0));
	assert(near(valueForKnob(s, 1.0, EditMode::Continuous, 0.0, 5.0), 5.0));
	assert(near(valueForKnob(s, 0.5, EditMode::Chromatic, -5.0, 5.0), 0.0));
	assert(near(knobForValue(s, -3.f, EditMode::Continuous, -5.0, 5.0), 0.2));
	assert(near(knobForValue(s, 7.f, EditMode::Continuous, 0.0, 5.0), 1.0));
	assert(near(knobForValue(s, -1.f, EditMode::Chromatic, 0.0, 10.0), 0.0));
	// Matching ignores the range
	assert(near(valueForKnob(s, 1.0, EditMode::Matching, 0.0, 1.0), 2.0));
	StepSequence e;
	assert(near(knobForValue(e, 3.f, EditMode::Matching), 0.5));
	assert(near(valueForKnob(e, 0.9, EditMode::Matching), 0.0));
}

// The knob takes over a step only once it passes through the step's value
static void pickupCatchesOnCrossing() {
	Pickup p;
	// Armed below the target: moving further away never catches
	assert(!p.update(0.2, 0.5));
	assert(!p.update(0.1, 0.5));
	assert(!p.update(0.45, 0.5));
	// Crossing catches, and it stays caught either way
	assert(p.update(0.55, 0.5));
	assert(p.update(0.1, 0.5));
	// Armed above, a jump past catches too
	p.disarm();
	assert(!p.update(0.9, 0.3));
	assert(p.update(0.1, 0.3));
	// Arriving within the tolerance catches without crossing
	p.disarm();
	assert(!p.update(0.2, 0.5));
	assert(p.update(0.499, 0.5));
	// Starting on the value catches at once
	p.disarm();
	assert(p.update(0.5, 0.5));
}

static void editAddsToSet() {
	StepSequence s;
	s.count = 2;
	setStep(s, 0, 7.f / 12, EditMode::Chromatic);
	assert(s.setCount == 1 && near(s.values[0], 7.0 / 12));
	setStep(s, 1, 0.3f, EditMode::Matching);
	assert(s.setCount == 1 && near(s.values[1], 0.3));
	setStep(s, 1, 0.3f, EditMode::Continuous);
	assert(s.setCount == 2 && s.set[0] < s.set[1]);
}

static void setStaysSortedAndBounded() {
	StepSequence s;
	for (int i = 0; i < kMaxSet + 20; i++)
		addToSet(s, (float) ((i * 37) % 600) * 0.01f - 3.f);
	assert(s.setCount <= kMaxSet);
	for (int i = 1; i < s.setCount; i++)
		assert(s.set[i] - s.set[i - 1] >= 0.005f - 1e-6f);
}

static void rotateBothWays() {
	StepSequence s;
	s.count = 4;
	for (int i = 0; i < 4; i++) {
		s.values[i] = (float) i;
		s.durations[i] = 0.1f * (i + 1);
	}
	rotate(s, -1);
	assert(s.values[0] == 1 && s.values[3] == 0);
	assert(near(s.durations[0], 0.2) && near(s.durations[3], 0.1));
	rotate(s, 1);
	for (int i = 0; i < 4; i++)
		assert(s.values[i] == (float) i && near(s.durations[i], 0.1 * (i + 1)));
	rotate(s, 1);
	assert(s.values[0] == 3 && s.values[1] == 0);
}

// SHIFT within LENGTH: only the first span steps turn
static void rotateWithinSpan() {
	StepSequence s;
	s.count = 6;
	for (int i = 0; i < 6; i++) {
		s.values[i] = (float) i;
		s.durations[i] = 0.1f * (i + 1);
	}
	s.trigOff[0] = true;
	rotate(s, -1, 4);
	assert(s.values[0] == 1 && s.values[2] == 3 && s.values[3] == 0);
	assert(near(s.durations[3], 0.1) && s.trigOff[3] && !s.trigOff[0]);
	assert(s.values[4] == 4 && s.values[5] == 5);
	rotate(s, 1, 4);
	for (int i = 0; i < 6; i++)
		assert(s.values[i] == (float) i);
	assert(s.trigOff[0]);
	rotate(s, 1, 4);
	assert(s.values[0] == 3 && s.values[3] == 2 && s.values[4] == 4);
	// A span of 1 turns nothing; 0 or past count turns them all
	rotate(s, 1, 1);
	assert(s.values[0] == 3 && s.values[1] == 0);
	rotate(s, -1, 0);
	assert(s.values[5] == 3 && s.values[0] == 0);
	rotate(s, 1, 99);
	assert(s.values[0] == 3);
}

static void truncate() {
	StepSequence s;
	s.count = 8;
	truncateAfter(s, 2);
	assert(s.count == 3);
	truncateAfter(s, 5);
	assert(s.count == 3);
}

static void noteNames() {
	char b[32];
	noteName(0.f, b, sizeof b);
	assert(!strcmp(b, "C4 +0c"));
	noteName(1.f / 12 + 0.0025f, b, sizeof b);
	assert(!strcmp(b, "C#4 +3c"));
	noteName(-1.f, b, sizeof b);
	assert(!strcmp(b, "C3 +0c"));
	noteName(-0.0025f, b, sizeof b);
	assert(!strcmp(b, "C4 -3c"));
	int n = noteName(9.f / 12, b, sizeof b);
	assert(!strcmp(b, "A4 +0c") && n == 6);
}

static void doubles() {
	StepSequence s;
	s.count = 5;
	for (int i = 0; i < 5; i++) {
		s.values[i] = (float) i;
		s.durations[i] = 0.1f * (i + 1);
	}
	StepSequence t = s;
	assert(doubleSteps(t, 3));
	assert(t.count == 6);
	for (int i = 0; i < 3; i++)
		assert(t.values[i] == i && t.values[i + 3] == i && t.durations[i + 3] == s.durations[i]);
	t = s;
	assert(doubleSteps(t, 0) && t.count == 10 && t.values[9] == 4.f);
	StepSequence big;
	big.count = kMaxSteps / 2;
	assert(doubleSteps(big, 0) && big.count == kMaxSteps);
	big.count = kMaxSteps / 2 + 1;
	StepSequence before = big;
	assert(!doubleSteps(big, 0) && big.count == before.count);
	assert(doubleSteps(big, kMaxSteps / 2) && big.count == kMaxSteps);
	StepSequence empty;
	assert(!doubleSteps(empty, 0));
}

// A new module starts with eight 0 V sixteenth steps at 120 BPM
static void startingSequence() {
	StepSequence s = defaultSequence();
	assert(s.count == 8);
	for (int i = 0; i < 8; i++) {
		assert(s.values[i] == 0.f);
		assert(near(s.durations[i], 0.125));
	}
	assert(s.setCount == 1 && s.set[0] == 0.f);
	assert(s.grid && near(s.tempoBpm, 120.0));
}

static void trigFlags() {
	StepSequence s;
	s.count = 5;
	for (int i = 0; i < 5; i++)
		s.values[i] = (float) i;
	assert(!s.trigRow && !anyTrigOff(s));
	toggleTrig(s, 1);
	assert(s.trigOff[1] && s.trigRow && anyTrigOff(s));
	toggleTrig(s, 1);
	assert(!s.trigOff[1] && s.trigRow && !anyTrigOff(s));
	StepSequence u;
	u.count = 3;
	toggleTrig(u, 3);
	toggleTrig(u, -1);
	assert(!u.trigRow && !u.trigOff[3]);
	// rotate carries the flag with its step
	toggleTrig(s, 1);
	rotate(s, -1);
	assert(s.values[0] == 1.f && s.trigOff[0] && !s.trigOff[1]);
	rotate(s, 1);
	assert(s.values[1] == 1.f && s.trigOff[1] && !s.trigOff[0]);
	rotate(s, 1);
	rotate(s, 1);
	rotate(s, 1);
	assert(s.values[4] == 1.f && s.trigOff[4]);
	rotate(s, -1);
	rotate(s, -1);
	rotate(s, -1);
	// double copies the first LENGTH steps' flags and clears the rest
	StepSequence d;
	d.count = 5;
	d.trigOff[1] = true;
	d.trigOff[4] = true;
	assert(doubleSteps(d, 3));
	assert(d.count == 6 && d.trigOff[1] && d.trigOff[4] && !d.trigOff[3] && !d.trigOff[5]);
	for (int i = 6; i < kMaxSteps; i++)
		assert(!d.trigOff[i]);
	// truncate keeps the kept steps' flags
	truncateAfter(d, 4);
	assert(d.count == 5 && d.trigOff[1] && d.trigOff[4]);
	// a fresh sequence has every trigger on
	StepSequence z = defaultSequence();
	assert(!anyTrigOff(z) && !z.trigRow);
}

// History sees a STEP TRIG press: a toggle alone is a change
static void historySeesTrigToggle() {
	StepSequence a = defaultSequence();
	StepSequence b = a;
	assert(sameSequence(a, b));
	toggleTrig(b, 2);
	assert(!sameSequence(a, b));
	toggleTrig(b, 2);  // back on, but the dots row now shows
	assert(!sameSequence(a, b));
}

int main() {
	historySeesTrigToggle();
	trigFlags();
	startingSequence();
	doubles();
	podCopy();
	matchingSetDedupes();
	nudgeContinuous();
	nudgeChromatic();
	nudgeMatching();
	knobMapping();
	pickupCatchesOnCrossing();
	editAddsToSet();
	setStaysSortedAndBounded();
	rotateBothWays();
	rotateWithinSpan();
	truncate();
	noteNames();
	printf("test_step_sequence: ok\n");
	return 0;
}
