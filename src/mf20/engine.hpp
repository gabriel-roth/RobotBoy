#pragma once
#include "MF20Filter.hpp"
#include "SoftCore.hpp"
#include "revision_json.hpp"
#include "../shared/dsp_utils.hpp"
#include <algorithm>

namespace mf20 {

// The two original models behind the classic revisions.
inline MF20Filter::Mode classicMode(Revision r) {
	return r == Revision::K35Classic ? MF20Filter::Mode::K35 : MF20Filter::Mode::OTA;
}

// Reference level of the new revisions (SoftCore is fitted with 1.0 = 0 dBFS
// = 5 V): 5 V enters at -12 dBFS and the output is scaled back, one pair of
// constants. 10^(-12/20) = 0.251189. The classic revisions are not scaled.
inline constexpr float kSoftRefLevel = 0.2511886f;
inline constexpr float kSoftInScale = 0.2f * kSoftRefLevel;          // volts -> internal
inline constexpr float kSoftOutScale = 5.f / kSoftRefLevel;          // internal -> volts

// True when the revision or Limit setting differs from what the voices were
// last given, so the module must modulate on this very sample instead of
// waiting up to 2.5 ms (the audio path would otherwise run the new core with
// the old family's slews).
inline bool revisionChangePending(Revision applied, bool appliedLimit, Revision want, bool wantLimit) {
	return applied != want || appliedLimit != wantLimit;
}

// Host-rate output stage of the new revisions. Standard: outputSaturate. High
// and Ultra already saturate inside the core, so a second knee would re-bend
// (and alias) the 8-11.7 V region; they get a plain safety clamp instead.
inline float softOutputCeiling(Quality q, float v) {
	if (q == Quality::Standard) return robotboy::outputSaturate(v);
	return std::clamp(v, -11.7f, 11.7f);
}

// True when the Quality setting differs from what the voices were last given.
inline bool qualityChangePending(Quality applied, Quality want) { return applied != want; }

// One polyphonic voice: the LP and HP filters for each stereo side, plus the
// smoothers that slew their cutoff and resonance.
struct VoiceEngine {
	// Default g (prewarp-gain) values ≈ the 750 Hz / 120 Hz cutoff defaults
	// at 48 kHz; the first modulate() call corrects them within 2.5 ms.
	static constexpr float kDefaultLpG = 0.0491f;
	static constexpr float kDefaultHpG = 0.0079f;
	static constexpr float kDefaultRes = 0.25f;

	MF20Filter lpFilter, hpFilter;
	MF20Filter lpFilterR, hpFilterR;

	// Cutoff smoothing happens in the g (prewarp-gain) domain: modulate()
	// computes tan/exp2 at ~2.5 ms intervals and the audio path only slews g.
	robotboy::OnePoleSmoother lpGSlew{kDefaultLpG};
	robotboy::OnePoleSmoother hpGSlew{kDefaultHpG};
	robotboy::OnePoleSmoother lpResSlew{kDefaultRes};
	robotboy::OnePoleSmoother hpResSlew{kDefaultRes};

	float lpGTarget = kDefaultLpG;
	float hpGTarget = kDefaultHpG;
	float lpResTarget = kDefaultRes;
	float hpResTarget = kDefaultRes;
	Revision active = kDefaultRevision;
	bool snapPending = false;     // revision family changed: slews hold the other domain
	bool ranSoft = false;         // the voice has run the new core since its last classic spell
	bool freshStart = true;       // new or reset voice: slews hold defaults (new core only)
	float softFs = 48000.f;       // the cores' construction default
	bool softDirty = false;
	bool softLimit = true;

	// New revisions (OTA, Korg35): one SoftCore per stereo side. It runs at
	// 2x, 4x or 8x internally (the Quality tier); its halfbands add latency
	// (about 11.5 host samples at 2x, a little more at 4x and 8x) that is
	// not compensated. In these revisions lpGSlew/hpGSlew carry the
	// core's g (internal rate) and lpResSlew/hpResSlew its loop gain k
	// directly (the classic resTaper does not apply). All g/k/settings are
	// computed at modulate rate; per sample the cores only slew.
	SoftCore softL, softR;

	Revision revision() const { return active; }

	// Called at modulate rate, before the targets are set. Entering a new
	// revision from a classic one resets the soft cores (and the reverse
	// resets the classic filters); OTA <-> Korg35 keeps state. The slews
	// hold values of the other domain after a family change, so they jump
	// to their targets in finishModulate().
	void applyRevision(Revision r, bool limit, float fs) {
		if (r != active) {
			const bool wasSoft = isSoftRevision(active), nowSoft = isSoftRevision(r);
			if (nowSoft != wasSoft) {
				// Either way the new core starts from silence: entering resets
				// it, and leaving clears what it still holds.
				resetSoft();
				if (nowSoft) {
					snapPending = true;
				} else if (ranSoft) {
					// A voice that never ran the new core (the default is
					// only nominal) keeps the classic start-up untouched.
					resetFilters();
					snapPending = true;
				}
			}
			active = r;
		}
		if (isSoftRevision(r)) {
			ranSoft = true;
			if (fs != softFs) {
				softFs = fs;
				softL.setSampleRate(fs);
				softR.setSampleRate(fs);
			}
			const bool dirty = r == Revision::K35;
			if (dirty != softDirty) {
				softDirty = dirty;
				softL.setDirty(dirty);
				softR.setDirty(dirty);
			}
			if (limit != softLimit) {
				softLimit = limit;
				softL.setLimit(limit);
				softR.setLimit(limit);
				softL.setSelfStart(!limit);
				softR.setSelfStart(!limit);
			}
		}
	}

	// Targets for the new revisions from the (CV-modulated) cutoffs in Hz
	// and the resonance knobs. Modulate rate.
	void modulateSoft(float lpHz, float hpHz, float lpKnob, float hpKnob) {
		const auto lp = softL.lpSettings(lpHz, lpKnob);
		const auto hp = softL.hpSettings(hpHz, hpKnob);
		lpGTarget = lp.g;
		lpResTarget = lp.k;
		hpGTarget = hp.g;
		hpResTarget = hp.k;
	}

	void finishModulate() {
		const bool snap = snapPending || (freshStart && isSoftRevision(active));
		if (!isSoftRevision(active)) ranSoft = false;
		snapPending = freshStart = false;
		if (!snap) return;
		lpGSlew.reset(lpGTarget);
		hpGSlew.reset(hpGTarget);
		lpResSlew.reset(lpResTarget);
		hpResSlew.reset(hpResTarget);
	}

	struct SoftGains {
		float gHp, kHp, gLp, kLp;
	};
	// Per host sample, once per voice (shared by both sides).
	SoftGains softSlew() {
		SoftGains g;
		g.gLp = lpGSlew.process(lpGTarget);
		g.gHp = hpGSlew.process(hpGTarget);
		g.kLp = lpResSlew.process(lpResTarget);
		g.kHp = hpResSlew.process(hpResTarget);
		return g;
	}

	// One host sample of one side, in volts, through the Drive clip (drive
	// 1..8, the knob value; at 1 the stage is bypassed) and the filter. At 4x
	// and 8x the core also saturates its output at the internal rate. The
	// caller's host-rate stage is softOutputCeiling().
	float processSoft(bool right, float inVolts, const SoftGains& g, float drive) {
		SoftCore& c = right ? softR : softL;
		const float d = drive < 1.001f ? 1.f : drive;
		if (d != c.getDrive()) c.setDrive(d);
		return c.process(inVolts * kSoftInScale, g.gHp, g.kHp, g.gLp, g.kLp) * kSoftOutScale;
	}

	void setAlpha(float alpha) {
		lpGSlew.setAlpha(alpha);
		hpGSlew.setAlpha(alpha);
		lpResSlew.setAlpha(alpha);
		hpResSlew.setAlpha(alpha);
	}

	// Filters, smoothers and targets back to the defaults, so a voice that
	// rejoins doesn't slew toward a stale target.
	void reset() {
		resetFilters();
		resetSoft();
		freshStart = true;
		ranSoft = false;  // the cores are clean: entering a classic revision needs no reset or snap
		lpGSlew.reset(lpGTarget = kDefaultLpG);
		hpGSlew.reset(hpGTarget = kDefaultHpG);
		lpResSlew.reset(lpResTarget = kDefaultRes);
		hpResSlew.reset(hpResTarget = kDefaultRes);
	}

	/** Internal rate of both soft cores (1, 2, 4 or 8; else 2); 4x and 8x
	    also saturate the output inside the core. On a change only the
	    resamplers restart: the filter and post states carry on, so a
	    self-oscillating filter keeps ringing through the switch. */
	void setSoftOversample(int os) {
		SoftParams p = softL.getParams();
		if (os != 1 && os != 4 && os != 8) os = 2;
		if (p.oversample == os) return;
		p.oversample = os;
		const float sat = os > 2 ? kSoftOutScale : 0.f;
		for (SoftCore* c : {&softL, &softR}) {
			c->setParams(p);
			c->setOutputSaturation(sat);
			c->resetResamplers();
		}
		// g depends on the internal rate: jump the slews at the next
		// finishModulate. A classic voice (or one that hasn't run the new
		// core yet) keeps its own slews; entering a new revision snaps them.
		if (isSoftRevision(active) && ranSoft) snapPending = true;
	}

	void resetSoft() {
		softL.reset();
		softR.reset();
	}

	void resetFilters() {
		lpFilter.reset();
		hpFilter.reset();
		lpFilterR.reset();
		hpFilterR.reset();
	}

	// NaN/inf recovery: one bad upstream sample would otherwise poison the
	// filter state permanently. Called once per modulate block. Resets only
	// the filter states; the smoothers' inputs are clamped params, so they
	// are finite, and keeping them avoids a parameter sweep after recovery.
	void sanitize() {
		if (!lpFilter.stateFinite() || !hpFilter.stateFinite() ||
		    !lpFilterR.stateFinite() || !hpFilterR.stateFinite())
			resetFilters();
		// stateFinite() doesn't see the halfband rings, so a bad core is
		// reset whole. With Limit on silence stays silent: no dither, tiny
		// states are snapped to zero (decision 4). With Limit off the cores
		// self-start (dither) and snapStates() only flushes denormals.
		if (!softL.stateFinite() || !softR.stateFinite())
			resetSoft();
		else if (isSoftRevision(active)) {
			softL.snapStates();
			softR.snapStates();
		}
	}
};

// All 16 voices live by value, so the audio thread never allocates;
// setVoices() only changes activeVoices.
struct EnginePool {
	VoiceEngine engines[16];
	int activeVoices = 1;
	int softOversample = 2;  // current tier's internal rate, handed to joining voices

	void setVoices(int n) {
		n = std::clamp(n, 1, 16);
		// Voices (re)entering the active range start clean: a voice that rang
		// at high resonance and went inactive must not re-emit its old state.
		// They also come up at the current quality tier.
		for (int i = activeVoices; i < n; i++) {
			engines[i].reset();
			engines[i].setSoftOversample(softOversample);
		}
		activeVoices = n;
	}

	/** Quality tier's internal rate for the active voices (and later joiners). */
	void applyQuality(int os) {
		softOversample = os;
		for (int i = 0; i < activeVoices; i++)
			engines[i].setSoftOversample(os);
	}

	void setAlpha(float alpha) {
		for (auto& e : engines)
			e.setAlpha(alpha);
	}

	void resetAll() {
		for (auto& e : engines)
			e.reset();
	}
};

} // namespace mf20
