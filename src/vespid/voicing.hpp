#pragma once
// voicing.hpp — Vespid Character (voicing) mapping. Rack-free.
//
// Classic characters reproduce the original voicings bit-for-bit; the new
// ones carry their own ModeConfig and fPole so they can be tuned separately.

#include "WaspFilter.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wasp {

enum class Character { British = 0, German = 1, BritishClassic = 2, GermanClassic = 3 };

// Inverter bandwidth (Hz) feeding the kC2eff self-oscillation term.
// German 50 kHz: eager self-oscillation. British 60 kHz: its free-run
// threshold sits at ~55-60 kHz (fitted_constants.md), so 60 keeps the
// no-self-oscillation promise.
constexpr float kFPoleGerman = 50000.f;
constexpr float kFPoleBritish = 60000.f;
constexpr float kFPoleGermanNew = 50000.f;
// Unused by the new British control law (britishNewControls sets kC2).
constexpr float kFPoleBritishNew = 60000.f;

inline bool isClassic(Character c) { return c == Character::BritishClassic || c == Character::GermanClassic; }
inline bool isGerman(Character c) { return c == Character::German || c == Character::GermanClassic; }

// JSON "voicing": 0 = classic, 1 = new; British/German comes from "german".
// nullptr (key absent: a pre-voicing patch) or any other value = classic.
inline Character characterFromJson(bool german, const int* voicing) {
	bool isNew = voicing && *voicing == 1;
	if (isNew)
		return german ? Character::German : Character::British;
	return german ? Character::GermanClassic : Character::BritishClassic;
}

inline int voicingToJson(Character c) { return isClassic(c) ? 0 : 1; }

// Menu order: British, German, British classic, German classic (= enum order).
inline int characterToMenuIndex(Character c) { return int(c); }
inline Character characterFromMenuIndex(int i) {
	return (i >= 0 && i <= 3) ? Character(i) : Character::British;
}

inline const ModeConfig& modeFor(Character c) {
	switch (c) {
		case Character::British: return kBritishNew;
		case Character::German: return kGermanNew;
		case Character::BritishClassic: return kBritish;
		default: return kGerman;
	}
}

// Used by tests; Vespid::modulateImpl duplicates modeFor/fPoleFor inline for
// codegen reasons (classic bit-identity).
inline float fPoleFor(Character c) {
	switch (c) {
		case Character::British: return kFPoleBritishNew;
		case Character::German: return kFPoleGermanNew;
		case Character::BritishClassic: return kFPoleBritish;
		default: return kFPoleGerman;
	}
}

// ── British (new) control law ──────────────────────────────────────────────
// Modulate-rate design of the linear loop (fitted_constants.md, Rev 1):
//   D(s) = s^2 + lam*(H1(s) + kC2)*wc*s + lam*kR2*wc^2.
// The classic law (kC2 = inverter lag, wc = fc*wcComp) lets Re H1 set the
// damping, which leaves British with too much Q at res 0, too little above
// 0.75, no self-oscillation, and less resonance at low cutoffs (the C7
// network raises Re H1 there). New British picks a target Q for the knob
// (kBritishNewInvQ) and solves the two free terms at the knob frequency
// w = 2*pi*fc:
//   wc  so that Im D(jw) = 0 (H1's phase would otherwise pull the peak
//       sharp, by up to ~100 cents at 100 Hz), and
//   kC2 so that lam*(Re H1 + kC2)*wc = w/Q, the same Q at every cutoff.
// The H1 network keeps its diode pair, the British overload limiter, and
// its pot position (britishNewRhoH1) now only sets how hard the diodes
// limit: kC2 makes up the rest of the linear damping. Above res 0.985 the
// target 1/Q goes negative and British self-oscillates; the diodes hold
// the level.

// Target 1/Q by resonance knob, linear between knots. res 0: Q 0.53 (the
// reference's -5.5 dB at fc). 0.25..0.95: the reference's peak heights
// above the passband, 2.9/9.0/17.3/26.8/33.4 dB, through the 2-pole peak
// formula, then x1.047 (measured peaks sat ~0.4 dB above the design).
// 1/Q crosses zero at 0.985 (the self-oscillation threshold); -0.04 at
// res 1 starts oscillation within ~1 s from the seed noise even at 100 Hz.
struct InvQKnot { float res, invQ; };
constexpr InvQKnot kBritishNewInvQ[] = {
	{0.00f, 1.8836f}, {0.25f, 0.81376f}, {0.50f, 0.37768f}, {0.75f, 0.14321f},
	{0.90f, 0.047870f}, {0.95f, 0.022386f}, {0.985f, 0.f}, {1.00f, -0.04f},
};

inline float britishNewInvQ(float res) {
	constexpr int n = sizeof(kBritishNewInvQ) / sizeof(kBritishNewInvQ[0]);
	if (res <= kBritishNewInvQ[0].res) return kBritishNewInvQ[0].invQ;
	for (int i = 1; i < n; i++) {
		if (res <= kBritishNewInvQ[i].res) {
			const InvQKnot& a = kBritishNewInvQ[i - 1];
			const InvQKnot& b = kBritishNewInvQ[i];
			return a.invQ + (b.invQ - a.invQ) * (res - a.res) / (b.res - a.res);
		}
	}
	return kBritishNewInvQ[n - 1].invQ;
}

// H1 pot position: 0.62 up to res 0.9, then down to 0.25 at res 1. A
// lower position feeds more of BP to the diodes, so they limit earlier.
// 0.62 sets the resonance compression at res 0.9 (harmonic-8 gain of a
// 125 Hz saw at -14/-10/-6 dBFS within 1.2 dB of the reference's
// 20.9/15.9/12.6); 0.25 sets the self-oscillation level (~-21.5 dBFS).
constexpr float kBritishNewRhoH1 = 0.62f;
constexpr float kBritishNewRhoH1Osc = 0.25f;
inline float britishNewRhoH1(float res) {
	if (res <= 0.9f) return kBritishNewRhoH1;
	return kBritishNewRhoH1 + (kBritishNewRhoH1Osc - kBritishNewRhoH1) * (res - 0.9f) / 0.1f;
}

// H1(jw) of the resonance network (Delta-Y closed form, as computeH1 but
// analog): H1 = R3/Z1, Z1 = Za + Zc + Za*Zc/Zb, Zb = Rb + 1/(jw*C7).
struct H1Jw { float re, im; };
inline H1Jw h1AtJw(float rho, float w) {
	constexpr float R3 = 27e3f, R4 = 27e3f, R13 = 1e6f, R14 = 1e3f, R15 = 100e3f,
	                Rres = 50e3f, C7 = 0.22e-6f;
	float s1 = rho * Rres + R14, s2 = (1.f - rho) * Rres, s3 = R13 + R15;
	float tot = s1 + s2 + s3;
	float Za = s1 * s3 / tot, Rb = s2 * s3 / tot, Zc = s1 * s2 / tot + R4;
	float X = 1.f / (w * C7);
	float P = Za * Zc / (Rb * Rb + X * X);
	float zr = Za + Zc + P * Rb, zi = P * X;
	float d = R3 / (zr * zr + zi * zi);
	return { zr * d, -zi * d };
}

// ── German (new) control law ───────────────────────────────────────────────
// The classic German loop, D(s) = s^2 + lam*(H1 + kC2)*wc*s + lam*kR2*wc^2,
// with three faults fixed and its character (taper at 1 kHz, hot eager
// self-oscillation) kept:
//
// V4, HP level. The core's HP passband sits at lam*kR2 = 2.69x (+8.6 dB) the
// LP's; kGermanNewHpScale brings the HP output and the Mix blend's HP leg
// back to the LP level, which also puts the Mix notch back on the cutoff.
//
// V5, resonance rising with cutoff. kC2 = R3*C2*wc - kR2*wc/(2*pi*fPole)
// grows more negative in proportion to wc, so at 10 kHz the same knob had
// ~16x the Q of 1 kHz (+42 dB at res 0.5). Below res 0.5 the new law
// evaluates kC2 at min(fc, 1 kHz), so Q no longer depends on the cutoff
// above 1 kHz (and is unchanged below it). From res 0.5 to 0.7 the full,
// cutoff-proportional term fades back in, so high cutoffs still scream
// early (10 kHz from res ~0.65, 3 kHz from ~0.88) at classic's levels.
//
// V6, flat self-oscillation. Once the loop is unstable (1/Q < 0) the
// oscillation is rail-bounded, and its saturation pulls the pitch flat by an
// amount set by the oscillation level alone (the same at every cutoff: -240
// cents at -9.5 dBFS, -560 at -5, -810 at -2.8). The new law reads the
// voice's LP level (Channel::lpLevel) and raises the internal cutoff by the
// matching ratio while 1/Q <= 0, fading out just above. kC2 is computed before that, from the
// uncorrected cutoff, so the correction does not change the loop's damping.
constexpr float kGermanNewLam = kGermanNew.invA0 / (kGermanNew.nInv + kGermanNew.invA0);
constexpr float kGermanNewHpScale = 1.f / (kGermanNewLam * kGermanNew.kR2);
constexpr float kGermanNewFRef = 1000.f;   // V5: kC2 frozen above this cutoff...
constexpr float kGermanNewRes0 = 0.5f;     // ...up to this resonance,
constexpr float kGermanNewRes1 = 0.7f;     // fully cutoff-proportional from here.

// V6 correction fade width in 1/Q above the oscillation threshold.
constexpr float kGermanNewFadeInvQ = 0.02f;

// V6 pitch ratio by LP level (Channel::lpLevel: mean |raw LP|, volts),
// linear between knots.
struct PitchKnot { float level, ratio; };
constexpr PitchKnot kGermanNewPitch[] = {
	{0.00f, 1.00000f},
	{0.25f, 1.00696f},
	{0.50f, 1.07301f},
	{0.75f, 1.14737f},
	{1.00f, 1.25411f},
	{1.25f, 1.37395f},
	{1.50f, 1.50612f},
	{1.75f, 1.63769f},
	{2.00f, 1.75727f},
	{2.25f, 1.88230f},
};

inline float germanNewPitchRatio(float level) {
	constexpr int n = sizeof(kGermanNewPitch) / sizeof(kGermanNewPitch[0]);
	if (level <= kGermanNewPitch[0].level) return kGermanNewPitch[0].ratio;
	for (int i = 1; i < n; i++) {
		if (level <= kGermanNewPitch[i].level) {
			const PitchKnot& a = kGermanNewPitch[i - 1];
			const PitchKnot& b = kGermanNewPitch[i];
			return a.ratio + (b.ratio - a.ratio) * (level - a.level) / (b.level - a.level);
		}
	}
	return kGermanNewPitch[n - 1].ratio;
}

struct GermanNewControls { float fcInt, kC2, invQ; };

// fc: knob cutoff in Hz (after CV, clamped); res: knob + CV, 0..1 (also the
// H1 pot position, as in classic); lpLevel: the voice's Channel::lpLevel.
// Returns the internal cutoff (before the caller's fsInt ceiling), kC2, and
// the loop's analog 1/Q at the knob frequency (< 0: self-oscillating).
inline GermanNewControls germanNewControls(float fc, float res, float lpLevel) {
	const ModeConfig& m = kGermanNew;
	const float twoPi = 2.f * float(M_PI);
	float u = std::clamp((res - kGermanNewRes0) / (kGermanNewRes1 - kGermanNewRes0), 0.f, 1.f);
	float fLoop = fc <= kGermanNewFRef ? fc : kGermanNewFRef + (fc - kGermanNewFRef) * u;
	float wLoop = twoPi * fLoop * m.wcComp;
	float kC2 = 27e3f * 100e-12f * wLoop - m.kR2 * wLoop / (twoPi * kFPoleGermanNew);
	H1Jw h = h1AtJw(res, twoPi * fc);
	float invQ = (h.re + kC2) * std::sqrt(kGermanNewLam / m.kR2);
	float fcInt = fc * m.wcComp;
	// Full correction while oscillating (1/Q <= 0), fading to none at
	// 1/Q = kGermanNewFadeInvQ, so a resonance sweep through the threshold
	// glides instead of stepping (the decaying oscillation's level, and with
	// it the ratio, falls smoothly on its own).
	float w = std::clamp(1.f - invQ * (1.f / kGermanNewFadeInvQ), 0.f, 1.f);
	if (w > 0.f) {
		float ratio = 1.f + w * (germanNewPitchRatio(lpLevel) - 1.f);
		fcInt *= ratio;
		// The raise moves the oscillation up the H1 network's C7 slope, where
		// Re H1 is lower (strongly so at rho 1 below ~1 kHz): put back the
		// damping it had at the uncorrected pitch so the level stays put.
		H1Jw hOld = h1AtJw(res, twoPi * fc / ratio);
		kC2 += hOld.re - h.re;
	}
	return { fcInt, kC2, invQ };
}

// Seed noise for new British: white +/-1e-5 V signs from a 32-bit LCG
// (cheap, bit-identical between VCV and MetaModule), added to the
// module's alternating 1e-4 V dither. The dither alone has no energy below
// Nyquist, so self-oscillation could only start from a settings transient
// (with the knobs already in place, a 100 Hz cutoff never started). 1e-5
// keeps res 0.98 below -89 dBFS at every cutoff.
constexpr float kSeedNoiseV = 1e-5f;
struct SeedNoise {
	static constexpr uint32_t kSeed = 0x2545F491u;
	uint32_t s = kSeed;
	void reset() { s = kSeed; }
	float next() {
		s = s * 1664525u + 1013904223u;
		return (s & 0x80000000u) ? kSeedNoiseV : -kSeedNoiseV;
	}
};

struct BritishNewControls { float fcInt, kC2, rhoH1; };

// fc: knob cutoff in Hz (after CV, clamped); res: knob + CV, 0..1.
// Returns the internal cutoff (before the caller's fsInt ceiling), kC2,
// and the pot position to give computeH1.
inline BritishNewControls britishNewControls(float fc, float res) {
	const ModeConfig& m = kBritishNew;
	const float lam = m.invA0 / (m.nInv + m.invA0);
	const float twoPi = 2.f * float(M_PI);
	float rhoH1 = britishNewRhoH1(res);
	float w = twoPi * fc;
	H1Jw h = h1AtJw(rhoH1, w);
	// Im D(jw) = 0:  lam*kR2*wc^2 - lam*b*w*wc - w^2 = 0, b = Im H1(jw).
	float lb = lam * h.im;
	float wc = w * (lb + std::sqrt(lb * lb + 4.f * lam * m.kR2)) / (2.f * lam * m.kR2);
	// Damping: lam*(Re H1 + kC2)*wc = w/Q.
	float kC2 = britishNewInvQ(res) * w / (lam * wc) - h.re;
	return { wc / twoPi, kC2, rhoH1 };
}

} // namespace wasp
