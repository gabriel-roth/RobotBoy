#pragma once
// wasp_dsp_utils.hpp — shared math for the Vespid Wasp VCF core.
// Constants and derivations: tests/vespid_ref/fitted_constants.md
#include <cmath>
#include <algorithm>
#include "../shared/halfband.hpp"

namespace wasp {

// tanh approximant x*(27+x^2)/(27+9x^2), exact-valued and slope-continuous
// at the |x|=3 handoff to +/-1 (tanh(3)=0.995). This rational form is
// exactly monotone, which railClamp's knee requires — a polynomial fit
// cannot be (tanh's flat top means any equioscillating fit wiggles where
// the true slope reaches 0), so railClamp stays on this while the solver
// hot path uses the divide-free *Fast variants below.
inline float tanhApprox(float x) {
	if (x >  3.f) return 1.f;
	if (x < -3.f) return -1.f;
	float x2 = x*x;
	return x*(27.f + x2)/(27.f + 9.f*x2);
}
// tanh(x)/x with the same regions; limit 1 at 0.
inline float tanhXdX(float x) {
	float ax = std::fabs(x);
	if (ax > 3.f) return 1.f/ax;
	float x2 = x*x;
	return (27.f + x2)/(27.f + 9.f*x2);
}

// Divide-free solver-path variants: tanh(x)/x on
// |x| <= 3 as a degree-6 polynomial in u = x^2, fit to the rational
// (27+u)/(27+9u) with p(0)=1 and p(9)=1/3 pinned (Lawson-weighted LSQ).
// Max |err| vs the rational is 7.3e-4 — an order below the rational's own
// 1.7e-2 deviation from true tanh(x)/x, so the model's accuracy envelope is
// unchanged; the fit's ~1e-2-scale slope wiggle near the flat top is why
// railClamp does NOT use it (see above). What it buys: the rational's
// data-dependent division is a real VDIV.F32 (~15 unpipelined cycles) on
// the Cortex-A7, and WaspFilter evaluates a tanh form ~5-9 times per
// sample; 6 MACs replace each. The |x| > 3 branches keep their exact
// values (and tanhXdXFast its division, but that branch is cold: the SVF
// states are rail-bounded well inside |c*v| < 3 in both modes).
inline float tanhXdXPoly(float u) {
	return 1.f + u * (-2.904068241e-01f + u * (8.330604482e-02f
			 + u * (-1.755631983e-02f + u * (2.332610259e-03f
			 + u * (-1.692783618e-04f + u * 5.060250050e-06f)))));
}
inline float tanhApproxFast(float x) {
	if (x >  3.f) return 1.f;
	if (x < -3.f) return -1.f;
	return x * tanhXdXPoly(x*x);
}
inline float tanhXdXFast(float x) {
	float ax = std::fabs(x);
	if (ax > 3.f) return 1.f/ax;
	return tanhXdXPoly(x*x);
}

// H1(s) resonance-network pole-zero, Delta-Y closed form,
// bilinear-transformed at the internal rate. rho = resonance pot 0..1.
struct H1Coeffs { float beta0, beta1, alpha1; };
inline H1Coeffs computeH1(float rho, float fsInt) {
	constexpr float R3=27e3f, R4=27e3f, R13=1e6f, R14=1e3f, R15=100e3f,
					Rres=50e3f, C7=0.22e-6f;
	float s1 = rho*Rres + R14, s2 = (1.f-rho)*Rres, s3 = R13 + R15;
	float tot = s1 + s2 + s3;
	float Ra = s1*s3/tot, Rb = s2*s3/tot, Rc = s1*s2/tot;
	float Za = Ra, Zc = Rc + R4;
	float b1 = R3*Rb*C7, b0 = R3;
	float a1 = C7*(Rb*(Za+Zc) + Za*Zc), a0 = Za + Zc;
	float K = 2.f*fsInt, d = a0 + a1*K;
	return { (b0 + b1*K)/d, (b0 - b1*K)/d, (a0 - a1*K)/d };
}

// Halfband resamplers live in src/shared/halfband.hpp (shared with MF-20).
using robotboy::kHbN;
using robotboy::kHalfbandTaps;
using robotboy::kHbInnerN;
using robotboy::kHalfbandTapsInner;
using robotboy::kHbCenter;
using robotboy::kHbHalf;
using robotboy::kHbCenterDelay;
using robotboy::HalfbandUpT;
using robotboy::HalfbandDownT;
using robotboy::HalfbandUp;
using robotboy::HalfbandDown;
using robotboy::HalfbandUpInner;
using robotboy::HalfbandDownInner;

// Soft rail clamp: identity until within 0.3 V of a rail, tanh knee beyond.
inline float railClamp(float v, float vHi, float vLo) {
	constexpr float w = 0.3f, invW = 1.f / w;
	float hi = vHi - w, lo = -vLo + w;
	if (v > hi) return hi + w*tanhApprox((v - hi)*invW);
	if (v < lo) return lo - w*tanhApprox((lo - v)*invW);
	return v;
}

} // namespace wasp
