// Descartes: the tempo of the clock at CLOCK, which TEMPO follows so that the
// internal clock carries on at it when the cable is unpatched. Rack-free.
#pragma once

#include "../shapes/TriggerTempo.hpp"
#include "DescartesEngine.hpp"
#include <cmath>

namespace descartes {

class ClockTempo {
public:
	// Once per sample. `resolution`: 0/1/2 = 4/8/24 PPQN
	void process(bool patched, bool rise, int resolution, double dt) {
		// Averaged over a beat, so swung and jittery clocks read steady
		ppqn_ = kTicksPerBeat / ticksPerClock(resolution);
		pulses_.setWindow(ppqn_);
		if (patched)
			pulses_.process(rise, dt);
		else if (pulses_.seenEdge)
			pulses_.reset();
	}

	// Where TEMPO goes, given where it is and its CV (which adds to it, so is
	// taken off). It stays put while there's no steady clock to read.
	float knob(float now, float octaves, float min, float max) const {
		const double bpm = pulses_.bpm(4 * ppqn_);
		if (bpm <= 0.0)
			return now;
		float k = float(bpm) * std::exp2(-octaves);
		k = k < min ? min : k > max ? max : k;
		// A change too small to hear leaves the knob still
		return std::fabs(k - now) < kDeadBand ? now : k;
	}

private:
	static constexpr int kTicksPerBeat = 24;
	static constexpr float kDeadBand = 0.02f;
	shapes::TriggerTempoOf<kTicksPerBeat> pulses_;
	int ppqn_ = 4;
};

}  // namespace descartes
