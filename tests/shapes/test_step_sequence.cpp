// Mockingbird step sequence model: matching set, nudges, relative edits, rotation, note names
#include "shapes/StepSequence.hpp"
#include <algorithm>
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

// Cuckoo: RANGE spans the whole Range, BASE the room left above the floor
static void cuckooWindows() {
	double a, b;
	cuckooWindow(0.5, 0.0, -5, 5, a, b);
	assert(near(a, -5) && near(b, 0));
	cuckooWindow(0.5, 1.0, -5, 5, a, b);
	assert(near(a, 0) && near(b, 5));
	cuckooWindow(1.0, 0.7, 0, 10, a, b);
	assert(near(a, 0) && near(b, 10));
	cuckooWindow(0.0, 1.0, 0, 10, a, b);
	assert(near(a, 10) && near(b, 10));
	cuckooWindow(0.25, 0.5, -10, 10, a, b);
	assert(near(a, -2.5) && near(b, 2.5));
	// Out-of-travel knobs clamp
	cuckooWindow(2.0, -1.0, 0, 5, a, b);
	assert(near(a, 0) && near(b, 5));
}

// With the pitch limits: 0-6 octaves from C1-C5, up to C8, in semitones
static void cuckooPitchWindows() {
	double a, b;
	cuckooPitchWindow(0.0, 0.0, -5, 5, a, b);
	assert(near(a, -3) && near(b, -3));
	cuckooPitchWindow(1.0, 0.0, -5, 5, a, b);
	assert(near(a, -3) && near(b, 3));
	// The top stops at C8
	cuckooPitchWindow(1.0, 1.0, -10, 10, a, b);
	assert(near(a, 1) && near(b, 4));
	// The defaults: one octave from C3
	cuckooPitchWindow(1.0 / 6.0, 0.5, -5, 5, a, b);
	assert(near(a, -1) && near(b, 0));
	// BASE stays put as RANGE turns
	cuckooPitchWindow(0.5, 0.5, -10, 10, a, b);
	assert(near(a, -1) && near(b, 2));
	// Whole semitones anywhere on the travel
	for (int i = 0; i <= 100; i++) {
		cuckooPitchWindow(i / 100.0, 1.0 - i / 100.0, -5, 5, a, b);
		assert(near(a * 12, std::round(a * 12)) && near(b * 12, std::round(b * 12)));
	}
	// Mockingbird's 0-5 V Range: BASE runs from C4
	cuckooPitchWindow(0.0, 0.0, 0, 5, a, b);
	assert(near(a, 0) && near(b, 0));
	cuckooPitchWindow(1.0, 1.0, 0, 5, a, b);
	assert(near(a, 1) && near(b, 4));
	// Out-of-travel knobs clamp
	cuckooPitchWindow(2.0, -1.0, -5, 5, a, b);
	assert(near(a, -3) && near(b, 3));
}

static StepSequence rhythmic(int n) {
	StepSequence s;
	s.count = n;
	for (int i = 0; i < n; i++) {
		s.values[i] = 3.f;
		s.durations[i] = 0.1f * (i + 1);
		s.trigOff[i] = i % 3 == 0;
	}
	s.trigRow = true;
	s.tempoBpm = 97.0;
	resetMatchingSet(s);
	return s;
}

static void cuckooKeepsRhythmAndLength() {
	StepSequence s = rhythmic(16);
	assert(randomizeSteps(s, 6, -1.0, 1.0, EditMode::Continuous, 1234));
	assert(s.count == 6);
	for (int i = 0; i < 6; i++) {
		assert(near(s.durations[i], 0.1 * (i + 1)));
		assert(s.trigOff[i] == (i % 3 == 0));
		assert(s.values[i] >= -1.f && s.values[i] <= 1.f);
	}
	assert(s.trigRow && s.tempoBpm == 97.0);
	// Length 0 or past the end: every step
	StepSequence t = rhythmic(5);
	assert(randomizeSteps(t, 0, 0, 1, EditMode::Continuous, 1));
	assert(t.count == 5);
	assert(randomizeSteps(t, 9, 0, 1, EditMode::Continuous, 1));
	assert(t.count == 5);
	StepSequence e;
	assert(!randomizeSteps(e, 4, 0, 1, EditMode::Continuous, 1));
}

static void cuckooContinuousSpreads() {
	StepSequence s = rhythmic(256);
	assert(randomizeSteps(s, 256, 2.0, 4.0, EditMode::Continuous, 99));
	float lo = 10, hi = -10;
	for (int i = 0; i < 256; i++) {
		assert(s.values[i] >= 2.f && s.values[i] <= 4.f);
		lo = std::min(lo, s.values[i]);
		hi = std::max(hi, s.values[i]);
	}
	assert(lo < 2.1f && hi > 3.9f);
	// The set follows the new values
	assert(s.setCount > 100);
	// Different seeds, different sequences; the same seed, the same one
	StepSequence a = rhythmic(8), b = rhythmic(8), c = rhythmic(8);
	randomizeSteps(a, 8, 0, 5, EditMode::Continuous, 1);
	randomizeSteps(b, 8, 0, 5, EditMode::Continuous, 1);
	randomizeSteps(c, 8, 0, 5, EditMode::Continuous, 2);
	assert(std::memcmp(a.values, b.values, sizeof a.values) == 0);
	assert(std::memcmp(a.values, c.values, sizeof a.values) != 0);
	// A zero-width window: every step the base
	StepSequence z = rhythmic(8);
	randomizeSteps(z, 8, 1.5, 1.5, EditMode::Continuous, 5);
	for (int i = 0; i < 8; i++)
		assert(near(z.values[i], 1.5));
}

static void cuckooChromatic() {
	StepSequence s = rhythmic(256);
	assert(randomizeSteps(s, 256, 0.0, 0.25, EditMode::Chromatic, 7));
	bool seen[4] = {};
	for (int i = 0; i < 256; i++) {
		double k = s.values[i] * 12.0;
		assert(near(k, std::round(k), 1e-4));
		assert(k > -0.01 && k < 3.01);
		seen[(int) std::lround(k)] = true;
	}
	assert(seen[0] && seen[1] && seen[2] && seen[3]);
	// No semitone inside: the one nearest the middle
	StepSequence t = rhythmic(4);
	randomizeSteps(t, 4, 0.01, 0.03, EditMode::Chromatic, 7);
	for (int i = 0; i < 4; i++)
		assert(near(t.values[i], 0));
}

static void cuckooMatching() {
	StepSequence s = rhythmic(64);
	s.setCount = 4;
	s.set[0] = -2;
	s.set[1] = 0.5f;
	s.set[2] = 1;
	s.set[3] = 4;
	assert(randomizeSteps(s, 64, 0.0, 2.0, EditMode::Matching, 3));
	bool half = false, one = false;
	for (int i = 0; i < 64; i++) {
		assert(s.values[i] == 0.5f || s.values[i] == 1.f);
		half |= s.values[i] == 0.5f;
		one |= s.values[i] == 1.f;
	}
	assert(half && one);
	// The set is kept
	assert(s.setCount == 4 && s.set[3] == 4.f);
	// None inside: the entry nearest the middle
	StepSequence t = s;
	randomizeSteps(t, 8, 2.5, 3.0, EditMode::Matching, 3);
	for (int i = 0; i < 8; i++)
		assert(t.values[i] == 4.f);
	// An empty set falls back to Continuous
	StepSequence u = rhythmic(8);
	u.setCount = 0;
	randomizeSteps(u, 8, 1.0, 2.0, EditMode::Matching, 3);
	for (int i = 0; i < 8; i++)
		assert(u.values[i] >= 1.f && u.values[i] <= 2.f);
}

static void editWindowFollowsSteps() {
	StepSequence s;
	double lo, hi;
	// No steps or no width: the whole range
	editWindow(s, 2.0, -10.0, 10.0, lo, hi);
	assert(near(lo, -10) && near(hi, 10));
	s.count = 3;
	s.values[0] = 1.f;
	s.values[1] = 2.f;
	s.values[2] = 1.5f;
	editWindow(s, 0.0, -10.0, 10.0, lo, hi);
	assert(near(lo, -10) && near(hi, 10));
	// Centred on the steps' span
	editWindow(s, 2.0, -10.0, 10.0, lo, hi);
	assert(near(lo, 0.5) && near(hi, 2.5));
	// Steps wider than the width: lowest to highest
	editWindow(s, 0.5, -10.0, 10.0, lo, hi);
	assert(near(lo, 1.0) && near(hi, 2.0));
	// Shifted inside the range
	editWindow(s, 4.0, 0.0, 10.0, lo, hi);
	assert(near(lo, 0.0) && near(hi, 4.0));
	s.values[0] = 9.f;
	s.values[1] = 9.5f;
	s.values[2] = 9.f;
	editWindow(s, 3.0, -10.0, 10.0, lo, hi);
	assert(near(lo, 7.0) && near(hi, 10.0));
	// Wider than the range: the range
	editWindow(s, 5.0, 0.0, 4.0, lo, hi);
	assert(near(lo, 0.0) && near(hi, 4.0));
}

// NOTES: how many values, from one to all of them
static void poolCounts() {
	PoolOptions o;
	const uint16_t minPent = 1 | 1 << 3 | 1 << 5 | 1 << 7 | 1 << 10;
	assert(poolSize(nullptr, 0, -1, 0, EditMode::Chromatic, o) == 13);
	assert(poolSize(nullptr, 0, -3, 3, EditMode::Chromatic, o) == 73);
	o.scale = minPent;
	assert(poolSize(nullptr, 0, -1, 0, EditMode::Chromatic, o) == 6);
	// A scale leaves only its notes in Continuous too
	assert(poolSize(nullptr, 0, -1, 0, EditMode::Continuous, o) == 6);
	assert(poolPicks(0.0, 73) == 1 && poolPicks(1.0, 73) == 73 && poolPicks(0.5, 73) == 37);
	assert(poolPicks(0.4, 1) == 1 && poolPicks(-1.0, 6) == 1 && poolPicks(2.0, 6) == 6);
}

static void poolsHoldScaleNotes() {
	static NotePool p, q;
	PoolOptions o;
	o.scale = 1 | 1 << 3 | 1 << 5 | 1 << 7 | 1 << 10;
	for (int root = 0; root < 12; root++) {
		o.root = root;
		for (int notes = 0; notes <= 10; notes++) {
			o.notes = notes / 10.0;
			for (int spread = 0; spread < 2; spread++) {
				o.spread = spread;
				for (uint32_t seed = 0; seed < 20; seed++) {
					makePool(p, nullptr, 0, -2, 1, EditMode::Chromatic, o, seed);
					int used = 0;
					for (int i = 0; i < p.count; i++) {
						int k = (int) std::lround(p.values[i] * 12);
						assert(near(p.values[i], k / 12.0));
						assert(k >= -24 && k <= 12);
						assert(o.scale >> (((k - root) % 12 + 12) % 12) & 1);
						assert(i == 0 || p.values[i] > p.values[i - 1]);
						used += p.use[i];
					}
					assert(used == p.picked && used == poolPicks(o.notes, p.count));
					// The same seed gives the same pool
					makePool(q, nullptr, 0, -2, 1, EditMode::Chromatic, o, seed);
					assert(std::memcmp(p.use, q.use, p.count * sizeof(bool)) == 0);
				}
			}
		}
	}
	// A window with no scale note: one that's near
	o.root = 0;
	makePool(p, nullptr, 0, 1 / 12.0, 1 / 12.0, EditMode::Chromatic, o, 1);
	assert(p.count == 1 && p.picked == 1 && p.use[0] && near(p.values[0], 0));
}

// Spread: one note from each equal part, so the notes span the window. Off:
// they can bunch up, and every note gets its turn.
static void poolSpread() {
	static NotePool p;
	PoolOptions o;
	o.notes = 2 / 72.0;   // 3 of 73
	bool bunched = false;
	int times[73] = {};
	for (uint32_t seed = 0; seed < 3000; seed++) {
		o.spread = true;
		makePool(p, nullptr, 0, -3, 3, EditMode::Chromatic, o, seed);
		int parts[3] = {};
		assert(p.picked == 3);
		for (int i = 0; i < p.count; i++)
			if (p.use[i])
				parts[i < 24 ? 0 : i < 48 ? 1 : 2]++;
		assert(parts[0] == 1 && parts[1] == 1 && parts[2] == 1);
		o.spread = false;
		makePool(p, nullptr, 0, -3, 3, EditMode::Chromatic, o, seed);
		int low = 0, used = 0;
		for (int i = 0; i < p.count; i++) {
			used += p.use[i];
			low += p.use[i] && i < 24;
			times[i] += p.use[i];
		}
		assert(used == 3);
		bunched |= low == 3;
	}
	assert(bunched);
	// 3000 pools of 3 from 73: about 123 each
	for (int i = 0; i < 73; i++)
		assert(times[i] > 70 && times[i] < 190);
}

static void poolSequences() {
	static NotePool p;
	PoolOptions o;
	o.scale = 1 | 1 << 2 | 1 << 4 | 1 << 5 | 1 << 7 | 1 << 9 | 1 << 11;
	o.notes = 4 / 21.0;   // 5 of 22
	StepSequence s = rhythmic(256);
	assert(randomizeFromPool(s, -2, 1, EditMode::Chromatic, o, 11, 5));
	makePool(p, s.set, s.setCount, -2, 1, EditMode::Chromatic, o, 11);
	assert(p.count == 22 && p.picked == 5);
	// 256 steps use every note of the pool and no other; the rhythm stays
	assert(s.setCount == 5 && s.count == 256);
	for (int i = 0, k = 0; i < p.count; i++)
		if (p.use[i])
			assert(near(s.set[k++], p.values[i]));
	assert(near(s.durations[7], 0.8) && s.trigOff[3] && s.trigRow);
	StepSequence e;
	assert(!randomizeFromPool(e, 0, 1, EditMode::Chromatic, o, 1, 1));
	// NOTES up and BIAS in the middle: exactly what RANDOM did before them
	for (EditMode mode : {EditMode::Continuous, EditMode::Chromatic, EditMode::Matching}) {
		PoolOptions plain;
		plain.scale = o.scale;
		StepSequence a = rhythmic(64), b = rhythmic(64);
		randomizeFromPool(a, -1, 2, mode, plain, 3, 77);
		randomizeSteps(b, 0, -1, 2, mode, 77);
		assert(sameSequence(a, b));
	}
}

static void poolBias() {
	assert(near(biasWeight(0, 0.2), 1) && near(biasWeight(-1, 0), 1) && near(biasWeight(1, 1), 1));
	assert(near(biasWeight(-0.5, 0.3), biasWeight(0.5, 0.7)));
	// Chromatic, then any voltage: low, even and high
	for (EditMode mode : {EditMode::Chromatic, EditMode::Continuous}) {
		double fifth[3] = {}, mean[3] = {};
		for (int b = 0; b < 3; b++) {
			PoolOptions o;
			o.bias = b - 1 + (b == 1 ? 1e-9 : 0.0);
			for (uint64_t seed = 0; seed < 40; seed++) {
				StepSequence s = rhythmic(256);
				randomizeFromPool(s, 0, 5, mode, o, 1, seed);
				for (int i = 0; i < 256; i++) {
					assert(s.values[i] >= 0.f && s.values[i] <= 5.f);
					mean[b] += s.values[i] / (40 * 256.0);
					fifth[b] += (b == 2 ? s.values[i] > 4.f : s.values[i] < 1.f) / (40 * 256.0);
				}
			}
		}
		assert(fifth[0] > 0.74 && fifth[0] < 0.86 && fifth[2] > 0.74 && fifth[2] < 0.86);
		assert(std::fabs(mean[1] - 2.5) < 0.08);
		assert(std::fabs(mean[0] + mean[2] - 5.0) < 0.08);
	}
}

static void poolContinuousAndMatching() {
	static NotePool p;
	PoolOptions o;
	o.notes = 0.25;
	// Continuous: NOTES voltages, in order, one from each quarter
	makePool(p, nullptr, 0, 0, 1, EditMode::Continuous, o, 9);
	assert(p.continuous && p.count == 13 && p.picked == 4 && p.listed() == 4);
	for (int i = 0; i < 4; i++)
		assert(p.values[i] >= i / 4.f && p.values[i] <= (i + 1) / 4.f);
	StepSequence s = rhythmic(256);
	randomizeFromPool(s, 0, 1, EditMode::Continuous, o, 9, 2);
	assert(s.setCount == 4);
	o.notes = 1.0;
	makePool(p, nullptr, 0, 0, 1, EditMode::Continuous, o, 9);
	assert(p.listed() == 0);
	// Matching: the whole set whatever NOTES says, but BIAS counts
	StepSequence m = rhythmic(256);
	m.setCount = 3;
	m.set[0] = 0.f;
	m.set[1] = 0.52f;
	m.set[2] = 1.f;
	o.notes = 0.0;
	o.bias = -0.5;
	o.scale = 1;
	makePool(p, m.set, m.setCount, 0, 1, EditMode::Matching, o, 1);
	assert(p.count == 3 && p.picked == 3);
	randomizeFromPool(m, 0, 1, EditMode::Matching, o, 1, 4);
	int n[3] = {};
	for (int i = 0; i < 256; i++)
		for (int k = 0; k < 3; k++)
			n[k] += m.values[i] == m.set[k];
	assert(n[0] + n[1] + n[2] == 256 && n[0] > n[1] && n[1] > n[2]);
	assert(m.setCount == 3);
	// None of the set inside: the nearest to the middle
	makePool(p, m.set, m.setCount, 1.5, 2.0, EditMode::Matching, o, 1);
	assert(p.count == 1 && p.values[0] == 1.f);
	// The widest window, and a zero-width one
	PoolOptions w;
	w.bias = 1.0;
	makePool(p, nullptr, 0, -10, 10, EditMode::Chromatic, w, 1);
	assert(p.count == 241);
	StepSequence z = rhythmic(8);
	for (EditMode mode : {EditMode::Chromatic, EditMode::Continuous}) {
		randomizeFromPool(z, 1, 1, mode, w, 1, 1);
		for (int i = 0; i < 8; i++)
			assert(near(z.values[i], 1));
	}
}

int main() {
	cuckooWindows();
	cuckooPitchWindows();
	cuckooKeepsRhythmAndLength();
	cuckooContinuousSpreads();
	cuckooChromatic();
	cuckooMatching();
	poolCounts();
	poolsHoldScaleNotes();
	poolSpread();
	poolSequences();
	poolBias();
	poolContinuousAndMatching();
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
	editWindowFollowsSteps();
	printf("test_step_sequence: ok\n");
	return 0;
}
