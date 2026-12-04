#pragma once
#include <cmath>

namespace shapes {

// What a stopped shape or take puts out
enum class IdleOutput { Last, First, Zero };

// "One-shot on Reset": a reset plays one cycle, then the shape stops until
// the next reset, holding its last or first value or going to 0 V. Turning
// it on or off should reset the cycle, so on plays a shot at once (or at the
// pulse a reset waits for).
class OneShot {
public:
	struct Step {
		double t;  // cycles since reset, held while stopped
		bool wrapped;  // a cycle start to act on (never while stopped)
		bool ended;  // the shot finished this sample
		bool zero;  // stopped with the outputs at 0 V
	};

	// Before the timebase steps: true when this sample turns it on or off
	bool switching(bool on) const {
		return applied != on;
	}

	// Called every sample with SPEED's step and whether a reset came.
	Step process(bool on, IdleOutput idle, double t, bool reset, bool wrapped) {
		if (on != applied) {
			applied = on;
			stopped = on;
			stopAt(last, false);
		}
		if (reset)
			stopped = false;
		else if (on && !stopped && wrapped) {
			stopped = true;
			// The cycle that played ends just short of this boundary
			stopAt(t, true);
			return {heldAt(idle), false, true, idle == IdleOutput::Zero};
		}
		if (stopped)
			return {heldAt(idle), false, false, idle == IdleOutput::Zero};
		last = t;
		return {t, wrapped, false, false};
	}

private:
	// Stopping at a cycle boundary holds the end of the cycle that played;
	// anywhere else, where it is. First holds that cycle's start.
	void stopAt(double t, bool atBoundary) {
		heldFirst = std::floor(t) - (atBoundary ? 1.0 : 0.0);
		heldLast = atBoundary ? std::floor(t) - 1e-9 : t;
	}

	double heldAt(IdleOutput idle) const {
		return idle == IdleOutput::First ? heldFirst : heldLast;
	}

	bool applied = false;
	bool stopped = false;
	double heldFirst = 0.0;
	double heldLast = 0.0;
	double last = 0.0;
};

}  // namespace shapes
