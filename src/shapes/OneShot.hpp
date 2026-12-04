#pragma once
#include <cmath>

namespace shapes {

// "One-shot on Reset": a reset plays one cycle, which then holds at its end
// until the next reset. Turning it on holds the cycle where it is; turning
// it off lets it run again.
class OneShot {
public:
	struct Step {
		double t;  // cycles since reset, held while stopped
		bool wrapped;  // a cycle start to act on (never while holding)
		bool ended;  // the shot finished this sample
	};

	// Called every sample with SPEED's step and whether a reset came.
	Step process(bool on, double t, bool reset, bool wrapped) {
		if (on != applied) {
			applied = on;
			holding = on;
			held = last;
		}
		if (reset)
			holding = false;
		else if (on && !holding && wrapped) {
			holding = true;
			// Just short of the boundary: the end of the cycle that played
			held = std::floor(t) - 1e-9;
			return {held, false, true};
		}
		if (holding)
			return {held, false, false};
		last = t;
		return {t, wrapped, false};
	}

private:
	bool applied = false;
	bool holding = false;
	double held = 0.0;
	double last = 0.0;
};

}  // namespace shapes
