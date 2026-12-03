#pragma once
#include <cstddef>

namespace shapes {

constexpr int kMaxSteps = 256, kMaxSet = 512;

// How an edit lands on a step value
enum class EditMode { Continuous, Chromatic, Matching };

// A recorded step sequence. Plain data, so it can be copied whole across
// threads and snapshotted for history.
struct StepSequence {
	int count = 0;
	float values[kMaxSteps] = {};
	float durations[kMaxSteps] = {};  // seconds
	int setCount = 0;
	float set[kMaxSet] = {};  // matching set: sorted ascending, entries >= 5 mV apart
	double tempoBpm = 120.0;
	float swing = 0.5f;
	bool grid = true;  // false: analysis found no clock, so tempoBpm is a placeholder
	// The TEMPO a take plays at its recorded rate (Detect playback scales by
	// refBpm / TEMPO). 0: unknown, the player falls back to tempoBpm.
	double refBpm = 0.0;
	bool empty() const {
		return count == 0;
	}
};

// What a new module starts with: eight 0 V sixteenths at 120 BPM
StepSequence defaultSequence();
// Rebuilds the set from the values (values within 5 mV count as one)
void resetMatchingSet(StepSequence& s);
// Inserts v unless an entry is within 5 mV; ignored when the set is full
void addToSet(StepSequence& s, float v);
// Nearest 1/12 V
float quantizeSemitone(float v);
// One step of an up/down button press; dir is -1 or +1. Clamped to +-10 V.
float nudge(const StepSequence& s, float v, int dir, EditMode mode);
// Knob edit: turns is the knob travel as a fraction of full travel, room the
// travel the knob had left in that direction when the hold began. Small turns
// move 2 V (24 set values in Matching) per full travel; the rate grows toward
// the knob's end, which reaches +-10 V (the set's end). Clamped to +-10 V.
float relativeEdit(const StepSequence& s, float base, double turns, double room, EditMode mode);
// Writes step i; Continuous and Chromatic edits also grow the matching set
void setStep(StepSequence& s, int i, float v, EditMode mode);
// dir -1 moves step 2 to step 1, +1 the reverse; durations travel with values
void rotate(StepSequence& s, int dir);
// Makes step i the last step
void truncateAfter(StepSequence& s, int i);
// DOUBLE: the first length steps (all when length is 0 or more than there
// are), played twice; the steps past them go. False, and s untouched, when
// that would pass kMaxSteps or there are no steps.
bool doubleSteps(StepSequence& s, int length);
// Writes e.g. "C#4 +3c" (0 V = C4); returns the length written
int noteName(float v, char* out, size_t n);

// Takes a knob's position as a relative edit: a deadband keeps jitter from
// editing, then movement past it becomes turns.
struct EditKnob {
	double ref = 0;
	double lastWrite = 0;
	double sign = 1;
	bool held = false;
	bool moved = false;  // set by update(): knob is > 0.002 from the last write
	double room = 1;  // set when a hold begins: turns left to the knob's end

	// Drops any hold and takes knob as the new reference
	void reference(double knob);
	// True while held; turns is the movement beyond the 0.02 deadband
	bool update(double knob, double& turns);
	// The caller wrote the step from this knob position
	void wrote(double knob);
};

}  // namespace shapes
