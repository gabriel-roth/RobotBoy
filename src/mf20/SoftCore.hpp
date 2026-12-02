#pragma once
/**
 * SoftCore.hpp: MF-20 "soft" filter core, fitted to Arturia Filter MS-20 Clean
 * (local/tools/ms20-blackbox/REPORT.md).
 *
 * Chain (hypotheses H2/H5/H6):
 *   [2x up] -> HP section (output HP + c·BP) -> LP section -> output soft clip
 *   [-> output saturation, High/Ultra] -> [2x down] -> DC block -> low shelf.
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
 * Drive (decision 2): [hard clip, ADAA] before the upsampler, host rate,
 * 1 divide worst case. Dirty (H7): asymmetric saturation of the LP section's
 * integrator input, 1 more divide per LP sample (sectionDirty), plus its own
 * output clip and loop scale. Worst case per stereo voice per host sample:
 * 2·(1 + 2·(2 + 3 + 1)) = 26 divides (Clean without drive: 20).
 */

#include "MF20Filter.hpp"
#include <cmath>
#include <algorithm>
#include "../shared/halfband.hpp"
#include "../shared/dsp_utils.hpp"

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
	float hpBpMix         = 0.944f;  // c in HP + c·BP (H5; refitted on T11, Task 8)
	float pitchOffset     = 33.77f;  // cents, applied to both cutoffs in SoftCore::cutoffToG (T15: ring 2% sharp)
	float limitKnobScale  = 0.686f;  // H3: Limit on multiplies the knob by this
	int   oversample      = 2;       // internal rate: 1, 2, 4 or 8 (else 2). 2: 47-tap halfband pair; 4/8 add one/two 15-tap inner pairs
	float loopScale       = 0.6962f; // LP level (internal units) where the feedback curve bends
	float loopAsym        = 0.685f;  // a in h(u): asymmetry (H2), 0..1
	float loopQuart       = 3.463f;  // q in h(u): hardness of the saturation
	float outClip         = 1.191f;  // output soft-clip level (internal units)
	// Task 7 (fitted, params/soft_v2.json)
	float taperK0         = 0.f;     // taper: k at knob 0
	float taperX1         = 0.72f;   // taper knee (knob), just past the onset
	float taperK1         = 2.016f;  // taper: k at the knee
	float taperK2         = 2.65f;   // taper: k at knob 1 (unused since Task 3: Limit on stays below taperX1)
	float loopScaleOff    = 0.864f;  // Clean, Limit off: multiplies loopScale (Task 3: the Drop's self-osc level)
	float topDampHz       = 8472.f;  // top octave: LP k pulled toward topPivotK as the cutoff rises (0 = off)
	float topDampPow      = 2.176f;  // steepness of that pull, w(hz) = 1/(1 + (hz/topDampHz)^pow)
	float topPivotK       = 1.636f;  // k the top octave tends to
	float topCeilHz       = 12500.f; // LP cutoff soft ceiling (0 = off), see SoftCore::lpCutoffToG
	float topCeilPow      = 5.f;     // sharpness of the ceiling
	float topPitchQ       = 1085.f;  // cents per unit of (2 - k)·(1 - w(hz)): low-Q peaks sit higher up top
	float pitchQ          = 85.8f;   // cents per unit of (2 - k), all cutoffs: low-Q peaks sit higher
	// Task 8 (fitted, params/soft_v3.json)
	float hpKnobScale     = 1.126f;  // unused since Task 3 (was the Limit-off HP knob scale, T11 onset 0.635)
	float predistLevel    = 0.408f;  // pre-filter hard clip level (internal units), any drive > 1
	float dirtyLevel      = 0.5909f; // Dirty: LP integrator-input saturation level (internal units)
	float dirtyBias       = 0.6475f; // Dirty: asymmetry of that saturation (H2, DC)
	float dirtyOutClip    = 0.1517f; // Dirty: output soft-clip level
	float dirtyLoopScale  = 0.1721f; // Dirty: multiplies loopScale
	float hpLimitScale    = 1.007f;  // HP taper with Limit on: knob scale (replaces hpKnobScale)
	float dirtyKnee       = 0.4889f; // Dirty output clip: linear up to this fraction of dirtyOutClip
	// Task 3 (The Drop, Limit off; fitted, params/soft_drop.json). The Limit-off
	// taper is three linear segments through (0, K0) (X1, K1) (X2, K2) (1, K3);
	// Limit on reads none of these.
	float offK0           = 0.f;     // Clean (OTA ~ Drop MS2)
	float offX1           = 0.5943f;
	float offK1           = 1.761f;
	float offX2           = 0.975f;
	float offK2           = 1.99f;
	float offK3           = 2.05f;
	float dirtyOffK0      = 0.f;     // Dirty (Korg35 ~ Drop MS1)
	float dirtyOffX1      = 0.6897f;
	float dirtyOffK1      = 1.7315f;
	float dirtyOffX2      = 0.975f;
	float dirtyOffK2      = 1.9878f;
	float dirtyOffK3      = 2.05f;
	float dirtyLoopScaleOff = 6.98f; // Dirty, Limit off: multiplies loopScale·dirtyLoopScale (loopScaleOff is Clean only)
	float offPitchOffset  = 0.f;     // Limit off: replaces pitchOffset (cents; The Drop oscillates on the cutoff)
	float dirtyOffClipScale = 4.f;   // Dirty, Limit off: multiplies dirtyLevel and dirtyOutClip (headroom for the Drop's level)
	float offTopPitchQ    = 150000.f; // Limit off, k > 2: cutoff raised by this·(k - 2)·r^2.5 cents, r = hz / internal rate (Clean)
	float dirtyOffTopPitchQ = 122000.f; // the same for Dirty
};

/** Resonance taper: knob [0,1] -> loop gain k (small-signal self-oscillation
    at k = 2). Two linear segments, fitted (Task 7): (0, taperK0) ->
    (taperX1, taperK1) -> (1, taperK2). The lower segment is a straight line
    k = 2.8·knob through the +10/+20 dB calibration (T7) and the onset at
    about 0.715 (T8); peak 0 is k = 0 (Arturia: -5.6 dB at a 1 kHz cutoff, as
    1/(2 - k) with the shelf gives for k = 0). The flatter upper segment sets
    how hard the filter self-oscillates at knob 1 (T8: level and the -42 cent
    pitch drop). Limit on multiplies the knob by limitKnobScale first (H3),
    which keeps k <= 2.8·0.686 = 1.92, below oscillation. Limit off uses its
    own three-segment taper fitted to Cytomic The Drop (Task 3,
    softOffKnobToK): +10 / +20 dB at the Drop's knob positions, then a steep
    last segment that crosses k = 2 at about 0.98; Clean and Dirty have
    their own points (Drop MS2 / MS1). Taper fields taperX1/K1/K2 only
    apply with Limit on. No libm. */
inline float softOffKnobToK(float x, const SoftParams& p, bool dirty) {
	const float k0 = dirty ? p.dirtyOffK0 : p.offK0, k1 = dirty ? p.dirtyOffK1 : p.offK1;
	const float k2 = dirty ? p.dirtyOffK2 : p.offK2, k3 = dirty ? p.dirtyOffK3 : p.offK3;
	const float x1 = std::clamp(dirty ? p.dirtyOffX1 : p.offX1, 1e-3f, 1.f - 2e-3f);
	const float x2 = std::clamp(dirty ? p.dirtyOffX2 : p.offX2, x1 + 1e-3f, 1.f - 1e-3f);
	if (x <= x1) return k0 + (k1 - k0) * x / x1;
	if (x <= x2) return k1 + (k2 - k1) * (x - x1) / (x2 - x1);
	return k2 + (k3 - k2) * (x - x2) / (1.f - x2);
}

inline float softKnobToK(float knob, bool limit, const SoftParams& p, bool dirty = false) {
	if (!limit) return softOffKnobToK(std::clamp(knob, 0.f, 1.f), p, dirty);
	float x = knob * p.limitKnobScale;
	x = std::clamp(x, 0.f, 1.f);
	const float x1 = std::clamp(p.taperX1, 1e-3f, 1.f - 1e-3f);
	if (x <= x1) return p.taperK0 + (p.taperK1 - p.taperK0) * x / x1;
	return p.taperK1 + (p.taperK2 - p.taperK1) * (x - x1) / (1.f - x1);
}

/** HP resonance taper. Limit on (T11): the knob is scaled by hpLimitScale,
    clamped to 1, and goes through the LP taper, which multiplies it by
    limitKnobScale, so the HP can't reach k = 2 either (the same structural
    guarantee as the LP, T9). Limit off (Task 3): the LP's Drop taper, knob
    unscaled, so the HP too self-oscillates only at the knob top
    (hpKnobScale, the Arturia fit's earlier HP onset, is no longer used).
    No libm. */
inline float softHpKnobToK(float knob, bool limit, const SoftParams& p, bool dirty = false) {
	if (!limit) return softKnobToK(knob, false, p, dirty);
	return softKnobToK(std::min(knob * p.hpLimitScale, 1.f), true, p);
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
	/** Self-start dither (internal units, about -112 dBFS), alternating sign
	    at the host rate. Not smaller (Task 3): Dirty's integrator saturation
	    takes S(b + v/L) - S(b) in float, which loses inputs below about
	    1e-7·L, and with 1e-7 the Dirty loop failed to start at some cutoffs. */
	static constexpr float kSelfStartDither = 1e-5f;

	SoftCore() { updateCoefs(); }

	void reset() {
		hp1 = hp2 = hpX = lp1 = lp2 = lpX = 0.f;
		pdPrev = 0.f;
		ditherSign = 1.f;
		dcX = dcY = 0.f;
		sh1 = sh2 = 0.f;
		resetResamplers();
	}

	/** Clears only the halfband rings: after an internal-rate change the
	    filter and post states carry on (a self-oscillating loop keeps
	    ringing) while the resamplers restart. */
	void resetResamplers() {
		up.reset();
		down.reset();
		up4.reset();
		down4.reset();
		up8.reset();
		down8.reset();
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

	/** Self-start (Limit off): adds a tiny alternating dither to the core
	    input so the loop starts from silence above the oscillation point,
	    and snapStates() only flushes denormals. Off: silence stays silent. */
	void setSelfStart(bool on) { selfStart = on; }
	bool getSelfStart() const { return selfStart; }

	/** Dirty (H7): an extra asymmetric saturation at the LP section's
	    integrator input (strong H2 and DC once the signal sits above the
	    cutoff or rings at it; resonance collapses with level), a harder
	    output clip and its own loop scale. Costs one more divide per LP
	    section sample. */
	void setDirty(bool on) {
		dirty = on;
		updateCoefs();
	}
	bool getDirty() const { return dirty; }

	/** Drive (decision 2): pre-filter hard clip, the hardware's ESP order.
	    Drive 1x..8x is gain G = drive² (0..36 dB), into a hard clip at
	    ±predistLevel, with first-order ADAA at the host rate. Drive <= 1
	    bypasses the stage exactly. The fit (T14) put the clip level at the
	    same place for every drive (a drive-dependent level fitted to an
	    exponent of 0.015); the level is predistLevel from drive 1.5 up and
	    fades in from 8x that at drive 1 (updateDrive), so there is no step
	    just above 1x. Drive exactly 1 still bypasses the stage. */
	void setDrive(float d) {
		drive = d;
		updateDrive();
	}
	float getDrive() const { return drive; }

	/** Output saturation at the internal rate (the higher Quality tiers):
	    robotboy::outputSaturate's curve (identity to 8 V, knee to 11.7 V)
	    applied after the output clip, before decimation, with unitVolts
	    volts per internal unit. 0 = off (the default; the caller then
	    saturates at the host rate). Rational knee: no libm, one divide only
	    above the knee. */
	void setOutputSaturation(float unitVolts) {
		satOn = unitVolts > 0.f;
		satScale = satOn ? unitVolts : 1.f;
		invSatScale = 1.f / satScale;
		satKnee = 8.f * invSatScale;
	}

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
	/** Per-voice HP settings (H5 section, own taper): g and k. Modulate rate. */
	LpSet hpSettings(float hz, float knob) const {
		LpSet s;
		s.k = softHpKnobToK(knob, limit, params, dirty);
		s.g = cutoffToG(hz);
		return s;
	}

	LpSet lpSettings(float hz, float knob) const {
		LpSet s;
		// Limit off skips the top-octave pivot: The Drop's taper is the same
		// at 10 kHz as at 1 kHz, and it self-oscillates there at full level.
		s.k = limit ? softTopK(softKnobToK(knob, true, params), hz, params)
		            : softKnobToK(knob, false, params, dirty);
		s.g = lpCutoffToG(hz, s.k);
		return s;
	}

	/** LP cutoff for loop gain k: the label is raised by
	    (pitchQ + topPitchQ·(1 - w(hz)))·max(0, 2 - k) cents (Arturia's
	    moderate-Q peak sits higher than its ring, more so with rising cutoff;
	    T5 at 300 Hz and 3 kHz, T15), then put
	    through a soft ceiling
	      hz' = hz / (1 + (hz/topCeilHz)^n)^(1/n),  n = topCeilPow,
	    so the resonance stops rising near topCeilHz (H4, §13). Limit off keeps
	    only the pitchQ term (Task 3). Modulate rate. */
	float lpCutoffToG(float hz, float k = 2.f) const {
		if (!limit) {
			// Limit off (Task 3, The Drop): no top-octave terms and no ceiling;
			// the Drop tracks its cutoff to 17 kHz. Above k = 2 the discrete
			// loop's oscillation falls flat as the cutoff nears the internal
			// Nyquist (about (k - 2)·r^2.5, r = hz / internal rate, the same at
			// every sample rate); offTopPitchQ raises the cutoff to match.
			if (k < 2.f) {
				hz *= std::exp2(params.pitchQ * (2.f - k) / 1200.f);
			} else {
				const float q = dirty ? params.dirtyOffTopPitchQ : params.offTopPitchQ;
				const float r = std::min(std::max(hz, 0.f) / internalRate(), 0.2f);
				hz *= std::exp2(q * (k - 2.f) * r * r * std::sqrt(r) / 1200.f);
			}
			return cutoffToG(hz);
		}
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
		if (dirty)
			sectionDirty(clampIn(in), g, k, lp1, lp2, lpX, x1, x2, fb);
		else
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
	float processClip(float in) const {
		if (!dirty) return outClip * softSat(in * invOutClip);
		// Dirty: linear below the knee (Arturia Dirty is clean up to about
		// -14 dBFS), softSat above it up to dirtyOutClip. C1 at the knee.
		const float a = std::fabs(in);
		if (a <= dKnee) return in;
		return std::copysign(dKnee + dRange * softSat((a - dKnee) * invDRange), in);
	}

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
		if (driveOn)
			in = predist(in);
		else
			pdPrev = in;
		if (selfStart) {
			ditherSign = -ditherSign;
			in += ditherSign * kSelfStartDither;
		}
		if (os == 2) {
			float u[2];
			up.process(in, u);
			const float a = stage(u[0], gHp, kHp, gLp, kLp);
			const float b = stage(u[1], gHp, kHp, gLp, kLp);
			return processPost(down.process(a, b));
		}
		if (os == 4) {
			float u[2];
			up.process(in, u);
			float m[2];
			for (int j = 0; j < 2; ++j) {
				float q[2];
				up4.process(u[j], q);
				const float a = stage(q[0], gHp, kHp, gLp, kLp);
				const float b = stage(q[1], gHp, kHp, gLp, kLp);
				m[j] = down4.process(a, b);
			}
			return processPost(down.process(m[0], m[1]));
		}
		if (os == 8) {
			float u[2];
			up.process(in, u);
			float m[2];
			for (int j = 0; j < 2; ++j) {
				float q[2], r[2][2];
				up4.process(u[j], q);
				float h[2];
				for (int i = 0; i < 2; ++i) {
					up8.process(q[i], r[i]);
					const float a = stage(r[i][0], gHp, kHp, gLp, kLp);
					const float b = stage(r[i][1], gHp, kHp, gLp, kLp);
					h[i] = down8.process(a, b);
				}
				m[j] = down4.process(h[0], h[1]);
			}
			return processPost(down.process(m[0], m[1]));
		}
		return processPost(stage(in, gHp, kHp, gLp, kLp));
	}

	bool stateFinite() const {
		return std::isfinite(hp1) && std::isfinite(hp2) && std::isfinite(hpX)
		    && std::isfinite(lp1) && std::isfinite(lp2) && std::isfinite(lpX)
		    && std::isfinite(dcX) && std::isfinite(dcY) && std::isfinite(sh1) && std::isfinite(sh2)
		    && std::isfinite(pdPrev);
	}

	/** Flush denormal-sized state to zero. Call occasionally (e.g. per block). */
	void snapDenormals() {
		for (float* s : {&hp1, &hp2, &hpX, &lp1, &lp2, &lpX, &dcX, &dcY, &sh1, &sh2})
			if (std::fabs(*s) < 1e-20f) *s = 0.f;
	}

	/** Self-start policy (decision 4, selfStart off): no dither, and once every filter state
	    is below kSnapLevel (-180 dBFS) the loop and post-filter states are set
	    to exactly 0, so a silent input stays silent even above the
	    oscillation point. Call at modulate rate. Denormals are flushed too. */
	void snapStates() {
		if (selfStart) {
			snapDenormals();
			return;
		}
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
	bool selfStart = false;
	float ditherSign = 1.f;
	bool dirty = false;
	bool satOn = false;
	float satScale = 1.f, invSatScale = 1.f, satKnee = 8.f;
	float invLoopScale = 1.f, loopAsym = 0.f, loopQuart = 0.f;
	float outClip = 1.f, invOutClip = 1.f;
	// Dirty: integrator-input saturation σ(v) = L·(S(v/L + b) - S(b))/S'(b), S = softSat
	float dKnee = 0.f, dRange = 1.f, invDRange = 1.f;
	float dL = 1.f, invDL = 1.f, dB = 0.f, dSb = 0.f, invDSlope = 1.f;
	// Pre-filter drive (host rate): previous raw input, gain, clip level
	bool driveOn = false;
	float drive = 1.f;
	float pdPrev = 0.f, pdGain = 1.f, pdClip = 1.f;

	// TPT states and previous x1 (Newton start): HP section, LP section
	float hp1 = 0.f, hp2 = 0.f, hpX = 0.f, lp1 = 0.f, lp2 = 0.f, lpX = 0.f;
	// DC blocker
	float dcX = 0.f, dcY = 0.f, dcR = 0.999f;
	// Low shelf: RBJ biquad (Q = 1/sqrt 2), transposed direct form II
	float shB0 = 1.f, shB1 = 0.f, shB2 = 0.f, shA1 = 0.f, shA2 = 0.f;
	float sh1 = 0.f, sh2 = 0.f;
	robotboy::HalfbandUp up;
	robotboy::HalfbandDown down;
	robotboy::HalfbandUpInner up4, up8;      // 2x -> 4x, 4x -> 8x
	robotboy::HalfbandDownInner down4, down8;

	static float clampIn(float v) { return std::clamp(v, -kInMax, kInMax); }

	/** Hard clip at ±pdClip of G·x with first-order ADAA:
	      y = (F(u) - F(u_prev)) / (u - u_prev),  F(u) = u²/2 (|u| <= C), C|u| - C²/2.
	    Both samples on one side of the knee have closed forms (±C, or the
	    midpoint inside), so the divide only runs across the knee, where F is
	    small enough for float. One divide worst case. */
	float predist(float x) {
		const float C = pdClip;
		const float u = pdGain * x, up = pdGain * pdPrev;
		pdPrev = x;
		if (u >= C && up >= C) return C;
		if (u <= -C && up <= -C) return -C;
		if (std::fabs(u) <= C && std::fabs(up) <= C) return 0.5f * (u + up);
		const float d = u - up;
		if (std::fabs(d) < 1e-6f) return std::clamp(0.5f * (u + up), -C, C);
		auto F = [C](float v) {
			const float a = std::fabs(v);
			return a <= C ? 0.5f * v * v : C * a - 0.5f * C * C;
		};
		return (F(u) - F(up)) / d;
	}

	float stage(float in, float gHp, float kHp, float gLp, float kLp) {
		const float y = processClip(processLP(processHP(in, gHp, kHp), gLp, kLp));
		if (!satOn || std::fabs(y) <= satKnee) return y;
		return robotboy::outputSaturate(y * satScale) * invSatScale;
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

	/** LP section in Dirty: as section(), with the integrator input
	    v = in - x2 - 2·x1 + fb put through σ. Linearised at the previous x1
	    (one Newton step on both σ and the loop curve):
	      x1 = (s1 + g·σ0 + g·σ'·x0·B) / (1 + g·σ'·B),  B = g + 2 - k·φ'
	    which is section()'s solve when σ is the identity. σ' is clamped to
	    [0, 1], so with φ' <= 1 and k <= kMaxK the denominator stays >= 0.43.
	    3 divides (bell, σ, solve). */
	void sectionDirty(float in, float g, float k, float& s1, float& s2, float& xp,
	                  float& x1, float& x2, float& fb) const {
		k = std::min(k, kMaxK);
		const float x0 = xp;
		float h, dh;
		bell((s2 + g * x0) * invLoopScale, h, dh);
		dh *= invLoopScale;
		const float dphi = std::clamp(h + x0 * g * dh, -2.f, 1.f);
		const float phi0 = x0 * h;
		const float v0 = in - s2 - (g + 2.f) * x0 + k * phi0;
		float sl;
		const float sv = softSatWithSlope(v0 * invDL + dB, sl);
		const float sig0 = dL * (sv - dSb) * invDSlope;
		const float sig1 = std::clamp(sl * invDSlope, 0.f, 1.f);
		const float B = g + 2.f - k * dphi;
		const float gsB = g * sig1 * B;
		x1 = (s1 + g * sig0 + gsB * x0) / (1.f + gsB);
		x2 = s2 + g * x1;
		fb = k * (phi0 + dphi * (x1 - x0));
		s1 = 2.f * x1 - s1;
		s2 = 2.f * x2 - s2;
		xp = x1;
	}

	void updateDrive() {
		driveOn = drive > 1.f;
		if (!driveOn) return;
		const float d = std::min(drive, 8.f);
		pdGain = d * d;
		// The clip fades in over drive 1..1.5: at 1.01 the level is 8x the
		// fitted one, so a hot signal that drive 1 passes isn't hard-clipped.
		const float t = std::clamp(1.f - (d - 1.f) / 0.5f, 0.f, 1.f);
		pdClip = std::max(params.predistLevel, 1e-4f) * (1.f + 7.f * t * t);
	}

	void updateCoefs() {
		const double pi = 3.14159265358979323846;
		os = (params.oversample == 1 || params.oversample == 4 || params.oversample == 8) ? params.oversample : 2;
		pitchRatio = std::exp2((limit ? params.pitchOffset : params.offPitchOffset) / 1200.f);
		const float off = limit ? 1.f : std::max(dirty ? params.dirtyLoopScaleOff : params.loopScaleOff, 1e-3f);
		const float scale = params.loopScale * off * (dirty ? std::max(params.dirtyLoopScale, 1e-3f) : 1.f);
		invLoopScale = 1.f / std::max(scale, 1e-3f);
		loopAsym = std::clamp(params.loopAsym, -1.f, 1.f);
		loopQuart = std::max(params.loopQuart, 0.f);
		outClip = std::max(params.outClip, 1e-3f);
		invOutClip = 1.f / outClip;
		// Dirty, Limit off: the integrator saturation and the output clip
		// scale together (with dirtyLoopScaleOff), so the oscillation can
		// reach the Drop's level without bending its pitch.
		const float dHead = limit ? 1.f : std::max(params.dirtyOffClipScale, 1e-3f);
		const float dClip = std::max(params.dirtyOutClip * dHead, 1e-3f);
		dKnee = dClip * std::clamp(params.dirtyKnee, 0.f, 0.95f);
		dRange = dClip - dKnee;
		invDRange = 1.f / dRange;
		dL = std::max(params.dirtyLevel * dHead, 1e-3f);
		invDL = 1.f / dL;
		dB = std::clamp(params.dirtyBias, -0.95f, 0.95f);
		float slb;
		dSb = softSatWithSlope(dB, slb);
		invDSlope = 1.f / slb;
		updateDrive();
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
