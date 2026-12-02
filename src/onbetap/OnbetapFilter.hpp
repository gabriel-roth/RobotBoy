#pragma once
/**
 * OnbetapFilter.hpp — Polivoks VCF core (Onbetap)
 *
 * Model (circuit references: Filters.md, Onbetap: Sources):
 *
 * The Polivoks filter core is two К140УД12 programmable op-amps run open-loop
 * as current-controlled integrators (internal 30 pF comp caps; GBW ∝ Iset),
 * closed into a two-integrator state-variable loop by six resistors:
 *
 *   node = Gin·x + y₂ + k·y₁        current sum into the 1 kΩ node
 *   ẏ₁  = −ωc · N(node)            stage 1, inverting
 *   ẏ₂  = +ωc · N(y₁)              stage 2, non-inverting
 *
 * Everything is referred to stage-output scale and normalised so the diff-pair
 * linear window (±2·V_T at the pins × the 47k:1k divider ≈ ±2.4 V at outputs)
 * is ±1. N is the diff-pair saturator: slew limiting IS its rate ceiling
 * (SR = ωc·window), so one tanh-shaped N reproduces both regimes. The negative
 * window is 7% smaller (class-B output asymmetry → even harmonics).
 *
 * Linearised: s² + k·ωc·s + ωc², i.e. Q = 1/k. Resonance on the hardware
 * REMOVES damping (BP fed back through the pot): k spans ≈1.02 (pot at
 * minimum — the filter is never flatter than Q≈1) down past 0 (self-osc).
 *
 * States are limited at the output swing (Wasp DAFx-2022 result: limit the
 * STATES, not the output, or high-resonance behavior is wrong). Onbetap
 * models the diode-clamp mod (Elta "soft") rather than the factory's hard
 * rails: a saturating knee from 3.4 to 4.0.
 *
 * Discretization: TPT trapezoidal integrators; the two embedded saturators are
 * handled by secant-gain linearisation (N(v) ≈ n·v, n = N(v*)/v*), two fixed
 * passes (predict from states, refine at solved mids). With per-stage gains
 * g₁ = g·(1+m₁), g₂ = g·(1+m₂) (integrator mismatch, vintage mode):
 *
 *   y₁ = (s₁ − g₁n₁(Gin·x + off + s₂)) / (1 + g₁n₁(k + g₂n₂))
 *   y₂ = s₂ + g₂n₂·y₁
 *   HP = −N(node) (the saturated node signal = ẏ₁/ωc — physical, gritty)
 *   state update s = 2·mid − s, then the soft state limit.
 *
 * Denominator guard: cutoffToG clamps fc to 0.245·fsOs (0.49·Nyquist), so
 * g ≤ tan(0.245π) ≈ 0.97; with kEff ≥ −0.31 (module clamps) and n ∈ (0,1],
 * D stays ≥ ~0.47; the 0.05 floor below is cheap insurance regardless.
 *
 * off is a DC current injected at the node (per-unit offsets, ×48 noise gain;
 * vintage mode scales it with cutoff → sweep thump).
 *
 * Deep-overdrive guards: at extreme input drive the huge node swing swamps n1, collapsing the
 * loop's damping — the resonant mode comes unhooked and rings at ~cutoff
 * (a subsonic burst that swallows the note when cutoff is low), and the
 * asymmetric rectification DC can drag both states to the negative rail
 * where a hard-flat saturator would pass nothing (absolute silence). Two
 * guards, both inert in normal operation:
 *   - drive-gated state leak: pole kLeakPoleHz at full gate, gate =
 *     min(|xin|/8, 1) — zero-input self-oscillation is untouched at every
 *     cutoff because the gate keys on input depth, not frequency;
 *   - sat() keeps a kSatLeak residual slope beyond the tanhish clamp,
 *     so small-signal gain never reaches exactly zero (a real diff pair
 *     chokes asymptotically, never completely). tanhish itself stays exact
 *     (the output VCA's 9 V bound depends on it).
 *
 * New voicing: processGNew adds a resonance limiter (see kResLimit).
 *
 * Signal convention: normalised core units, window = ±1 ≈ 2.4 V physical.
 * The module wrapper owns volts↔core scaling, drive, oversampling, taps.
 */

#include <cmath>
#include <numbers>
#include <algorithm>

namespace onbetap {

class OnbetapFilter {
public:
	struct Out { float lp, bp, hp; };

	static constexpr float kSoftKnee = 3.4f;   // soft-limit knee start
	static constexpr float kSoftMax  = 4.0f;   // soft-limit asymptote
	static constexpr float kAsymNeg  = 0.93f;  // negative window ratio
	static constexpr float kGin      = 1.2f;   // Erica 47k/39k input ratio
	static constexpr float kLeakPoleHz = 15.f; // drive-gated state-leak pole
	// Below kLeakCornerHz the wrapper boosts the leak pole by corner/fc
	// (capped at kLeakBoostMax): stronger damping at the lowest cutoffs,
	// where deep-drive dropouts are otherwise audible. No effect at or above
	// the corner.
	static constexpr float kLeakCornerHz  = 80.f;
	static constexpr float kLeakBoostMax  = 4.f;
	static constexpr float kSatLeak    = 0.05f;// sat() slope beyond the clamp
	// Reciprocals: the MetaModule build has no -ffast-math, so a division
	// by a constant is a real divide on its Cortex-A7 unless precomputed.
	static constexpr float kInvAsymNeg  = 1.f / kAsymNeg;
	static constexpr float kInvSoftSpan = 1.f / (kSoftMax - kSoftKnee);

	static float cutoffToG(float fcHz, float fsOs) {
		float fc = std::clamp(fcHz, 0.5f, fsOs * 0.245f);
		return std::tan(std::numbers::pi_v<float> * fc / fsOs);
	}

	// Rational tanh approximation, exact ±1 at |x| = 3, hard-limited beyond.
	static float tanhish(float x) {
		x = std::clamp(x, -3.f, 3.f);
		float x2 = x * x;
		return x * (27.f + x2) / (27.f + 9.f * x2);
	}

	// Diff-pair saturator, asymmetric window (+1 / −kAsymNeg), with a
	// kSatLeak residual slope beyond the tanhish clamp (|v| > 3·window) so
	// small-signal gain never reaches exactly zero (rail-pin guard).
	static float sat(float v) {
		float lim  = (v >= 0.f) ? 3.f : -3.f * kAsymNeg;
		float core = (v >= 0.f) ? tanhish(v) : kAsymNeg * tanhish(v * kInvAsymNeg);
		float over = (v >= 0.f) ? std::max(v - lim, 0.f) : std::min(v - lim, 0.f);
		return core + kSatLeak * over;
	}

	// Secant gain sat(v)/v — the linearised per-sample gain. →1 as v→0.
	// Closed per-region forms: the division by v cancels inside the tanhish
	// window, and the rational regions are exactly 1 at 0, so no guard is
	// needed. In the leak regions `core` is a constant: exactly 1.0 at the
	// positive clamp (3·36/108) and −kAsymNeg at the negative one.
	static float satGain(float v) {
		if (v >= 0.f) {
			if (v <= 3.f) { float v2 = v * v; return (27.f + v2) / (27.f + 9.f * v2); }
			return (1.f + kSatLeak * (v - 3.f)) / v;
		}
		float w = v * kInvAsymNeg;
		if (w >= -3.f) { float w2 = w * w; return (27.f + w2) / (27.f + 9.f * w2); }
		return (-kAsymNeg + kSatLeak * (v + 3.f * kAsymNeg)) / v;
	}

	void setMismatch(float m1, float m2) { gs1 = 1.f + m1; gs2 = 1.f + m2; }
	void setOffset(float o) { off = o; }
	// Per-substep state-leak coefficient at full gate: 2π·kLeakPoleHz/fsOs.
	void setLeak(float l) { leak = l; }
	void reset() { s1 = s2 = 0.f; mRes = 0.f; }
	bool stateFinite() const { return std::isfinite(s1) && std::isfinite(s2); }

	Out processG(float in, float g, float kEff) {
		float g1 = g * gs1, g2 = g * gs2;
		float xin = kGin * in + off;

		// Pass 1: secant gains predicted from current states.
		float n1 = satGain(xin + s2 + kEff * s1);
		float n2 = satGain(s1);
		float y1 = solveY1(xin, g1, g2, kEff, n1, n2);
		float y2 = s2 + g2 * n2 * y1;
		// Pass 2: refine at the solved mids.
		n1 = satGain(xin + y2 + kEff * y1);
		n2 = satGain(y1);
		y1 = solveY1(xin, g1, g2, kEff, n1, n2);
		y2 = s2 + g2 * n2 * y1;

		float hp = -sat(xin + y2 + kEff * y1);

		s1 = 2.f * y1 - s1;
		s2 = 2.f * y2 - s2;
		if (leak > 0.f) {
			// Drive-gated: full leak only when the input swing is far beyond
			// the diff-pair window; zero input (self-osc) → zero leak.
			float gate = std::min(std::fabs(xin) * 0.125f, 1.f);
			float l = 1.f - leak * gate;
			s1 *= l; s2 *= l;
		}
		s1 = softLimit(s1);
		s2 = softLimit(s2);

		return { y2, y1, hp };
	}

	// New voicing's resonance limiter: damping that switches in above the
	// BP level kResLimit, slope kResDamp, i.e. node += kResDamp·dz(y₁) with
	// dz the dead zone |y₁| ≤ kResLimit. Self-oscillation settles just above
	// kResLimit, far below the integrator windows, so the loop stays near
	// linear: waveform near sine, level nearly independent of the knob, and
	// pitch near fc (the windows flatten it by about 130 cents, which
	// new_voicing.hpp's pitch law cancels), instead of the classic slew/rail
	// regime at 0.37·fc. Driven resonance compresses toward the same level.
	static constexpr float kResLimit = 0.5f;
	static constexpr float kResDamp  = 8.f;

	// Dead-zone secant dz(v)/v = max(0, 1 − kResLimit/|v|).
	static float dzGain(float v) {
		float av = std::fabs(v);
		return av > kResLimit ? 1.f - kResLimit / av : 0.f;
	}

	// New voicing core. Same loop, saturators and guards as processG, plus
	// the resonance limiter: kEff becomes kEff + kResDamp·m with m the
	// dead-zone secant, predicted from the previous sample in pass 1 and
	// refined at the pass-1 mid in pass 2. HP is the node signal through
	// pass 2's secant gain (−n₁·node), not a second sat(): one divide fewer,
	// which the limiter's secant spends. Same per-sample divide count as
	// processG.
	Out processGNew(float in, float g, float kEff) {
		float g1 = g * gs1, g2 = g * gs2;
		float xin = kGin * in + off;

		float kT = kEff + kResDamp * mRes;
		float n1 = satGain(xin + s2 + kT * s1);
		float n2 = satGain(s1);
		float y1 = solveY1(xin, g1, g2, kT, n1, n2);
		float y2 = s2 + g2 * n2 * y1;
		mRes = dzGain(y1);
		kT = kEff + kResDamp * mRes;
		n1 = satGain(xin + y2 + kT * y1);
		n2 = satGain(y1);
		y1 = solveY1(xin, g1, g2, kT, n1, n2);
		y2 = s2 + g2 * n2 * y1;

		float hp = -n1 * (xin + y2 + kT * y1);

		s1 = 2.f * y1 - s1;
		s2 = 2.f * y2 - s2;
		if (leak > 0.f) {
			float gate = std::min(std::fabs(xin) * 0.125f, 1.f);
			float l = 1.f - leak * gate;
			s1 *= l; s2 *= l;
		}
		s1 = softLimit(s1);
		s2 = softLimit(s2);

		return { y2, y1, hp };
	}

private:
	float mRes = 0.f;              // new voicing: limiter secant, last sample
	float s1 = 0.f, s2 = 0.f;      // BP, LP states
	float gs1 = 1.f, gs2 = 1.f;    // per-stage g scale (mismatch)
	float off = 0.f;               // node DC offset
	float leak = 0.f;              // gated state leak per substep (0 = off)

	float solveY1(float xin, float g1, float g2, float kEff,
				  float n1, float n2) const {
		float D = 1.f + g1 * n1 * (kEff + g2 * n2);
		D = std::max(D, 0.05f);
		return (s1 - g1 * n1 * (xin + s2)) / D;
	}

	static float softLimit(float v) {
		float av = std::fabs(v);
		if (av <= kSoftKnee) return v;
		float t = (av - kSoftKnee) * kInvSoftSpan;
		float lim = kSoftKnee + (kSoftMax - kSoftKnee) * t / (1.f + t);
		return v > 0.f ? lim : -lim;
	}
};

} // namespace onbetap
