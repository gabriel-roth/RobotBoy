#pragma once
// new_voicing.hpp — Onbetap's new voicing: the modulate-rate control laws
// fitted to Cherry Audio Filtomika (spec 2026-12-01-onbetap-filtomika-match,
// targets O1–O7). Rack-free; everything here runs once per voice per
// modulate block, not per sample.
//
//   newResK        resonance knob → small-signal damping k (taper, O3)
//   newCutoffLog   label log2 Hz → effective log2 Hz: a resonance-dependent
//                  pitch offset (O1, O6, O7)
//   newDriveGains  Drive knob → input gain, constant makeup, no VCA push (O4)
#include "OnbetapFilter.hpp"
#include "drive.hpp"
#include <algorithm>
#include <cmath>

namespace onbetap {

struct NewVoicing {
	// ---- O3: resonance taper. k at the knob nodes, linear between. -------
	static constexpr int kTaperN = 13;
	static constexpr float kTaperKnob[kTaperN] = {
		0.f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 0.94f, 0.96f, 1.f };
	// Knob 0.3…0.94 from the reference's peak heights through the analog
	// 2-pole peak formula (they land within 0.1 dB at 1 kHz); 0 and 0.1
	// raised from 0.79/0.71 to keep the res-0 slope rows; 0.96 is the
	// onset, 1.0 sets how fast oscillation starts (80 Hz within ~1 s).
	static constexpr float taperK[kTaperN] = {
		0.92f, 0.73f, 0.6273f, 0.5475f, 0.4651f, 0.3852f, 0.3067f,
		0.2237f, 0.1424f, 0.0624f, 0.0148f, -0.008f, -0.1f };

	// ---- O1/O6/O7: pitch offset in cents, by cutoff (log2 Hz nodes) at
	// three resonance anchors (knob 0, kMidKnob, kOscKnob and above). ------
	static constexpr int kPitchN = 9;
	static constexpr float kPitchLog[kPitchN] = {   // 80 Hz … 20 kHz
		6.321928f, 7.321928f, 8.228819f, 9.321928f, 9.965784f,
		11.287712f, 12.287712f, 13.287712f, 14.287712f };
	static constexpr float kMidKnob = 0.7f;
	static constexpr float kOscKnob = 0.95f;
	// Low: BP centre on the label at res 0. Mid: the response peak's flat
	// offset at +12 dB. Osc: cancels the loop's own flat pitch at the
	// limiter level (about −131 cents, from the integrator windows; less at
	// the top at 2x) and lands on the reference's −22…−97 cents. The discretisation's share
	// differs by oversampling above 2.5 kHz, hence the 4x row.
	static constexpr float centsLow[kPitchN] = { 0.f, 0.f, 0.f, 0.f, 20.f, 15.f, 30.f, 15.f, 0.f };
	static constexpr float centsMid[kPitchN] = {
		10.f, -20.f, -28.f, -45.f, -49.f, -48.f, -48.f, -48.f, -48.f };
	static constexpr float centsOsc[kPitchN] = {
		109.3f, 109.3f, 97.1f, 82.4f, 74.1f, 54.7f, 32.1f, -13.2f, -13.2f };
	static constexpr float centsOsc4[kPitchN] = {
		109.3f, 109.3f, 97.1f, 82.4f, 74.1f, 58.8f, 45.9f, 28.6f, 28.6f };

	// ---- O4: Drive gain law (dB) and the output stage. -------------------
	static constexpr float kDriveBaseDb = -0.2f;   // gain at Drive 0
	static constexpr float kDriveSpanDb = 12.f;    // added at Drive 1
	static constexpr float kDriveCurve = 3.5f;   // ln(1 + c·d) / ln(1 + c)
	// Output VCA bound (V), C·tanhish(v/C): sets full-Drive gain and THD at
	// 0 dBFS (7.1 dB, 17 %) and keeps the self-oscillation near sine.
	static constexpr float kOutCeiling = 10.f;

	// ---- O5: notch residue, a BP leak into the notch sum. -----------------
	static constexpr float kNotchBp = 0.037f;

	static float interp(const float* xs, const float* ys, int n, float x) {
		if (x <= xs[0]) return ys[0];
		for (int i = 1; i < n; i++)
			if (x < xs[i])
				return ys[i - 1] + (ys[i] - ys[i - 1]) * (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
		return ys[n - 1];
	}

	static float newResK(float knob) {
		return interp(kTaperKnob, taperK, kTaperN, std::clamp(knob, 0.f, 1.f));
	}

	static float pitchCents(float labelLog, float knob, bool os4) {
		float lo = interp(kPitchLog, centsLow, kPitchN, labelLog);
		float mid = interp(kPitchLog, centsMid, kPitchN, labelLog);
		float osc = interp(kPitchLog, os4 ? centsOsc4 : centsOsc, kPitchN, labelLog);
		if (knob <= kMidKnob)
			return lo + (mid - lo) * (std::max(knob, 0.f) * (1.f / kMidKnob));
		float t = std::min((knob - kMidKnob) * (1.f / (kOscKnob - kMidKnob)), 1.f);
		return mid + (osc - mid) * t;
	}

	// No explicit top-octave flattening (O6): the oversampled chain already
	// reads below the reference above 12 kHz (label 20 kHz → BP centre
	// 16.9 kHz against Filtomika's 18.7 kHz).
	static float newCutoffLog(float labelLog, float knob, bool os4) {
		return labelLog + pitchCents(labelLog, knob, os4) * (1.f / 1200.f);
	}

	static DriveGains newDriveGains(float drive) {
		drive = std::clamp(drive, 0.f, 1.f);
		float db = kDriveBaseDb + kDriveSpanDb * std::log1p(kDriveCurve * drive)
		                          / std::log1p(kDriveCurve);
		float gain = std::exp2(db * (1.f / 6.0206f));
		return { gain / (OnbetapFilter::kGin * kOutScale), kOutScale, 1.f };
	}
};

} // namespace onbetap
