// Descartes (Robot Boy): clock, reset, resolution and output-mode handling
// around the engine, Rack-free so it can be tested on its own. The module
// detects the edges and converts the knobs; this decides what the outputs do.
#pragma once

#include "DescartesEngine.hpp"

namespace descartes {

struct TransportOut {
	uint8_t triggers;  // bits 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER
	uint8_t accents;   // bits 0-2 = K, S, H accent
};

class Transport {
public:
	// Trigger-mode pulse length: 1 ms.
	void setSampleRate(float sampleRate) {
		int n = int(sampleRate * 0.001f + 0.5f);
		pulseSamples_ = n < 1 ? 1 : n;
	}

	// 0/1/2 = 4/8/24 PPQN. A change resets the pattern, as the firmware's
	// Reset() on a resolution change; the same value again does nothing.
	// Like any reset it releases a pending FREEZE unfreeze (by design).
	void setResolution(int resolution) {
		if (resolution < 0)
			resolution = 0;
		if (resolution > 2)
			resolution = 2;
		if (resolution == resolution_)
			return;
		resolution_ = resolution;
		engine_.reset();
	}
	int resolution() const { return resolution_; }

	// Gates: high from the evaluating rising edge to the clock's falling edge.
	// Triggers: 1 ms pulses.
	void setGateMode(bool gateMode) { gateMode_ = gateMode; }
	bool gateMode() const { return gateMode_; }

	Engine& engine() { return engine_; }

	// One sample. Edges are processed reset first, so a clock arriving with
	// Reset plays step 0. Reset itself fires nothing. Settings are read only
	// on a clock rise. Returns the outputs for this sample.
	TransportOut process(bool clockRise, bool clockFall, bool resetRise, const Settings& s) {
		if (resetRise)
			engine_.reset();
		if (clockFall && gateMode_)
			held_ = {0, 0};
		if (clockRise) {
			// A new rise clears first, so a clock that never fell can't leave
			// a gate up.
			held_ = {0, 0};
			pulseLeft_ = 0;
			StepOutput o = engine_.tick(s, ticksPerClock(resolution_));
			if (o.evaluated) {
				held_ = {o.triggers, o.accents};
				pulseLeft_ = pulseSamples_;
			}
		}
		TransportOut out = held_;
		if (!gateMode_) {
			if (pulseLeft_ > 0)
				--pulseLeft_;
			if (pulseLeft_ == 0)
				held_ = {0, 0};
		}
		return out;
	}

private:
	Engine engine_;
	TransportOut held_ = {0, 0};
	int pulseSamples_ = 48;
	int pulseLeft_ = 0;
	int resolution_ = 0;
	bool gateMode_ = false;
};

}  // namespace descartes
