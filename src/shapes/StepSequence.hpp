#pragma once
#include <cstddef>
#include <cstdint>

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
	// STEP TRIG: steps whose TRIG OUT pulse is skipped (OUT still moves), and
	// whether the display shows the trigger dots (from the first STEP TRIG
	// press until a new recording)
	bool trigOff[kMaxSteps] = {};
	bool trigRow = false;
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
// EDIT is absolute: the knob's travel (0..1) spans lo..hi volts in Continuous
// and Chromatic, and the matching set from lowest to highest in Matching
float valueForKnob(const StepSequence& s, double knob, EditMode mode, double lo = -10.0, double hi = 10.0);
// Where v sits on that travel, clamped to its ends (in Matching, its nearest
// set entry's place)
double knobForValue(const StepSequence& s, float v, EditMode mode, double lo = -10.0, double hi = 10.0);
// Writes step i; Continuous and Chromatic edits also grow the matching set
void setStep(StepSequence& s, int i, float v, EditMode mode);
// dir -1 moves step 2 to step 1, +1 the reverse; durations travel with values.
// Only the first span steps turn when span is given (0 or less, or more than
// count: all of them).
void rotate(StepSequence& s, int dir, int span = 0);
// STEP TRIG on step i: turns its trigger off or back on and shows the dots
// row. Out of range: nothing.
void toggleTrig(StepSequence& s, int i);
// Any of the first count steps with its trigger off
bool anyTrigOff(const StepSequence& s);
// The same sequence as far as history goes: steps, trigger flags, set and tempo data
bool sameSequence(const StepSequence& a, const StepSequence& b);
// Makes step i the last step
void truncateAfter(StepSequence& s, int i);
// DOUBLE: the first length steps (all when length is 0 or more than there
// are), played twice; the steps past them go. False, and s untouched, when
// that would pass kMaxSteps or there are no steps.
bool doubleSteps(StepSequence& s, int length);
// EDIT's window (the Edit range setting): width volts centred between the
// lowest and highest step, or exactly lowest to highest when they're further
// apart, kept inside lo..hi (shifted, then cut). Width 0, or no steps: lo..hi.
void editWindow(const StepSequence& s, double width, double lo, double hi, double& wLo, double& wHi);
// Cuckoo's window: range and base are its knobs (0..1) inside lo..hi volts.
// RANGE spans 0 to hi - lo; BASE puts the window's bottom from lo to hi - RANGE.
void cuckooWindow(double range, double base, double lo, double hi, double& wLo, double& wHi);
// Cuckoo's window with "Limit to pitch range" on, in whole semitones: RANGE
// spans 0 to 6 octaves, stopping at C8 (+4 V); BASE puts the bottom note from
// C1 to C5 (-3 to +1 V) and doesn't move with RANGE. Both stay inside lo..hi.
constexpr int kCuckooPitchSpan = 72;   // semitones
void cuckooPitchWindow(double range, double base, double lo, double hi, double& wLo, double& wHi);
// Cuckoo: keeps the first length steps (all when length is 0 or more than
// there are) with their durations and trigger flags, and gives them random
// values in wLo..wHi. Continuous: uniform volts; Chromatic: uniform over the
// semitones inside (the nearest to the middle when none is); Matching: uniform
// over the set's entries inside (the nearest to the middle when none is; an
// empty set plays Continuous) and the set is kept. Otherwise the set is rebuilt
// from the new values. The same seed gives the same values. False, and s
// untouched, when there are no steps.
bool randomizeSteps(StepSequence& s, int length, double wLo, double wHi, EditMode mode, uint64_t seed);

// Cuckoo's NOTES and BIAS, and the scale the notes come from
struct PoolOptions {
	double notes = 1.0;     // 0..1: from one note to every one there is
	double bias = 0.0;      // -1..1: low notes likelier, even, high notes likelier
	bool spread = true;     // the notes come from equal parts of the window, not from anywhere in it
	uint16_t scale = 0;     // semitones above root (bit n: n semitones); 0: none
	int root = 0;           // 0 (C) to 11 (B)
	bool plain() const {
		return notes >= 1.0 && bias == 0.0;
	}
};

// -10 to +10 V in semitones, or a full matching set
constexpr int kMaxPool = kMaxSet;

// The values there are to pick from, lowest first, and the ones RANDOM uses
struct NotePool {
	int count = 0;                  // values there are
	int picked = 0;                 // how many of them RANDOM uses
	float values[kMaxPool] = {};
	bool use[kMaxPool] = {};
	// Continuous with no scale: any voltage will do. With every one in use
	// there's no list (count 0); otherwise values holds just the picked ones
	// and count is as many as the window has semitones.
	bool continuous = false;
	double lo = 0.0, hi = 0.0;      // the window
	int listed() const {
		return continuous ? (picked < count ? picked : 0) : count;
	}
};

// How many values there are in wLo..wHi. set and setCount: the matching set.
int poolSize(const float* set, int setCount, double wLo, double wHi, EditMode mode, const PoolOptions& o);
// How many of size values NOTES picks: 1 to all of them
int poolPicks(double notes, int size);
// The pool the same seed always gives. Matching uses its whole set, whatever
// NOTES says. When the window holds no value, the one nearest its middle.
void makePool(NotePool& p, const float* set, int setCount, double wLo, double wHi, EditMode mode, const PoolOptions& o, uint32_t seed);
// How likely BIAS makes a value at x (0 the window's bottom, 1 its top), 1 the likeliest
double biasWeight(double bias, double x);
// randomizeSteps for every step, with values from the pool poolSeed gives.
// With plain options it's randomizeSteps itself, so SCALE is left to the
// quantizer as before.
bool randomizeFromPool(StepSequence& s, double wLo, double wHi, EditMode mode, const PoolOptions& o, uint32_t poolSeed, uint64_t seed);
// Cuckoo attaching: 0 V steps appended until there are count, each as long
// as the median step (a sixteenth at tempoBpm when there are none), trigger
// on. The set is left alone. False, and s untouched, when there are already
// count steps or more.
bool padSteps(StepSequence& s, int count);
// Writes e.g. "C#4 +3c" (0 V = C4); returns the length written
int noteName(float v, char* out, size_t n);

// Pickup: a knob takes over a step only once it passes through the step's
// place on its travel, so a step never jumps to wherever the knob happens to be
struct Pickup {
	static constexpr double kPickupTolerance = 0.005;
	int side = 0;  // which side of the target the knob was first seen on, 0 not yet
	bool caught = false;

	// Forget the knob's side: the next update arms afresh
	void disarm();
	// True once the knob has crossed target, or come within 0.005 of it
	bool update(double knob, double target);
};

}  // namespace shapes
