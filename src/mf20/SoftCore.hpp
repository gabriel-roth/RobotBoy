#pragma once
/**
 * SoftCore.hpp: MF-20 "soft" filter core (linear skeleton).
 *
 * Chain (default per hypotheses H2/H5/H6):
 *   HP section (output HP + c·BP) -> LP section -> DC block -> low shelf.
 *
 * Each filter section is the OTA state-variable structure of MF20Filter, solved
 * linearly (no loop nonlinearity yet):
 *   H_lp(s) = 1 / (s² + (2-k)s + 1)
 *   H_hp(s) = (s² + c·s) / (s² + (2-k)s + 1)      c = SoftParams::hpBpMix
 * Later tasks add the loop nonlinearity, taper/Limit, Dirty and distortion here.
 *
 * Level convention: +-1 internal = 5 V. No libm in the per-sample path; the
 * shelf and DC-block coefficients are computed in setSampleRate()/setParams().
 * Cost: one divide per section per sample.
 *
 * Bridge note: limit/dirty/drive are accepted by the fitting bridge
 * (local/tools/ms20-blackbox/core_bridge.cpp) but unused until later tasks.
 */

#include "MF20Filter.hpp"
#include <cmath>
#include <algorithm>

namespace mf20 {

/** Plain-data parameter block. Field order is mirrored by softparams.py in the
    fitting tools (local/tools/ms20-blackbox); add new fields at the END and
    update both. */
struct SoftParams {
	float shelfHz         = 210.f;   // low-shelf corner (post-filter bass lift, H6)
	float shelfDb         = 5.f;     // low-shelf gain
	float hpBpMix         = 0.75f;   // c in HP + c·BP (H5)
	float pitchOffset     = 0.f;     // cents, applied to both cutoffs (bridge/host side)
	float limitKnobScale  = 0.686f;  // H3: Limit on multiplies the knob by this
	int   oversample      = 1;       // 1 or 2 (unused until a later task)
};

/** Resonance taper: knob [0,1] -> loop gain k (self-oscillation at k = 2).
    PLACEHOLDER (k = 2·knob), replaced in Task 7. Limit multiplies the knob by
    limitKnobScale before the taper. Call at modulate rate. */
inline float softKnobToK(float knob, bool limit, const SoftParams& p) {
	float x = limit ? knob * p.limitKnobScale : knob;
	x = std::clamp(x, 0.f, 1.f);
	return 2.f * x;
}

class SoftCore {
public:
	static constexpr float kDcBlockHz = 3.f;

	SoftCore() { updateCoefs(); }

	void reset() {
		hp1 = hp2 = lp1 = lp2 = 0.f;
		dcX = dcY = 0.f;
		sh1 = sh2 = 0.f;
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

	/** Prewarp gain for a cutoff in Hz, including pitchOffset (cents). Call at
	    modulate rate, not per sample. */
	float cutoffToG(float hz) const {
		return MF20Filter::cutoffToG(hz * pitchRatio, sampleRate);
	}

	/** LP section: g from cutoffToG, k = loop gain (0 .. 2). */
	float processLP(float in, float g, float k) {
		float x1, x2;
		section(in, g, k, lp1, lp2, x1, x2);
		return x2;
	}

	/** HP section (H5): output = HP + c·BP. */
	float processHP(float in, float g, float k) {
		float x1, x2;
		section(in, g, k, hp1, hp2, x1, x2);
		float hp = in - 2.f * x1 + k * x1 - x2;
		return hp + params.hpBpMix * x1;
	}

	/** DC block followed by the low shelf. */
	float processPost(float in) {
		float y = in - dcX + dcR * dcY;
		dcX = in;
		dcY = y;
		float o = shB0 * y + sh1;
		sh1 = shB1 * y - shA1 * o + sh2;
		sh2 = shB2 * y - shA2 * o;
		return o;
	}

	/** Full chain: HP -> LP -> DC block -> shelf. */
	float process(float in, float gHp, float kHp, float gLp, float kLp) {
		return processPost(processLP(processHP(in, gHp, kHp), gLp, kLp));
	}

	bool stateFinite() const {
		return std::isfinite(hp1) && std::isfinite(hp2) && std::isfinite(lp1) && std::isfinite(lp2)
		    && std::isfinite(dcX) && std::isfinite(dcY) && std::isfinite(sh1) && std::isfinite(sh2);
	}

	/** Flush denormal-sized state to zero. Call occasionally (e.g. per block). */
	void snapDenormals() {
		for (float* s : {&hp1, &hp2, &lp1, &lp2, &dcX, &dcY, &sh1, &sh2})
			if (std::fabs(*s) < 1e-20f) *s = 0.f;
	}

private:
	float sampleRate = 48000.f;
	SoftParams params;
	float pitchRatio = 1.f;

	// TPT states: HP section, LP section
	float hp1 = 0.f, hp2 = 0.f, lp1 = 0.f, lp2 = 0.f;
	// DC blocker
	float dcX = 0.f, dcY = 0.f, dcR = 0.999f;
	// Low shelf: RBJ biquad (Q = 1/sqrt 2), transposed direct form II
	float shB0 = 1.f, shB1 = 0.f, shB2 = 0.f, shA1 = 0.f, shA2 = 0.f;
	float sh1 = 0.f, sh2 = 0.f;

	static void section(float in, float g, float k, float& s1, float& s2, float& x1, float& x2) {
		float rhs = s1 + g * (in - s2);
		float D1 = (1.f + g) * (1.f + g) - g * k;
		x1 = rhs / D1;
		x2 = s2 + g * x1;
		s1 = 2.f * x1 - s1;
		s2 = 2.f * x2 - s2;
	}

	void updateCoefs() {
		const double pi = 3.14159265358979323846;
		pitchRatio = std::exp2(params.pitchOffset / 1200.f);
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
