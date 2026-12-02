#pragma once
// amp_drive.hpp — Onbetap's Amp drive: a post-filter gain stage into a
// symmetric soft saturator, like Filtomika's master amp drive. Rack-free.
//
// Knob 0..1 maps to 0..+19 dB of gain (exp2, computed at modulate rate,
// once per voice via gainFor). The saturator is kCeiling·tanhish(v·g/
// kCeiling), unity slope at 0, so small signals see the full gain; tanhish
// clamps at 3, so the output never exceeds kCeiling. The ceiling is fitted
// to Filtomika's master amp drive (THD at -20 dBFS, Amp 1: 1.3 %; Onbetap
// new voicing 1.6 %): most of that distortion is the output VCA's, which
// follows this stage, so the saturator itself only rounds off hot peaks.
//
// Continuity: the saturated path is crossfaded in over the first kFadeKnob
// of the knob (by the smoothed gain), so at unity gain the output is v·1
// and nothing steps when the knob leaves or returns to 0. On the way back
// to 0 the gain's slew has a minimum step, so it lands on exactly 1.0 and
// the bypass takes over where both paths give the same value. At knob 0 the
// stage is skipped (process returns its input bit for bit).
// One instance per voice per stereo side.
#include "OnbetapFilter.hpp"
#include <algorithm>
#include <cmath>

namespace onbetap {

struct AmpDrive {
	static constexpr float kSpanDb = 19.f;     // gain at knob 1
	static constexpr float kCeiling = 24.f;    // saturator output bound (V)
	static constexpr float kFadeKnob = 0.05f;  // saturation fully in by this knob value
	static constexpr float kMinStep = 1e-6f;   // minimum gain step on the way back to 1

	float gainTarget = 1.f;
	float gain = 1.f;
	float alpha = 1.f;     // one-pole gain smoothing per sample; 1 = none
	bool active = false;   // false: bypassed, process() is a passthrough
	float fadeInv = 1.f / (gainFor(kFadeKnob) - 1.f);   // crossfade weight per unit of gain above 1

	// Knob (plus CV, any value; clamped to [0, 1]) to linear gain. Exactly
	// 1 at knob 0.
	static float gainFor(float knob) {
		knob = std::clamp(knob, 0.f, 1.f);
		return knob > 0.f ? std::exp2(knob * (kSpanDb / 6.0206f)) : 1.f;
	}

	void setAlpha(float a) { alpha = a; }
	void setGainTarget(float g) {
		gainTarget = g;
		if (g != 1.f)
			active = true;
	}
	void setGain01(float knob) { setGainTarget(gainFor(knob)); }

	// Jump straight to the target gain (voice reset).
	void snap() {
		gain = gainTarget;
		active = gainTarget != 1.f;
	}

	float process(float v) {
		if (!active)
			return v;
		if (gainTarget == 1.f) {
			// Returning to bypass: linear tail so gain reaches exactly 1.
			float step = std::max(alpha * (gain - 1.f), kMinStep);
			gain = std::max(1.f, gain - step);
			if (gain == 1.f) {
				active = false;
				return v;   // = the crossfade below at gain 1
			}
		}
		else {
			gain += alpha * (gainTarget - gain);
		}
		float x = v * gain;
		float w = std::min(1.f, std::max(0.f, (gain - 1.f) * fadeInv));
		float sat = kCeiling * OnbetapFilter::tanhish(x * (1.f / kCeiling));
		return x + w * (sat - x);
	}
};

} // namespace onbetap
