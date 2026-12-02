#pragma once
// amp_drive.hpp — Onbetap's Amp drive: a post-filter gain stage into a
// symmetric soft saturator, like Filtomika's master amp drive. Rack-free.
//
// Knob 0..1 maps to 0..+19 dB of gain (exp2, computed at modulate rate in
// setGain01). The saturator is kCeiling·tanhish(v·gain/kCeiling), unity
// slope at 0, so small signals see the full gain; tanhish clamps at 3, so
// the output never exceeds kCeiling. At knob 0 the stage is skipped
// entirely (process returns its input bit for bit) once the smoothed gain
// has settled back to unity. One instance per voice per stereo side.
#include "OnbetapFilter.hpp"
#include <algorithm>
#include <cmath>

namespace onbetap {

struct AmpDrive {
	static constexpr float kSpanDb = 19.f;     // gain at knob 1
	static constexpr float kCeiling = 11.7f;   // saturator output bound (V)

	float gainTarget = 1.f;
	float gain = 1.f;
	float alpha = 1.f;     // one-pole gain smoothing per sample; 1 = none
	bool active = false;   // false: bypassed, process() is a passthrough

	void setAlpha(float a) { alpha = a; }

	// knob: Amp drive knob plus CV, any value; clamped to [0, 1] here.
	void setGain01(float knob) {
		knob = std::clamp(knob, 0.f, 1.f);
		if (knob > 0.f) {
			gainTarget = std::exp2(knob * (kSpanDb / 6.0206f));
			active = true;
		}
		else {
			gainTarget = 1.f;
		}
	}

	// Jump straight to the target gain (voice reset).
	void snap() {
		gain = gainTarget;
		active = gainTarget != 1.f;
	}

	float process(float v) {
		if (!active)
			return v;
		gain += alpha * (gainTarget - gain);
		// 1e-4 is 0.0009 dB, and above float's stall point for small alpha.
		if (gainTarget == 1.f && std::fabs(gain - 1.f) < 1e-4f) {
			gain = 1.f;
			active = false;
			return v;
		}
		return kCeiling * OnbetapFilter::tanhish(v * gain * (1.f / kCeiling));
	}
};

} // namespace onbetap
