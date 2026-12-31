#pragma once
#include <cmath>
#include <cstdint>

namespace shapes {

// What a stopped shape or take puts out
enum class IdleOutput { Last, First, Zero };

// "One-shot on Reset": a reset plays one cycle, then the shape stops until
// the next reset, holding its last or first value or going to 0 V. Turning
// it on puts the shape back at its start, stopped, to wait for a reset;
// turning it off should reset the cycle, which then runs.
class OneShot {
public:
	struct Step {
		double t;  // cycles since reset, held while stopped
		bool wrapped;  // a cycle start to act on (never while stopped)
		bool ended;  // the shot finished this sample
		bool zero;  // stopped with the outputs at 0 V
		bool armed;  // turned on this sample: back to the start, stopped
	};

	// Before the timebase steps: true when this sample turns it off
	bool turningOff(bool on) const {
		return applied && !on;
	}

	// Called every sample with SPEED's step and whether a reset came.
	Step process(bool on, IdleOutput idle, double t, bool reset, bool wrapped) {
		bool armed = on && !applied;
		applied = on;
		if (armed) {
			stopped = true;
			heldFirst = heldLast = 0.0;
			shots = 0;
			return {0.0, false, false, idle == IdleOutput::Zero, true};
		}
		if (!on) {
			stopped = false;
			shots = 0;
		}
		else if (reset)
			shots = (shots + 1) % kMaxShots;
		if (reset)
			stopped = false;
		else if (on && !stopped && wrapped) {
			stopped = true;
			stopAt(t);
			return {heldAt(idle), false, true, idle == IdleOutput::Zero, false};
		}
		if (stopped)
			return {heldAt(idle), false, false, idle == IdleOutput::Zero, false};
		return {t, wrapped, false, false, false};
	}

	// Shots since it was turned on; 0 while it's off. Every shot plays the
	// same cycle, so random values chosen per cycle go by this too.
	int64_t count() const {
		return shots;
	}

private:
	// Added to a time held just short of a cycle's end, a larger count would
	// round it up into the next cycle
	static constexpr int64_t kMaxShots = 1 << 20;

	// The cycle that played ends just short of the boundary at t
	void stopAt(double t) {
		heldFirst = std::floor(t) - 1.0;
		heldLast = std::floor(t) - 1e-9;
	}

	double heldAt(IdleOutput idle) const {
		return idle == IdleOutput::First ? heldFirst : heldLast;
	}

	bool applied = false;
	bool stopped = false;
	int64_t shots = 0;
	double heldFirst = 0.0;
	double heldLast = 0.0;
};

}  // namespace shapes
