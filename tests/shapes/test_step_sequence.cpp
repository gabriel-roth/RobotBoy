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

static void relativeEditModes() {
	StepSequence s;
	for (int i = 0; i < 30; i++)
		s.set[i] = i * 0.1f;
	s.setCount = 30;
	// Small turns keep the fine rate: 2 V or 24 set values per turn
	assert(std::fabs(relativeEdit(s, 0.f, 0.05, 0.5, EditMode::Continuous) - 0.1) < 0.02);
	assert(near(relativeEdit(s, 0.f, 0.05, 0.5, EditMode::Chromatic), 1.0 / 12.0));
	assert(near(relativeEdit(s, 0.f, 0.05, 0.5, EditMode::Matching), s.set[1]));
	// Clamps to the set's ends and to +-10 V
	assert(near(relativeEdit(s, 0.f, -0.5, 0.5, EditMode::Matching), s.set[0]));
	assert(near(relativeEdit(s, 2.8f, 0.5, 0.5, EditMode::Matching), s.set[29]));
	assert(relativeEdit(s, 9.f, 5.0, 0.5, EditMode::Continuous) == 10.f);
	// Base not in the set uses the nearest entry
	assert(near(relativeEdit(s, 0.52f, 0.0, 0.5, EditMode::Matching), 0.5));
}

// The knob's end in either direction reaches the end of the range, wherever
// the step starts and however little travel the knob has left
static void editReachesEnds() {
	StepSequence s;
	for (int i = 0; i < 40; i++)
		s.set[i] = -8.f + i * 0.4f;
	s.setCount = 40;
	const float bases[] = {-10.f, -7.3f, 0.f, 4.2f, 9.9f, 10.f};
	const double rooms[] = {0.02, 0.1, 0.48, 0.98};
	for (float b : bases)
		for (double room : rooms) {
			assert(relativeEdit(s, b, room, room, EditMode::Continuous) == 10.f);
			assert(relativeEdit(s, b, -room, room, EditMode::Continuous) == -10.f);
			assert(relativeEdit(s, b, room, room, EditMode::Chromatic) == 10.f);
			assert(relativeEdit(s, b, -room, room, EditMode::Chromatic) == -10.f);
			assert(near(relativeEdit(s, b, room, room, EditMode::Matching), s.set[39]));
			assert(near(relativeEdit(s, b, -room, room, EditMode::Matching), s.set[0]));
		}
}

// Turning further never moves the value back
static void editIsMonotonic() {
	StepSequence s;
	for (double room : {0.05, 0.5, 0.98})
		for (float b : {-6.f, 0.f, 3.f}) {
			float last = b;
			for (int i = 0; i <= 200; i++) {
				float v = relativeEdit(s, b, room * i / 200.0, room, EditMode::Continuous);
				assert(v >= last);
				last = v;
			}
			last = b;
			for (int i = 0; i <= 200; i++) {
				float v = relativeEdit(s, b, -room * i / 200.0, room, EditMode::Continuous);
				assert(v <= last);
				last = v;
			}
		}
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

static void jitterNeverEdits() {
	EditKnob k;
	k.reference(0.5);
	std::mt19937 rng(1);
	std::uniform_real_distribution<double> d(-0.005, 0.005);
	for (int i = 0; i < 10000; i++) {
		double t = 0;
		assert(!k.update(0.5 + d(rng), t));
	}
}

static void editKnobTakesHold() {
	EditKnob k;
	k.reference(0.5);
	double t = 0;
	assert(k.update(0.55, t));
	assert(near(t, 0.03));
	assert(k.moved);
	k.wrote(0.55);
	assert(k.update(0.551, t));
	assert(!k.moved);
	assert(k.update(0.56, t));
	assert(k.moved && near(t, 0.04));
	// Downward turns come out negative
	k.reference(0.5);
	assert(k.update(0.4, t));
	assert(near(t, -0.08));
	// Referencing again drops the hold
	k.reference(0.4);
	assert(!k.update(0.41, t));
	// room: the turns left to the knob's end in the hold's direction
	k.reference(0.8);
	assert(k.update(0.9, t));
	assert(near(k.room, 0.18));
	k.reference(0.8);
	assert(k.update(0.7, t));
	assert(near(k.room, 0.78));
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

int main() {
	startingSequence();
	doubles();
	podCopy();
	matchingSetDedupes();
	nudgeContinuous();
	nudgeChromatic();
	nudgeMatching();
	relativeEditModes();
	editReachesEnds();
	editIsMonotonic();
	editAddsToSet();
	setStaysSortedAndBounded();
	rotateBothWays();
	truncate();
	noteNames();
	jitterNeverEdits();
	editKnobTakesHold();
	printf("test_step_sequence: ok\n");
	return 0;
}
