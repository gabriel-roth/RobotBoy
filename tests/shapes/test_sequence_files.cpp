// Mockingbird saved sequences: names, what SAVE keeps, matching, stepping
#include "shapes/SequenceFiles.hpp"
#include <cassert>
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
	assert(stepIndex(-1, 0, 4, -1) == 3);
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

int main() {
	savesTrigFlags();
	names();
	savesLength();
	stepping();
	printf("test_sequence_files: ok\n");
	return 0;
}
