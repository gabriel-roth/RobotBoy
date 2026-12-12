#pragma once
#include <cstdint>

#include "Prng.hpp"
#include "StepSequence.hpp"
#include "Timebase.hpp"

namespace shapes {

enum class ClockMode { Trigger, Internal, Recorded };
enum class Direction { Forward, PingPong, Random, Reverse };

// Ticks once per 1/stepsPerBar of a bar from a Timebase that runs on tempo
// alone. The first call after reset() ticks, then a full step passes.
class ClockTicker {
public:
	bool process(Timebase& tb, double bpm, int stepsPerBar, double sampleTime);
	// The timebase restarts on the next process() call
	void reset();

private:
	bool pendingReset = true;
	bool haveLast = false;
	int lastStepsPerBar = 0;
	int64_t lastIndex = 0;
};

struct PlayerInput {
	ClockMode clock = ClockMode::Trigger;
	bool triggerConnected = false;
	bool triggerHigh = false;  // Schmitt-processed level; the player finds the edges
	bool resetEvent = false;
	bool internalTick = false;
	double sampleTime = 1.0 / 48000.0;
	Direction direction = Direction::Forward;
	int length = 0;  // steps played; 0 or >= count means the whole sequence
	double durationScale = 1.0;  // Recorded: multiplies each duration; non-finite or <= 0 means 1
	// One-shot on Reset: a reset plays one pass (LENGTH steps; Ping-pong there
	// and back, ending on step 1), then the player stops until the next reset.
	// Turning it on goes to step 1, stopped; turning it off acts as a reset.
	bool oneShot = false;
	// STEP CV: the step each clock plays (-1 off). While it is set, direction,
	// resets and one-shot stopping are ignored; clocks still decide when a step
	// begins, and each clock begins one, the same step again included.
	// Clamped to the played steps.
	int address = -1;
	// STEP CV waits for clock (default). Off: clocks are ignored too, and a step
	// begins whenever the addressed step changes (and when STEP CV is patched).
	bool addressWaits = true;
};

// STEP CV's step: 0-5 V in equal bins over the length played steps, 5 V the
// last. prev (-1 none) holds until the CV is more than a tenth of a bin past
// its edges, so a CV on a boundary doesn't flicker.
int addressStep(double volts, int length, int prev);

class StepPlayer {
public:
	struct Out {
		int step;
		bool advanced;  // a step began this sample
		bool stopped = false;  // one-shot: the pass is over (or not begun); OUT idles
		// End of cycle: this clock finished a pass. Forward and Ping-pong: the
		// step that begins is step 1 again; Reverse: the last step again;
		// Random: every LENGTH steps. One-shot: the clock that ends its pass.
		// Never on a reset, nor while STEP CV picks the steps.
		bool endOfCycle = false;
	};

	Out process(const StepSequence& seq, const PlayerInput& in);
	int step() const {
		return cur;
	}
	// Keeps the step inside a sequence that shrank
	void clampTo(int count);
	// A new sequence: back to step 0 at once, without a step beginning. In Trigger
	// mode the next trigger plays step 0 instead of advancing past it. With
	// one-shot on, it stops there and waits for a reset.
	void rewind();
	// Step 0 begins now, as a reset in Clock mode does: a sequence that came
	// in on a clock plays its first step on that clock
	void restart();
	// Random direction's stream; the default seed is the same in every instance
	void seed(uint32_t s) {
		rng.a = s;
	}

private:
	void moveTo(int s);
	int next(int length, const PlayerInput& in);

	int cur = 0;
	int bounceDir = 1;
	bool prevHigh = false;
	bool resetPending = false;  // Trigger mode: the next trigger goes to step 0
	double elapsed = 0.0;  // seconds spent on the current step (Recorded)
	bool wasRecorded = false;  // the last process() call was in Recorded mode
	Mulberry32 rng{0x9e3779b9u};
	bool shotOn = false;  // oneShot as last seen
	bool shotStopped = false;
	int shotPlayed = 0;  // steps played in this pass
	int randomPlayed = 0;  // Random: steps played since the last end of cycle
	bool wasAddressed = false;  // address was set on the last process() call
};

}  // namespace shapes
