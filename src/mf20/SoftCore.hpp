#pragma once
/**
 * SoftCore.hpp: MF-20 "soft" filter core, fitted to Arturia Filter MS-20 Clean
 * (local/tools/ms20-blackbox/REPORT.md).
 *
 * Chain (hypotheses H2/H5/H6):
 *   [2x up] -> HP section (output HP + c·BP) -> LP section -> output soft clip
 *   -> [2x down] -> DC block -> low shelf.
 *
 * Each filter section is the OTA state-variable structure of MF20Filter,
 *   x1 = s1 + g·(in - x2 - 2·x1 + fb),  x2 = s2 + g·x1   (x1 = BP, x2 = LP)
 * with linear transfer functions (fb = k·x1)
 *   H_lp(s) = 1 / (s² + (2-k)s + 1)
 *   H_hp(s) = (s² + c·s) / (s² + (2-k)s + 1)      c = SoftParams::hpBpMix
 * The resonance feedback is nonlinear in the section's own LP output:
 *   fb = k · x1 · h((x2) / loopScale),   h(u) = 1 / (1 + u² + a·u|u| + q·u⁴)
 * i.e. k times the time derivative of a bounded curve of the LP output (the
 * Korg35/Sallen-Key arrangement, where the feedback is a highpassed copy of a
 * saturated output). This form is DC-free (the derivative of a periodic signal
 * has zero mean), so it adds H2 without DC, as measured; the a·u|u| term makes
 * the curve asymmetric (H2), q sets how hard it saturates. A curve on k·x1
 * alone (the first plan) can't match: at 220 Hz the BP signal is too small to
 * give the measured H3 while keeping the measured compression at the cutoff.
 * The implicit equation is solved with one Newton step from the previous
 * sample's x1: 2 divides per section per internal sample.
 *
 * Level convention: +-1 internal = 5 V. No libm in the per-sample path; the
 * shelf and DC-block coefficients are computed in setSampleRate()/setParams().
 * Cost per internal sample and channel: 2 + 2 (sections) + 1 (output clip)
 * divides; at 2x that is 10 per host sample per channel, 20 per stereo voice.
 *
 * Bridge note: dirty/drive are accepted by the fitting bridge
 * (local/tools/ms20-blackbox/core_bridge.cpp) but unused until later tasks.
 */

#include "MF20Filter.hpp"
#include <cmath>
#include <algorithm>
#include "../shared/halfband.hpp"

namespace mf20 {

/** Odd rational soft saturator: s(v) = v·N/D with
      N = 1 + a v² + p v⁴,  D = 1 + (a + 1/3) v² + b |v|³ + c v⁴ + p |v|⁵.
    Bounded (|s| < 1, approaching 1 from below), monotone, slope 1 and cubic
    term -v³/3 at 0 like tanh (max error vs tanh 0.0096; fitted with
    v·s'/(1-s) >= 0.8 above 1, so the tail has no flat shoulder that float
    rounding could turn non-monotone), C² everywhere (the
    |v|³ term only breaks the third derivative at 0). One divide. */
namespace softsat {
inline constexpr float a = 0.5915743f, b = 0.4656791f, c = 0.01502828f, p = 1.142351f;
}

inline float softSatWithSlope(float v, float& slope);

inline float softSat(float v) {
	float slope;
	return softSatWithSlope(v, slope);
}

/** softSat and its slope from one divide. Above |v| = 1 it is evaluated as
    1 - R/D with R = D - |v|·N expanded (the p|v|⁵ terms cancel exactly), so
    float rounding near the asymptote stays far below the curve's own
    increments (monotone in float). */
inline float softSatWithSlope(float v, float& slope) {
	using namespace softsat;
	constexpr float a3 = a + 1.f / 3.f;
	const float x = std::fabs(v), x2 = x * x, x3 = x2 * x;
	const float N = 1.f + x2 * (a + p * x2);
	const float D = 1.f + x2 * a3 + x3 * (b + p * x2) + c * x2 * x2;
	const float dD = x * (2.f * a3 + x * (3.f * b + 5.f * p * x2) + 4.f * c * x2);
	const float invD = 1.f / D;
	float s;
	if (x <= 1.f) {
		s = x * N * invD;
		slope = (1.f + x2 * (3.f * a + 5.f * p * x2) - s * dD) * invD;
	} else {
		const float R = 1.f - x + x2 * a3 + x3 * (b - a) + c * x2 * x2;
		const float dR = -1.f + x * (2.f * a3 + x * (3.f * (b - a) + 4.f * c * x));
		s = 1.f - R * invD;
		slope = (R * dD - dR * D) * invD * invD;
	}
	return std::copysign(s, v);
}

/** Plain-data parameter block. Field order is mirrored by softparams.py in the
    fitting tools (local/tools/ms20-blackbox); add new fields at the END and
    update both. */
struct SoftParams {
	float shelfHz         = 210.f;   // low-shelf corner (post-filter bass lift, H6)
	float shelfDb         = 5.f;     // low-shelf gain
	float hpBpMix         = 0.75f;   // c in HP + c·BP (H5)
	float pitchOffset     = 33.77f;  // cents, applied to both cutoffs in SoftCore::cutoffToG (T15: ring 2% sharp)
	float limitKnobScale  = 0.686f;  // H3: Limit on multiplies the knob by this
	int   oversample      = 2;       // internal rate: 1 or 2 (2: 47-tap halfband pair)
	float loopScale       = 0.6962f; // LP level (internal units) where the feedback curve bends
	float loopAsym        = 0.685f;  // a in h(u): asymmetry (H2), 0..1
	float loopQuart       = 3.463f;  // q in h(u): hardness of the saturation
	float outClip         = 1.191f;  // output soft-clip level (internal units)
	// Task 7 (fitted, params/soft_v2.json)
	float taperK0         = 0.f;     // taper: k at knob 0
	float taperX1         = 0.72f;   // taper knee (knob), just past the onset
	float taperK1         = 2.016f;  // taper: k at the knee
	float taperK2         = 2.65f;   // taper: k at knob 1 (Limit off)
	float loopScaleOff    = 1.07f;   // Limit off multiplies loopScale by this (H3)
	float topDampHz       = 8472.f;  // top octave: LP k pulled toward topPivotK as the cutoff rises (0 = off)
	float topDampPow      = 2.176f;  // steepness of that pull, w(hz) = 1/(1 + (hz/topDampHz)^pow)
	float topPivotK       = 1.636f;  // k the top octave tends to
	float topCeilHz       = 12500.f; // LP cutoff soft ceiling (0 = off), see SoftCore::lpCutoffToG
	float topCeilPow      = 5.f;     // sharpness of the ceiling
	float topPitchQ       = 1085.f;  // cents per unit of (2 - k)·(1 - w(hz)): low-Q peaks sit higher up top
	float pitchQ          = 85.8f;   // cents per unit of (2 - k), all cutoffs: low-Q peaks sit higher
};

/** Resonance taper: knob [0,1] -> loop gain k (small-signal self-oscillation
    at k = 2). Two linear segments, fitted (Task 7): (0, taperK0) ->
    (taperX1, taperK1) -> (1, taperK2). The lower segment is a straight line
    k = 2.8·knob through the +10/+20 dB calibration (T7) and the onset at
    about 0.715 (T8); peak 0 is k = 0 (Arturia: -5.6 dB at a 1 kHz cutoff, as
    1/(2 - k) with the shelf gives for k = 0). The flatter upper segment sets
    how hard the filter self-oscillates at knob 1 (T8: level and the -42 cent
    pitch drop). Limit on multiplies the knob by limitKnobScale first (H3),
    which keeps k <= 2.8·0.686 = 1.92, below oscillation. No libm. */
inline float softKnobToK(float knob, bool limit, const SoftParams& p) {
	float x = limit ? knob * p.limitKnobScale : knob;
	x = std::clamp(x, 0.f, 1.f);
	const float x1 = std::clamp(p.taperX1, 1e-3f, 1.f - 1e-3f);
	if (x <= x1) return p.taperK0 + (p.taperK1 - p.taperK0) * x / x1;
	return p.taperK1 + (p.taperK2 - p.taperK1) * (x - x1) / (1.f - x1);
}

/** Pivot weight w(hz) = 1/(1 + (hz/topDampHz)^topDampPow) (1 = no top-octave effect). */
inline float softTopWeight(float hz, const SoftParams& p) {
	if (!(p.topDampHz > 0.f)) return 1.f;
	return 1.f / (1.f + std::pow(std::max(hz, 0.f) / p.topDampHz, p.topDampPow));
}

inline float softTopK(float k, float hz, const SoftParams& p) {
	if (!(p.topDampHz > 0.f)) return k;
	return p.topPivotK + (k - p.topPivotK) * softTopWeight(hz, p);
}

class SoftCore {
public:
	static constexpr float kDcBlockHz = 3.f;
	/** Section inputs are clamped to this (80 V) so absurd inputs can't push
	    the Newton step out of float range. */
	static constexpr float kInMax = 16.f;
	/** Loop gain ceiling inside the solve: keeps its denominator positive. */
	static constexpr float kMaxK = 3.5f;
	/** snapStates() threshold (1e-9 = -180 dBFS). */
	static constexpr float kSnapLevel = 1e-9f;

	SoftCore() { updateCoefs(); }

	void reset() {
		hp1 = hp2 = hpX = lp1 = lp2 = lpX = 0.f;
		dcX = dcY = 0.f;
		sh1 = sh2 = 0.f;
		up.reset();
		down.reset();
	}

	void setSampleRate(float fs) {
		sampleRate = fs;
		updateCoefs();
	}

	void setParams(const SoftParams& p) {
		params = p;
		updateCoefs();
	}

	const SoftParams& getParams() const { return params; }

	/** Limit resonance: besides the knob scale (softKnobToK), Limit on keeps
	    the fitted loopScale and Limit off widens it by loopScaleOff (H3: at
	    equal small-signal gain Limit on compresses up to 2.3 dB more). */
	void setLimit(bool on) {
		limit = on;
		updateCoefs();
	}
	bool getLimit() const { return limit; }

	/** Internal (oversampled) rate. */
	float internalRate() const { return sampleRate * (float)os; }

	/** Prewarp gain at the internal rate for a cutoff in Hz, including
	    pitchOffset (cents). Call at modulate rate, not per sample. */
	float cutoffToG(float hz) const {
		return MF20Filter::cutoffToG(hz * pitchRatio, internalRate());
	}

	/** Per-voice LP settings, computed at modulate rate from the cutoff label
	    (Hz) and the Peak knob: g for the solve and the loop gain k. */
	struct LpSet {
		float g, k;
	};
	LpSet lpSettings(float hz, float knob) const {
		LpSet s;
		s.k = softTopK(softKnobToK(knob, limit, params), hz, params);
		s.g = lpCutoffToG(hz, s.k);
		return s;
	}

	/** LP cutoff for loop gain k: the label is raised by
	    (pitchQ + topPitchQ·(1 - w(hz)))·max(0, 2 - k) cents (Arturia's
	    moderate-Q peak sits higher than its ring, more so with rising cutoff;
	    T5 at 300 Hz and 3 kHz, T15), then put
	    through a soft ceiling
	      hz' = hz / (1 + (hz/topCeilHz)^n)^(1/n),  n = topCeilPow,
	    so the resonance stops rising near topCeilHz (H4, §13). Modulate rate. */
	float lpCutoffToG(float hz, float k = 2.f) const {
		if (k < 2.f) {
			const float q = params.pitchQ + params.topPitchQ * (1.f - softTopWeight(hz, params));
			hz *= std::exp2(q * (2.f - k) / 1200.f);
		}
		if (params.topCeilHz > 0.f) {
			const float n = std::max(params.topCeilPow, 0.5f);
			hz = hz / std::pow(1.f + std::pow(std::max(hz, 0.f) / params.topCeilHz, n), 1.f / n);
		}
		return cutoffToG(hz);
	}

	/** LP section at the internal rate: g and k from lpSettings(). */
	float processLP(float in, float g, float k) {
		float x1, x2, fb;
		section(clampIn(in), g, k, lp1, lp2, lpX, x1, x2, fb);
		return x2;
	}

	/** HP section at the internal rate (H5): output = HP + c·BP. */
	float processHP(float in, float g, float k) {
		in = clampIn(in);
		float x1, x2, fb;
		section(in, g, k, hp1, hp2, hpX, x1, x2, fb);
		return in - 2.f * x1 + fb - x2 + params.hpBpMix * x1;
	}

	/** Output soft clip (internal rate). */
	float processClip(float in) const { return outClip * softSat(in * invOutClip); }

	/** DC block followed by the low shelf (host rate). */
	float processPost(float in) {
		float y = in - dcX + dcR * dcY;
		dcX = in;
		dcY = y;
		float o = shB0 * y + sh1;
		sh1 = shB1 * y - shA1 * o + sh2;
		sh2 = shB2 * y - shA2 * o;
		return o;
	}

	/** Full chain, one host sample: HP -> LP -> clip at the internal rate,
	    then DC block -> shelf. g values from cutoffToG. */
	float process(float in, float gHp, float kHp, float gLp, float kLp) {
		if (os == 2) {
			float u[2];
			up.process(in, u);
			const float a = stage(u[0], gHp, kHp, gLp, kLp);
			const float b = stage(u[1], gHp, kHp, gLp, kLp);
			return processPost(down.process(a, b));
		}
		return processPost(stage(in, gHp, kHp, gLp, kLp));
	}

	bool stateFinite() const {
		return std::isfinite(hp1) && std::isfinite(hp2) && std::isfinite(hpX)
		    && std::isfinite(lp1) && std::isfinite(lp2) && std::isfinite(lpX)
		    && std::isfinite(dcX) && std::isfinite(dcY) && std::isfinite(sh1) && std::isfinite(sh2);
	}

	/** Flush denormal-sized state to zero. Call occasionally (e.g. per block). */
	void snapDenormals() {
		for (float* s : {&hp1, &hp2, &hpX, &lp1, &lp2, &lpX, &dcX, &dcY, &sh1, &sh2})
			if (std::fabs(*s) < 1e-20f) *s = 0.f;
	}

	/** Self-start policy (decision 4): no dither, and once every filter state
	    is below kSnapLevel (-180 dBFS) the loop and post-filter states are set
	    to exactly 0, so a silent input stays silent even above the
	    oscillation point. Call at modulate rate. Denormals are flushed too. */
	void snapStates() {
		float m = 0.f;
		for (float s : {hp1, hp2, hpX, lp1, lp2, lpX, dcX, dcY, sh1, sh2})
			m = std::max(m, std::fabs(s));
		if (m < kSnapLevel) {
			hp1 = hp2 = hpX = lp1 = lp2 = lpX = 0.f;
			dcX = dcY = sh1 = sh2 = 0.f;
		} else {
			snapDenormals();
		}
	}

private:
	float sampleRate = 48000.f;
	SoftParams params;
	int os = 2;
	float pitchRatio = 1.f;
	bool limit = true;
	float invLoopScale = 1.f, loopAsym = 0.f, loopQuart = 0.f;
	float outClip = 1.f, invOutClip = 1.f;

	// TPT states and previous x1 (Newton start): HP section, LP section
	float hp1 = 0.f, hp2 = 0.f, hpX = 0.f, lp1 = 0.f, lp2 = 0.f, lpX = 0.f;
	// DC blocker
	float dcX = 0.f, dcY = 0.f, dcR = 0.999f;
	// Low shelf: RBJ biquad (Q = 1/sqrt 2), transposed direct form II
	float shB0 = 1.f, shB1 = 0.f, shB2 = 0.f, shA1 = 0.f, shA2 = 0.f;
	float sh1 = 0.f, sh2 = 0.f;
	robotboy::HalfbandUp up;
	robotboy::HalfbandDown down;

	static float clampIn(float v) { return std::clamp(v, -kInMax, kInMax); }

	float stage(float in, float gHp, float kHp, float gLp, float kLp) {
		return processClip(processLP(processHP(in, gHp, kHp), gLp, kLp));
	}

	/** Feedback gain curve h(u) = 1/(1 + u² + a·u|u| + q·u⁴) and dh/du. One divide. */
	void bell(float u, float& h, float& dh) const {
		const float au = std::fabs(u), u2 = u * u;
		const float D = 1.f + u2 + loopAsym * u * au + loopQuart * u2 * u2;
		const float dD = 2.f * u + 2.f * loopAsym * au + 4.f * loopQuart * u2 * u;
		h = 1.f / D;
		dh = -dD * h * h;
	}

	/** One section. Solves x1·(1+g)² - g·k·x1·h(x2/S) = s1 + g·(in - s2),
	    x2 = s2 + g·x1, by one Newton step from the previous x1 (xp), i.e.
	    linearising φ(x) = x·h(s2 + g·x) there. Exact for the linear case.
	    fb = k·φ at the solution (linearised), for the HP output. k is clamped
	    to kMaxK so the denominator can't reach 0. */
	void section(float in, float g, float k, float& s1, float& s2, float& xp,
	             float& x1, float& x2, float& fb) const {
		k = std::min(k, kMaxK);
		const float A = (1.f + g) * (1.f + g);
		const float rhs = s1 + g * (in - s2);
		const float x0 = xp;
		float h, dh;
		bell((s2 + g * x0) * invLoopScale, h, dh);
		dh *= invLoopScale;
		// dφ/dx; h <= 1, so clamping at 1 keeps the denominator >= 1 + g(2-k) + g² > 0
		// for k < 4 and bounds a stray Newton step from an extreme state.
		const float dphi = std::clamp(h + x0 * g * dh, -2.f, 1.f);
		const float phi0 = x0 * h;
		const float gk = g * k;
		x1 = (rhs + gk * (phi0 - dphi * x0)) / (A - gk * dphi);
		x2 = s2 + g * x1;
		fb = k * (phi0 + dphi * (x1 - x0));
		s1 = 2.f * x1 - s1;
		s2 = 2.f * x2 - s2;
		xp = x1;
	}

	void updateCoefs() {
		const double pi = 3.14159265358979323846;
		os = params.oversample == 2 ? 2 : 1;
		pitchRatio = std::exp2(params.pitchOffset / 1200.f);
		const float scale = params.loopScale * (limit ? 1.f : std::max(params.loopScaleOff, 1e-3f));
		invLoopScale = 1.f / std::max(scale, 1e-3f);
		loopAsym = std::clamp(params.loopAsym, -1.f, 1.f);
		loopQuart = std::max(params.loopQuart, 0.f);
		outClip = std::max(params.outClip, 1e-3f);
		invOutClip = 1.f / outClip;
		dcR = 1.f - (float)(2.0 * pi * kDcBlockHz / sampleRate);
		const double A = std::pow(10.0, params.shelfDb / 40.0);
		const double hz = std::min((double)params.shelfHz, 0.45 * sampleRate);
		const double w = 2.0 * pi * hz / sampleRate;
		const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * 0.70710678118654752);
		const double sq = 2.0 * std::sqrt(A) * alpha;
		const double a0 = (A + 1) + (A - 1) * cw + sq;
		shB0 = (float)(A * ((A + 1) - (A - 1) * cw + sq) / a0);
		shB1 = (float)(2 * A * ((A - 1) - (A + 1) * cw) / a0);
		shB2 = (float)(A * ((A + 1) - (A - 1) * cw - sq) / a0);
		shA1 = (float)(-2 * ((A - 1) + (A + 1) * cw) / a0);
		shA2 = (float)(((A + 1) + (A - 1) * cw - sq) / a0);
	}
};

} // namespace mf20
