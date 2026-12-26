// Mockingbird saved sequences: names, what SAVE keeps, matching, stepping
#include "shapes/SequenceFiles.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace shapes;

static void names() {
	assert(sequenceNumber("Sequence 007.json") == 7);
	assert(sequenceNumber("sequence 12.JSON") == 12);
	assert(sequenceNumber("Sequence .json") == -1);
	assert(sequenceNumber("Preset 001.json") == -1);
	assert(nextSequenceName({}) == "Sequence 001.json");
	assert(nextSequenceName({"Sequence 001.json", "Sequence 009.json", "riff.json", ".x"}) == "Sequence 010.json");
}

static void savesLength() {
	StepSequence s;
	s.count = 8;
	for (int i = 0; i < 8; i++) {
		s.values[i] = i * 0.1f;
		s.durations[i] = 0.125f;
	}
	s.refBpm = 97.0;
	StepSequence t = sequenceToSave(s, 5);
	assert(t.count == 5);
	assert(t.values[4] == s.values[4] && t.values[5] == 0.f && t.durations[7] == 0.f);
	assert(t.refBpm == 97.0);
	assert(sequenceToSave(s, 0).count == 8);
	assert(sequenceToSave(s, 20).count == 8);
	assert(sameSteps(t, sequenceToSave(s, 5)));
	assert(!sameSteps(t, s));
	StepSequence u = t;
	u.values[2] += 1e-6f;
	assert(!sameSteps(t, u));
	u = t;
	u.setCount = 0;
	u.refBpm = 0.0;
	assert(sameSteps(t, u));
}

static void stepping() {
	assert(stepIndex(-1, -1, 4, 1) == 0);
	assert(stepIndex(-1, -1, 4, -1) == 3);
	assert(stepIndex(2, 0, 4, 1) == 3);
	assert(stepIndex(3, 0, 4, 1) == 0);
	assert(stepIndex(-1, 1, 4, 1) == 2);
	// Edited: Previous goes back to the saved one, Next moves on
	assert(stepIndex(-1, 0, 4, -1) == 0);
	assert(stepIndex(-1, 2, 4, -1) == 2);
	assert(stepIndex(-1, 2, 4, 1) == 3);
	assert(stepIndex(-1, -1, 0, 1) == -1);
}

static void savesTrigFlags() {
	StepSequence s;
	s.count = 6;
	s.trigOff[1] = true;
	s.trigOff[4] = true;
	StepSequence t = sequenceToSave(s, 3);
	assert(t.trigOff[1] && !t.trigOff[4]);
	StepSequence a;
	a.count = 4;
	StepSequence b = a;
	assert(sameSteps(a, b));
	b.trigOff[2] = true;
	assert(!sameSteps(a, b));
}

// What's saved reads back as the same sequence
static void roundTrip() {
	StepSequence s;
	s.count = 5;
	for (int i = 0; i < 5; i++) {
		s.values[i] = i * 0.5f - 1.f;
		s.durations[i] = 0.1f * (i + 1);
	}
	resetMatchingSet(s);
	s.tempoBpm = 97.5;
	s.refBpm = 101.25;
	s.swing = 0.6f;
	s.grid = false;
	s.trigOff[3] = true;
	s.trigRow = true;
	SequenceFields f = fieldsOf(s);
	assert(f.values.size() == 5 && f.trigOff.size() == 1 && f.trigOff[0] == 3);
	StepSequence t = sequenceFrom(f);
	assert(sameSteps(s, t));
	assert(t.setCount == s.setCount && t.tempoBpm == 97.5 && t.refBpm == 101.25);
	assert(t.swing == 0.6f && !t.grid && t.trigRow);

	// A sequence file has no trigRow: the dots show if a trigger is off
	f.trigRow = false;
	assert(sequenceFrom(f).trigRow);
	f.trigOff.clear();
	assert(!sequenceFrom(f).trigRow);
}

// Bad or missing data is brought into range rather than refused
static void badFields() {
	SequenceFields f;
	StepSequence e = sequenceFrom(f);
	assert(e.count == 0 && e.tempoBpm == 120.0 && e.refBpm == 0.0 && e.swing == 0.5f && e.grid && !e.trigRow);

	f.values = {20.0, -20.0, 1.0};
	f.durations = {0.5, -1.0};  // the second isn't positive, the third is missing
	f.tempoBpm = 5000.0;
	f.refBpm = -3.0;
	f.swing = 0.1;
	f.trigOff = {-1, 1, 3};
	StepSequence s = sequenceFrom(f);
	assert(s.count == 3 && s.values[0] == 10.f && s.values[1] == -10.f);
	assert(s.tempoBpm == 1000.0 && s.refBpm == 0.0 && s.swing == 0.5f);
	float step = (float) (60.0 / (4.0 * 1000.0));
	assert(s.durations[0] == 0.5f && s.durations[1] == step && s.durations[2] == step);
	assert(!s.trigOff[0] && s.trigOff[1] && !s.trigOff[2] && !s.trigOff[3]);
	assert(s.setCount == 3);  // rebuilt from the values when none is stored

	f.values.assign(kMaxSteps + 10, 0.0);
	f.durations = {1e9};
	s = sequenceFrom(f);
	assert(s.count == kMaxSteps && s.durations[0] == 3600.f);
	f.tempoBpm = NAN;
	assert(sequenceFrom(f).tempoBpm == 120.0);
}

static void logs() {
	EventLog log;
	double end = -1.0;
	assert(logFrom({0.0, 0.5, 1.0}, {1.0, 20.0}, NAN, log, end));
	assert(log.count == 2 && log.values[1] == 10.f && end == 0.5);
	assert(logFrom({0.0, 2e5}, {0.0, 1.0}, 3e5, log, end));
	assert(log.times[1] == kMaxLogSeconds && end == kMaxLogSeconds);
	assert(logFrom({0.0, 2.0}, {0.0, 1.0}, 1.0, log, end) && end == 2.0);  // never before the last event
	assert(!logFrom({0.0, 2.0, 1.0}, {0.0, 1.0, 2.0}, NAN, log, end));
	assert(log.count == 0 && end == 0.0);
	assert(!logFrom({-1.0}, {0.0}, NAN, log, end));
	assert(logFrom({}, {}, NAN, log, end) && log.count == 0 && end == 0.0);
}

static void copyNames() {
	assert(copyName("Bass", {"Bass.json"}) == "Bass copy");
	assert(copyName("Bass", {"Bass.json", "bass COPY.json"}) == "Bass copy 2");
	assert(copyName("Bass", {"Bass.json", "Bass copy.json", "Bass copy 2.json"}) == "Bass copy 3");
	assert(copyName("Bass copy", {"Bass copy.json"}) == "Bass copy copy");
}

int main() {
	copyNames();
	roundTrip();
	badFields();
	logs();
	savesTrigFlags();
	names();
	savesLength();
	stepping();
	printf("test_sequence_files: ok\n");
	return 0;
}
