#pragma once

namespace shapes {

constexpr int kMaxEvents = 1024;

// Raw events from a recording. Plain data, analysed after recording stops.
struct EventLog {
	int count = 0;
	double times[kMaxEvents] = {};  // seconds since recording start
	float values[kMaxEvents] = {};  // volts
};

enum class SlewTolerance { Short, Medium, Long };  // settle time 2 / 10 / 40 ms
enum class Unstepped { SampleOnClock, Ignore };

// Schmitt trigger with Rack's thresholds: high above 1 V, low below 0.1 V.
// For the module to turn TRIG IN into the level StepDetector::process() takes.
struct StepSchmitt {
	bool state = false;
	bool process(float v) {
		if (state) {
			if (v < 0.1f)
				state = false;
		} else if (v > 1.f) {
			state = true;
		}
		return state;
	}
};

// A trigger input read both ways (Mockingbird's SEQUENCE jack): +1 on a rising
// edge past +1 V, -1 on a falling edge past -1 V, else 0. Each side has
// StepSchmitt's hysteresis.
struct BipolarTrigger {
	StepSchmitt up, down;
	int process(float v) {
		bool wasUp = up.state, wasDown = down.state;
		bool isUp = up.process(v), isDown = down.process(-v);
		if (isUp && !wasUp)
			return 1;
		if (isDown && !wasDown)
			return -1;
		return 0;
	}
};

// Turns the input into a log of events while recording, one sample at a time.
//
// With a trigger cable, each rising edge is an event stamped at the edge. Its
// value is the input once it has been within +-3 mV for the settle time, or
// the input 5 ms after the edge, whichever comes first (the source may update
// on the same edge).
//
// Without one, a step is an input that moves, then settles. The input at start()
// is step 1. A move is a sample more than `threshold` (default 10 mV) from the current step's value;
// the event is stamped at that sample. It is logged once the input has stayed
// within +-max(3 mV, threshold / 4) of a reference sample for the settle time, and its value is the
// mean of the settled stretch, updated in place until the next move.
//
// Unstepped input (SampleOnClock): on a clock tick, an event with the current
// input, stamped at the tick, is logged if the input has been moving without
// settling since at or before the previous tick (a whole clock step) and is
// more than 3 mV from the last event's value. A move younger than that is an
// ordinary step still settling and is left alone. If the input then settles,
// the settled value gets its own event, unless the stretch already held at the
// last tick sample, which then takes the settled value.
// With Ignore, nothing is logged for such input.
//
// A slow LFO's flat peaks and troughs settle under Short, so they log events there; use a longer tolerance to skip them.
//
// Times in the log never decrease. Voltages are clamped to +-10 V and NaN is 0.
class StepDetector {
public:
	SlewTolerance slew = SlewTolerance::Short;
	Unstepped unstepped = Unstepped::SampleOnClock;
	// Volts a sample must differ from the current step's value to count as a move. The settle window is
	// +-max(3 mV, threshold / 4).
	float threshold = 0.010f;

	// Clears the log. Without a trigger cable, logs the input as step 1 at time 0;
	// with one, every event comes from a trigger, so the log starts empty. A gate already
	// high at start() logs an event at the first sample (the module calls start on the RECORD press).
	void start(EventLog& log, float input, bool triggerConnected);
	void process(EventLog& log, double sampleTime, float input, bool triggerConnected, bool triggerHigh, bool clockTick);
	// Recording is ending: a trigger whose value is still being captured takes the latest input
	void stop(EventLog& log);
	bool full() const {
		return isFull;
	}
	// A trigger's value is still being captured: the newest event's value isn't final
	bool capturingValue() const {
		return capturing;
	}

private:
	void push(EventLog& log, double t, float v);
	double settleTime() const;
	float window() const;
	void processTrigger(EventLog& log, double t, float x, bool high);
	void processChange(EventLog& log, double t, float x, bool clockTick);

	bool isFull = false;
	float lastInput = 0.f;
	// Trigger capture
	bool wasHigh = false;
	bool capturing = false;
	int capIndex = 0;
	double capEdge = 0.0, capWinStart = 0.0;
	float capAnchor = 0.f;
	// Change detection
	bool settled = true;  // else moving
	bool moveStamped = false;  // moving, and the move's start not yet used for an event
	double moveStart = 0.0;
	double winStart = 0.0;  // start of the current settle window or settled stretch
	float anchor = 0.f;
	double sum = 0.0;
	long n = 0;
	int lastIndex = 0;
	double prevTick = 0.0;
};

}  // namespace shapes
