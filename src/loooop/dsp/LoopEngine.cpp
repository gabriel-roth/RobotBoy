#include "LoopEngine.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using loooop::LoopSlot;
using loooop::LoopTake;

static inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

struct LoopEngine::LiveSource {
	const float* l;
	const float* r;
	static constexpr float gain = 1.f;
	static constexpr bool hasGain = false;
	float at(int ch, std::size_t i) const { return (ch ? r : l)[i]; }
};

// Reads the 16-bit steps as they are; the gain goes on the finished output
template <int Channels>
struct LoopEngine::SlotSource {
	const int16_t* p;
	float gain;
	static constexpr bool hasGain = true;
	float at(int ch, std::size_t i) const {
		return static_cast<float>(Channels == 2 ? p[2 * i + ch] : p[i]);
	}
};

// The record buffer as far as it's been copied, and the slot from there on
struct LoopEngine::CopySource {
	const float* l;
	const float* r;
	std::size_t copied;
	const int16_t* p;
	int channels;
	float scale;
	static constexpr float gain = 1.f;
	static constexpr bool hasGain = false;
	float at(int ch, std::size_t i) const {
		if (i < copied) return (ch ? r : l)[i];
		return static_cast<float>(p[channels == 2 ? 2 * i + ch : i]) * scale;
	}
};

LoopEngine::~LoopEngine() {
	cancelSwitch();
	dropSlots();
	finishTake(LoopTake::FAILED);
	loooop::SharedBlock::sweep();
}

// Allocate-then-commit. The two record buffers are the plugin's only large
// allocation (~23 MB total at 48 kHz / 60 s) and on MetaModule, where the whole
// patch shares ~290 MB, they can genuinely fail to allocate.
//
// So the buffers are built into locals and committed with swap BEFORE any
// member state is touched: reset() is all-or-nothing. If either allocation
// throws, std::bad_alloc propagates out with the engine byte-for-byte as it
// was — same buffers, same rate, same loop — and it stays safe to keep calling
// process(). Do NOT go back to vector::assign(): libc++ deallocates the old
// buffer before allocating the new one, so a throw leaves the vectors EMPTY
// while loopLen_ still says there is audio, and the next process() reads
// through a null pointer.
//
// bad_alloc deliberately still escapes: the construction path
// (the modules' constructors) relies on it reaching the firmware, which then refuses
// to add the module with "Not enough memory to load module". setSampleRate()
// is the path that must not throw, and it catches this itself.
//
// Cost of the guarantee: peak memory during a resize is old L+R plus new L+R,
// one buffer more than assign()'s worst case. Acceptable — the alternative is
// freeing first and having nothing to fall back on.
void LoopEngine::reset(float sampleRate, float maxSeconds) {
	const std::size_t want = static_cast<std::size_t>(sampleRate * maxSeconds);
	std::vector<float> newL(want, 0.f);
	std::vector<float> newR(want, 0.f);
	// --- past this point nothing may throw ---
	bufL_.swap(newL);
	bufR_.swap(newR);
	maxSamples_ = want;                 // always == bufL_.size() == bufR_.size()
	// The buffer now matches the request, so any earlier shortfall is resolved.
	bufferShortfall_.store(false, std::memory_order_relaxed);
	maxSeconds_ = maxSeconds;
	updateRateScalars(sampleRate);
	decayLpL_ = decayLpR_ = 0.f;
	dropSlots();   // a switch asked for still happens
	changeTake();
	takeLen_ = 0;
	writeIdx_ = 0;
	loopLen_ = 0;
	invLoopLen_ = 0.f;
	recording_ = false;
	stopPending_ = false;
	odGain_ = 1.f;
	odGainStep_ = 0.f;
	rng_ = 0x9E3779B9u;
	for (auto& h : heads_) h = PlayHead{};
	dispLoopLen_.store(0, std::memory_order_relaxed);
	dispRecLen_.store(0, std::memory_order_relaxed);
	dispRecording_.store(false, std::memory_order_relaxed);
	for (auto& a : dispPos01_)      a.store(0.f, std::memory_order_relaxed);
	for (auto& a : dispWinStart01_) a.store(0.f, std::memory_order_relaxed);
	for (auto& a : dispWinEnd01_)   a.store(1.f, std::memory_order_relaxed);
	for (auto& a : dispPlaying_)    a.store(true, std::memory_order_relaxed);
	bumpWaveformRevision();
}

// Never throws. The firmware calls this from PatchPlayer::set_samplerate,
// which has no try/catch anywhere above it, so an escaping exception would
// reach std::terminate and take the device down — and 96 kHz is user-selectable
// (it doubles the buffer). On allocation failure we fall through to the
// retune-only path: rate-derived scalars are recomputed and the existing,
// smaller buffer is kept. The only user-visible degradation is a shorter
// maximum loop time, which bufferShortfall() reports to the host.
void LoopEngine::setSampleRate(float sampleRate) noexcept {
	if (loopLen_ == 0 && !recording_ && takeLength() == 0) {
		const std::size_t want = static_cast<std::size_t>(sampleRate * maxSeconds_);
		// Skip the ~23 MB refill only when the buffer we hold really is the
		// one this rate wants. maxSamples_ < want means an earlier change fell
		// short, so retry the allocation instead of early-outing: memory may
		// have been freed since (another module unloaded, say).
		if (sampleRate == sampleRate_ && bufL_.size() == maxSamples_
			&& maxSamples_ != 0 && maxSamples_ >= want)
			return;
		try {
			reset(sampleRate, maxSeconds_);   // nothing to lose; size for the new rate
			return;
		} catch (...) {
			// Catch-all, not just bad_alloc: the two vector constructions are
			// the only throwing operations in reset(), and an out-of-range
			// request raises length_error rather than bad_alloc (reachable on
			// 32-bit ARM, where vector<float>::max_size is only 2^29). Both
			// mean the same thing here, and "never throws" has to hold for
			// every one of them.
			//
			// reset() is all-or-nothing, so the engine is untouched: the old
			// buffer is intact and maxSamples_ still describes it.
			bufferShortfall_.store(true, std::memory_order_relaxed);
		}
	}
	updateRateScalars(sampleRate);
	// maxSamples_ is the record ceiling, so it must never exceed what the
	// buffer holds. Both paths here already keep them equal; this makes the
	// invariant explicit.
	maxSamples_ = std::min(maxSamples_, bufL_.size());
}

// Everything derived from the sample rate. At very low rates (the 10 Hz
// test rate) the crossfade rounds to 0 samples, and the decay filter and
// level smoother become passthroughs (coefficient exactly 1).
void LoopEngine::updateRateScalars(float sampleRate) {
	sampleRate_ = sampleRate;
	xfadeSamples_ = static_cast<std::uint32_t>(0.005f * sampleRate + 0.5f);   // ~5 ms declick
	fadeStep_ = 1.f / std::max(1.f, static_cast<float>(xfadeSamples_));
	osRampStep_ = 1.f / std::max(1.f, 0.001f * sampleRate);                  // ~1 ms
	decayLpA_ = 1.f - std::exp(-2.f * std::numbers::pi_v<float> * DECAY_LP_HZ / sampleRate);
	levelAlpha_ = 1.f - std::exp(-1.f / (0.002f * sampleRate));               // ~2 ms
	minWinLen_ = std::ceil(
		static_cast<double>(sampleRate) * MINIMUM_LOOP_MILLISECONDS / 1000.0);
	// minWinLen_ isn't in the window cache's compare set, so invalidate it.
	for (auto& perHead : winCache_)
		for (auto& c : perHead) c.loopLen = static_cast<std::size_t>(-1);
}

// Start an overdub pass from the loop start: arm the write-gain declick
// ramp, and seed Decay's tone filter from the first sample it will process.
void LoopEngine::armOverdubPass() {
	writeIdx_ = 0;
	odGain_ = xfadeSamples_ ? 0.f : 1.f;
	odGainStep_ = xfadeSamples_ ? 1.f / static_cast<float>(xfadeSamples_) : 0.f;
	stopPending_ = false;
	if (writeMode_ == WriteMode::Decay) {
		decayLpL_ = bufL_[0];
		decayLpR_ = bufR_[0];
	}
}

void LoopEngine::toggleRecord(bool continueOverdub) {
	// Overdub gate: with a loop already frozen, a new record pass is an
	// overdub — ignore the toggle when overdub is disabled. Stopping an
	// in-progress recording and the initial record pass are never gated.
	if (!recording_ && loopLen_ > 0 && !overdubEnabled_) return;
	if (!recording_) {
		// Overdubbing a slot goes on a copy of it, in place of the recording
		if (slot_ && !copySlotToTake()) return;
		cancelSwitch();
		changeTake();
		recording_ = true;
		if (loopLen_ == 0) {
			writeIdx_ = 0;
			odGain_ = 1.f; odGainStep_ = 0.f;   // initial pass: overwrite, no ramp
		} else {
			armOverdubPass();
		}
		dispRecording_.store(true, std::memory_order_relaxed);
		dispRecLen_.store(0, std::memory_order_relaxed);
		revThrottle_ = 0;
		bumpWaveformRevision();   // pass start: make it visible immediately, not after 2048 samples
	} else if (loopLen_ == 0) {
		// Closing the initial pass freezes the loop length now: there is no
		// prior content to blend with, and the seam crossfade declicks the join.
		loopLen_ = writeIdx_;
		invLoopLen_ = (loopLen_ > 0) ? 1.f / static_cast<float>(loopLen_) : 0.f;
		publishLoop();
		if (continueOverdub && overdubEnabled_) {
			// "When recording ends: Keeps overdubbing": carry on as an
			// overdub pass from the loop start. Lock disables overdub, so it
			// always takes the stop path.
			armOverdubPass();
			revThrottle_ = 0;
			// recording_ and dispRecording_ stay true.
		} else {
			recording_ = false;
			dispRecording_.store(false, std::memory_order_relaxed);
		}
		// The freeze changes what the waveform region shows (grid bars are
		// drawn only over a frozen loop) even though no sample was written,
		// so the hosts' waveform caches must be invalidated here too.
		bumpWaveformRevision();
	} else if (odGainStep_ > 0.f) {
		// Overdub stop request: ramp the write gain down while continuing to
		// write; recording_ clears when the gain reaches 0 (in process()).
		// A second toggle during the stop ramp re-arms the up-ramp from the
		// current gain — no snap.
		stopPending_ = !stopPending_;
	} else {
		recording_ = false;   // no declick ramp (xfadeSamples_ == 0): stop at once
		dispRecording_.store(false, std::memory_order_relaxed);
		publishLoop();
		bumpWaveformRevision();   // stop transition: converge the display immediately
	}
}

void LoopEngine::changeWriteMode(WriteMode m) {
	// Reached only when m != writeMode_ (setWriteMode filters no-ops inline).
	if (m == WriteMode::Decay && recording_ && loopLen_ != 0) {
		// Mid-pass switch into Decay: seed the tone filter from the sample
		// it will process next, matching the pass-start seed in toggleRecord.
		decayLpL_ = bufL_[writeIdx_];
		decayLpR_ = bufR_[writeIdx_];
	}
	writeMode_ = m;
}

void LoopEngine::clear() {
	// No need to zero bufL_/bufR_: with loopLen_ == 0 the buffer is never read
	// before it's overwritten (initial record pass overwrites each sample; the
	// overdub-sum path only runs once loopLen_ > 0). Zeroing the full ~60 s
	// buffer here is a ~23 MB memset that blew the per-sample audio deadline on
	// MetaModule and crashed the patch.
	cancelSwitch();
	dropSlots();
	changeTake();
	takeLen_ = 0;
	loopLen_ = 0;
	invLoopLen_ = 0.f;
	writeIdx_ = 0;
	recording_ = false;
	stopPending_ = false;
	odGain_ = 1.f;
	odGainStep_ = 0.f;
	for (int i = 0; i < numHeads_; ++i) {   // re-arm one-shots
		heads_[i].pos = 0.0;
		heads_[i].playing = !heads_[i].oneShot;
		heads_[i].fade = 0.f;
		heads_[i].lastL = heads_[i].lastR = 0.f;
		dispPlaying_[i].store(heads_[i].playing, std::memory_order_relaxed);
	}
	dispLoopLen_.store(0, std::memory_order_relaxed);
	dispRecLen_.store(0, std::memory_order_relaxed);
	dispRecording_.store(false, std::memory_order_relaxed);
	for (auto& a : dispPos01_)      a.store(0.f, std::memory_order_relaxed);
	for (auto& a : dispWinStart01_) a.store(0.f, std::memory_order_relaxed);
	for (auto& a : dispWinEnd01_)   a.store(1.f, std::memory_order_relaxed);
	bumpWaveformRevision();
}

void LoopEngine::setSpeed(int head, float x)     { if (head >= 0 && head < numHeads_) heads_[head].speed = x; }
void LoopEngine::setPosition(int head, float c01){ if (head >= 0 && head < numHeads_) heads_[head].centre = clamp01(c01); }
void LoopEngine::setSize(int head, float s01)    { if (head >= 0 && head < numHeads_) heads_[head].size = clamp01(s01); }
void LoopEngine::setLevel(int head, float g)     { if (head >= 0 && head < numHeads_) heads_[head].level = clamp01(g); }
void LoopEngine::setGridExclude(int head, bool exclude) { if (head >= 0 && head < numHeads_) heads_[head].gridExclude = exclude; }

void LoopEngine::setGrid(int segments) {
	const int g = segments < 2 ? 0 : segments;
	if (g == grid_) return;
	grid_ = g;
	dispGrid_.store(static_cast<std::uint32_t>(g), std::memory_order_relaxed);
}

void LoopEngine::setJitter(int head, float j01) {
	if (head < 0 || head >= numHeads_) return;
	PlayHead& h = heads_[head];
	float j = clamp01(j01);
	if (j > 0.f && h.jitter == 0.f) {
		h.jitter = j;
		rollJitter(h);          // first wrap after enabling is already random
	} else {
		h.jitter = j;
		if (j == 0.f) {
			h.jitterNext = 0.f;
		} else if (std::fabs(h.jitterNext) > 0.5f * j) {
			// The amount decreased: rescale a pre-rolled offset that now
			// exceeds the new range (offsets are jitter * U(-0.5, 0.5))
			// back onto its boundary instead of letting it play one extra
			// out-of-range wrap.
			h.jitterNext = (h.jitterNext < 0.f ? -0.5f : 0.5f) * j;
		}
	}
}

// xorshift32: deterministic (seeded in reset), audio-thread safe. Offset up to
// +/- half the loop at jitter 1; jitter 0 always yields exactly 0.
// Rolls the NEXT window's offset; commitJitter() makes it current at the
// wrap. The seam crossfade previews the next window during the fade, so the
// offset must be decided before the fade begins, not at the wrap itself.
void LoopEngine::rollJitter(PlayHead& h) {
	rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
	h.jitterNext = h.jitter * ((rng_ >> 8) * (1.f / 16777216.f) - 0.5f);
}

void LoopEngine::commitJitter(PlayHead& h) {
	h.jitterOff = h.jitterNext;
	rollJitter(h);              // pre-roll for the following wrap
}

void LoopEngine::restartHead(int head) {
	if (head < 0 || head >= numHeads_ || loopLen_ == 0) return;
	PlayHead& h = heads_[head];
	rollJitter(h);       // fresh window now…
	commitJitter(h);     // …made current, with the next one pre-rolled
	double winStart, winLen;
	windowBounds(h, winStart, winLen);
	h.pos = h.speed < 0.f ? winStart + winLen - 1.0 : winStart;
}

void LoopEngine::setOneShot(int head, bool on) {
	if (head < 0 || head >= numHeads_) return;
	PlayHead& h = heads_[head];
	if (on == h.oneShot) return;   // hosts call this every sample; act on change only
	h.oneShot = on;
	h.playing = !on;               // entering: arm (silent); leaving: resume looping
	dispPlaying_[head].store(h.playing, std::memory_order_relaxed);
}

void LoopEngine::triggerOneShot(int head) {
	if (head < 0 || head >= numHeads_ || loopLen_ == 0) return;
	PlayHead& h = heads_[head];
	if (!h.oneShot) return;
	if (h.playing) {
		// Retrigger during the tail fade: start the new pass from the current
		// fade gain and ramp back to unity instead of snapping.
		double winStart, winLen;
		windowBounds(h, winStart, winLen);
		const int Fo = oneShotFadeLen(h, winLen);
		if (Fo >= 1) {
			const float g = oneShotFadeGain(h, winStart, winLen, Fo);
			if (g < 1.f) h.osRamp = g;
		}
	} else {
		// A ramp value left behind by an ended pass must not attenuate a
		// fresh trigger; the head is silent here, so the snap is inaudible.
		h.osRamp = 1.f;
	}
	restartHead(head);
	h.playing = true;
	dispPlaying_[head].store(true, std::memory_order_relaxed);
}

void LoopEngine::jumpHead(int head, float t01) {
	if (head < 0 || head >= numHeads_ || loopLen_ == 0) return;
	PlayHead& h = heads_[head];
	double winStart, winLen;
	windowBounds(h, winStart, winLen);
	h.pos = winStart + static_cast<double>(clamp01(t01)) * (winLen - 1.0);
}

void LoopEngine::startFade(PlayHead& h) {
	if (!smoothJumps_ || !crossfade_ || xfadeSamples_ == 0) return;
	h.fade = 1.f;
	h.fadeStart = true;
}

void LoopEngine::fadeJumps(std::array<HeadOut, NUM_HEADS>& heads) {
	for (int i = 0; i < numHeads_; ++i) {
		PlayHead& h = heads_[i];
		HeadOut& o = heads[i];
		if (!h.playing) h.fade = 0.f;
		if (h.fade > 0.f) {
			if (h.fadeStart) {
				h.fadeL = h.lastL - o.l;
				h.fadeR = h.lastR - o.r;
				h.fadeStart = false;
			}
			const float g = h.fade * h.fade;
			o.l += h.fadeL * g;
			o.r += h.fadeR * g;
			h.fade -= fadeStep_;
		}
		h.lastL = o.l;
		h.lastR = o.r;
	}
}

bool LoopEngine::enterWindow(PlayHead& h) {
	double winStart, winLen;
	windowBounds(h, winStart, winLen);
	if (h.pos >= winStart && h.pos < winStart + winLen) return false;
	h.pos = h.speed < 0.f ? winStart + winLen - 1.0 : winStart;
	return true;
}

void LoopEngine::recallHead(int head, bool restart) {
	if (head < 0 || head >= numHeads_ || loopLen_ == 0 || !heads_[head].playing) return;
	startFade(heads_[head]);
	if (restart) restartHead(head);
	else enterWindow(heads_[head]);
}

void LoopEngine::keepHeadInWindow(int head) {
	if (head < 0 || head >= numHeads_ || loopLen_ == 0 || !heads_[head].playing) return;
	if (enterWindow(heads_[head])) startFade(heads_[head]);
}

void LoopEngine::windowBounds(const PlayHead& h, double& winStart, double& winLen) const {
	windowBoundsUncached(h, h.jitterOff, winStart, winLen);
}

// Value-compare cache: every input here is control-rate, but
// hosts call the setters every sample, so a dirty flag would always be dirty.
// Comparing the actual values instead recomputes only on a real change.
// minWinLen_ is deliberately excluded: it only changes in reset()/
// setSampleRate(), which invalidate every slot directly instead.
void LoopEngine::windowBoundsCached(const PlayHead& h, int headIdx, int flavor,
									float jitterOff, double& winStart, double& winLen) const {
	WinCache& c = winCache_[headIdx][flavor];
	if (h.size != c.size || h.centre != c.centre || jitterOff != c.jitterOff
		|| grid_ != c.grid || h.gridExclude != c.gridExclude || loopLen_ != c.loopLen) {
		c.size = h.size; c.centre = h.centre; c.jitterOff = jitterOff;
		c.grid = grid_; c.gridExclude = h.gridExclude; c.loopLen = loopLen_;
		windowBoundsUncached(h, jitterOff, c.winStart, c.winLen);
	}
	winStart = c.winStart; winLen = c.winLen;
}

void LoopEngine::windowBoundsUncached(const PlayHead& h, float jitterOff,
							  double& winStart, double& winLen) const {
	const double L = static_cast<double>(loopLen_);
	const double minWinLen = minWinLen_;
	winLen = static_cast<double>(h.size) * L;
	if (winLen < minWinLen) winLen = minWinLen;
	if (winLen > L)   winLen = L;
	double centre = static_cast<double>(clamp01(h.centre + jitterOff)) * L;
	if (grid_ >= 2 && !h.gridExclude) {
		// Grid: quantize the window to whole segments of seg = L/grid_ —
		// length to a segment count (>= 1, grown to respect the minimum
		// window), start to the nearest boundary. k + m <= grid_ keeps the
		// window exactly inside the loop, so no edge correction is needed.
		const double seg = L / static_cast<double>(grid_);
		long m = std::lround(winLen / seg);
		if (m < 1) m = 1;
		if (m > grid_) m = grid_;
		while (static_cast<double>(m) * seg < minWinLen && m < grid_) ++m;
		winLen = static_cast<double>(m) * seg;
		long k = std::lround((centre - winLen / 2.0) / seg);
		if (k < 0) k = 0;
		if (k > grid_ - m) k = grid_ - m;
		winStart = static_cast<double>(k) * seg;
		return;
	}
	winStart = centre - winLen / 2.0;
	if (winStart < 0.0) winStart = 0.0;
	if (winStart + winLen > L) winStart = L - winLen;
	if (winStart < 0.0) winStart = 0.0;
}

// Wrap a tap position into [winStart, winStart + winLen) by whole window
// lengths (taps sit at most 2 samples outside; bounded iterations since
// winLen >= 1), then read it. A fractional winStart lands the wrapped tap on
// a fractional position — readRaw's lerp handles it, keeping tap spacing
// uniform across the seam.
template <class Src>
float LoopEngine::tapWrapped(double x, double winStart, double winLen,
							 const Src& src, int ch) const {
	while (x >= winStart + winLen) x -= winLen;
	while (x < winStart) x += winLen;
	return readRaw(x, src, ch);
}

// 4-point Catmull-Rom read for one head, window-aware. The base tap is
// clamped to the loop; neighbors wrap within the window via tapWrapped.
// Reproduces linear ramps exactly when all taps are interior. readRaw (the
// seam-crossfade feeder) stays linear.
template <class Src>
float LoopEngine::readInterpolated(const PlayHead& h, const Src& src, int ch,
								   double winStart, double winLen) const {
	double p = h.pos;
	if (p < winStart || p >= winStart + winLen) p = winStart;   // honor a just-moved window on this read (advanceHead snaps h.pos after)
	const double ip = std::floor(p);
	const float frac = static_cast<float>(p - ip);
	const float t0 = tapWrapped(ip - 1.0, winStart, winLen, src, ch);
	const float t1 = readRaw(ip, src, ch);                    // base tap: clamped, never wraps
	const float t2 = tapWrapped(ip + 1.0, winStart, winLen, src, ch);
	const float t3 = tapWrapped(ip + 2.0, winStart, winLen, src, ch);
	const float c1 = 0.5f * (t2 - t0);
	const float c2 = t0 - 2.5f * t1 + 2.f * t2 - 0.5f * t3;
	const float c3 = 1.5f * (t1 - t2) + 0.5f * (t3 - t0);
	return ((c3 * frac + c2) * frac + c1) * frac + t1;
}

// Shared L/R Catmull-Rom read. Interior fast path: all four taps in
// [winStart, winStart+winLen) and inside [0, loopLen) -> direct loads with
// indices shared across channels. Within 2 samples of a window edge it
// falls back to readInterpolated per channel.
template <class Src>
void LoopEngine::readInterpolatedLR(const PlayHead& h, const Src& src, double winStart, double winLen,
									float& outL, float& outR) const {
	double p = h.pos;
	if (p < winStart || p >= winStart + winLen) p = winStart;
	const double ip = std::floor(p);
	const float frac = static_cast<float>(p - ip);
	const long long i = static_cast<long long>(ip);
	const bool interior =
		(ip - 1.0 >= winStart) && (ip + 2.0 < winStart + winLen) &&
		(i >= 1) && (static_cast<std::size_t>(i + 2) < loopLen_);
	if (interior) {
		const std::size_t i0 = static_cast<std::size_t>(i);
		auto cr = [frac](float t0, float t1, float t2, float t3) {
			const float c1 = 0.5f * (t2 - t0);
			const float c2 = t0 - 2.5f * t1 + 2.f * t2 - 0.5f * t3;
			const float c3 = 1.5f * (t1 - t2) + 0.5f * (t3 - t0);
			return ((c3 * frac + c2) * frac + c1) * frac + t1;
		};
		outL = cr(src.at(0, i0-1), src.at(0, i0), src.at(0, i0+1), src.at(0, i0+2));
		outR = cr(src.at(1, i0-1), src.at(1, i0), src.at(1, i0+1), src.at(1, i0+2));
	} else {
		outL = readInterpolated(h, src, 0, winStart, winLen);
		outR = readInterpolated(h, src, 1, winStart, winLen);
	}
}

// Raw interpolated buffer read, clamped to [0, loopLen). Used by the seam
// crossfade to read the loop head ahead of the primary (window-clamped) reader.
template <class Src>
float LoopEngine::readRaw(double p, const Src& src, int ch) const {
	if (loopLen_ == 0) return 0.f;
	if (p < 0.0) p = 0.0;
	const double maxp = static_cast<double>(loopLen_ - 1);
	if (p > maxp) p = maxp;
	std::size_t i0 = static_cast<std::size_t>(std::floor(p));
	const double frac = p - std::floor(p);
	std::size_t i1 = i0 + 1;
	if (i1 >= loopLen_) i1 = loopLen_ - 1;
	return static_cast<float>((1.0 - frac) * src.at(ch, i0) + frac * src.at(ch, i1));
}

// One-shots skip the seam crossfade (they fade out at the end of the pass
// instead, sized by oneShotFadeLen).
int LoopEngine::fadeLen(const PlayHead& h, double winLen) const {
	return h.oneShot ? 0 : oneShotFadeLen(h, winLen);
}

// Fade length in output samples, gated on the Crossfade option.
int LoopEngine::oneShotFadeLen(const PlayHead& h, double winLen) const {
	if (!crossfade_ || xfadeSamples_ == 0) return 0;
	const double sp = std::fabs(static_cast<double>(h.speed));
	if (sp < 1e-9) return 0;                        // a stationary head never wraps
	int F = static_cast<int>(xfadeSamples_);
	// cap = (winLen / sp) * 0.5; only divide when the cap actually binds.
	if (static_cast<double>(F) * sp * 2.0 > winLen)
		F = static_cast<int>((winLen / sp) * 0.5);
	return F < 1 ? 0 : F;
}

// Positional fade gain: 1 outside the final F output-samples of the pass,
// smoothstep down to 0 at the endpoint (winEnd forward / winStart reverse).
float LoopEngine::oneShotFadeGain(const PlayHead& h, double winStart,
								  double winLen, int F) const {
	const double sp = std::fabs(static_cast<double>(h.speed));
	const double dist = (h.speed >= 0.f)
		? (winStart + winLen - h.pos)
		: (h.pos - winStart);
	if (dist < 0.0) return 0.f;
	if (dist >= static_cast<double>(F) * sp) return 1.f;
	const double outToEnd = dist / sp;   // rare: only inside the fade window
	const float t = static_cast<float>(outToEnd / F);   // 0 at end -> 1 at fade start
	return t * t * (3.f - 2.f * t);
}

// Interpolated read for one head with the seam crossfade applied. The primary
// (window-clamped) reader supplies the tail; within the last F output-samples
// before the loop point it is equal-power-crossfaded with the loop head read
// ahead from the window start (direction-aware). advanceHead() resumes just past
// that previewed head region so nothing is double-played.
template <class Src>
void LoopEngine::readHead(const PlayHead& h, int headIdx, const Src& src, double winStart, double winLen,
						  float& outL, float& outR) const {
	readInterpolatedLR(h, src, winStart, winLen, outL, outR);
	if (h.oneShot) {
		const int Fo = oneShotFadeLen(h, winLen);
		float g = (Fo >= 1) ? oneShotFadeGain(h, winStart, winLen, Fo) : 1.f;
		if (h.osRamp < 1.f) g *= h.osRamp;   // retrigger ramp-in (~1 ms)
		if (g < 1.f) { outL *= g; outR *= g; }
	}
	const int F = fadeLen(h, winLen);
	if (F < 1) return;
	const double sp = std::fabs(static_cast<double>(h.speed));
	const double distToSeam = (h.speed >= 0.f) ? (winStart + winLen - h.pos)
											   : (h.pos - winStart);
	if (distToSeam < 0.0 || distToSeam >= static_cast<double>(F) * sp) return;
	const double outToSeam = distToSeam / sp;   // rare: only inside the fade window
	double prog = outToSeam / static_cast<double>(F);   // 1 at fade start -> 0 at seam
	if (prog < 0.0) prog = 0.0;
	if (prog > 1.0) prog = 1.0;
	const double headAdvance = (static_cast<double>(F) - outToSeam) * sp;
	// Preview from the NEXT window (jitterNext) — that is where advanceHead()
	// will resume at the wrap.
	double ns, nl;
	windowBoundsCached(h, headIdx, 1, h.jitterNext, ns, nl);
	const double headPos = (h.speed >= 0.f)
		? ns + headAdvance
		: ns + nl - 1.0 - headAdvance;
	// Smoothstep (Hermite) crossfade: zero slope at both fade boundaries, so the
	// gains don't step at the edges. An equal-power (sqrt) curve has an infinite
	// derivative at the seam and leaves an audible ~0.05 residual click; this
	// trades that for a sub-millisecond mid-fade dip that is inaudible.
	const float t = 1.f - static_cast<float>(prog);   // 0 at fade start -> 1 at seam
	const float gi = t * t * (3.f - 2.f * t);         // incoming head, smoothstep
	const float go = 1.f - gi;                        // outgoing tail
	outL = go * outL + gi * readRaw(headPos, src, 0);
	outR = go * outR + gi * readRaw(headPos, src, 1);
}

void LoopEngine::advanceHead(PlayHead& h, int idx, double winStart, double winLen, bool dispTick) {
	if (h.osRamp < 1.f) {
		h.osRamp += osRampStep_;
		if (h.osRamp > 1.f) h.osRamp = 1.f;
	}
	const double winEnd = winStart + winLen;
	if (h.pos < winStart || h.pos >= winEnd) h.pos = winStart;   // snap in if params moved
	h.pos += h.speed;
	if (h.pos >= winEnd) {                          // crossed forward
		if (idx == 0) wrapped_ = true;
		if (h.oneShot) { h.playing = false; h.pos = winEnd - 1.0; }
		else {
			const int F = fadeLen(h, winLen);
			const double overshoot = h.pos - winEnd;
			commitJitter(h);
			if (F < 1) {
				h.pos -= winLen;                    // no crossfade: exact wrap
			} else {                                // resume past the previewed head
				double ns, nl; windowBoundsCached(h, idx, 0, h.jitterOff, ns, nl);
				h.pos = ns + static_cast<double>(F) * std::fabs(h.speed) + overshoot;
				if (h.pos >= ns + nl) h.pos = ns;
			}
		}
	} else if (h.pos < winStart) {                  // crossed reverse
		if (idx == 0) wrapped_ = true;
		if (h.oneShot) { h.playing = false; h.pos = winStart; }
		else {
			const int F = fadeLen(h, winLen);
			const double overshoot = winStart - h.pos;
			commitJitter(h);
			if (F < 1) {
				h.pos += winLen;                    // no crossfade: exact wrap
			} else {
				double ns, nl; windowBoundsCached(h, idx, 0, h.jitterOff, ns, nl);
				h.pos = ns + nl - 1.0 - static_cast<double>(F) * std::fabs(h.speed) - overshoot;
				if (h.pos < ns) h.pos = ns + nl - 1.0;
			}
		}
	}

	// Position/window mirrors feed only the display; throttled to ~750 Hz at
	// 48 kHz. dispPlaying_ stays unconditional (below) so a
	// one-shot pass ending is never delayed behind the throttle; store
	// ordering is preserved (position/window, then playing) whether or not
	// this sample is a tick.
	if (dispTick) {
		const float invL = invLoopLen_;   // loopLen_ > 0 whenever heads run
		dispPos01_[idx].store(static_cast<float>(h.pos) * invL, std::memory_order_relaxed);
		dispWinStart01_[idx].store(static_cast<float>(winStart) * invL, std::memory_order_relaxed);
		dispWinEnd01_[idx].store(static_cast<float>(winStart + winLen) * invL, std::memory_order_relaxed);
	}
	dispPlaying_[idx].store(h.playing, std::memory_order_relaxed);   // publishes a one-shot pass ending
}

// Reads and advances every playhead
template <class Src>
void LoopEngine::runHeads(const Src& src, std::array<HeadOut, NUM_HEADS>& heads, bool dispTick) {
	for (int i = 0; i < numHeads_; ++i) {
		PlayHead& h = heads_[i];
		if (!h.playing) {
			// Armed / finished one-shot: silent, but keep the displayed
			// window in sync with Size/Position so the panel tracks the
			// knob. Park the head marker at the window start (direction-
			// aware) so it stays inside the window bar. Display-only, so
			// skip the whole block (including the cached windowBounds
			// call) when this sample isn't a display tick.
			if (dispTick) {
				double ws, wl;
				windowBoundsCached(h, i, 0, h.jitterOff, ws, wl);
				const float invL = invLoopLen_;
				const double hp = h.speed < 0.f ? ws + wl - 1.0 : ws;
				dispPos01_[i].store(static_cast<float>(hp) * invL, std::memory_order_relaxed);
				dispWinStart01_[i].store(static_cast<float>(ws) * invL, std::memory_order_relaxed);
				dispWinEnd01_[i].store(static_cast<float>(ws + wl) * invL, std::memory_order_relaxed);
			}
			continue;
		}
		double winStart, winLen;
		windowBoundsCached(h, i, 0, h.jitterOff, winStart, winLen);
		float l, r; readHead(h, i, src, winStart, winLen, l, r);
		if constexpr (Src::hasGain) { l *= src.gain; r *= src.gain; }
		// Full-level: Level is a mix-only gain, applied by the hosts (and
		// the mono process() below) via smoothedLevel().
		heads[i].l = l;
		heads[i].r = r;
		advanceHead(h, i, winStart, winLen, dispTick);
	}
}

void LoopEngine::process(float inL, float inR, std::array<HeadOut, NUM_HEADS>& heads) {
	// Module boundary NaN guard: a non-finite input would be recorded into
	// the loop (and summed forever by overdub) until the user hits Clear.
	if (!std::isfinite(inL)) inL = 0.f;
	if (!std::isfinite(inR)) inR = 0.f;
	// Display-mirror store throttle: gates the per-head
	// position/window mirrors (advanceHead and the parked-head block below)
	// to ~750 Hz at 48 kHz, far above any display frame rate. Recording-state
	// mirrors and dispPlaying_ are untouched -- they publish unconditionally.
	const bool dispTick = ((dispThrottle_++ & 63) == 0);
	if (copying_) copyFromSlot();
	else if (take_ && !recording_) fillTake();
	if (switchPending_ && !recording_ && switchDue()) doSwitch();
	if (recording_) {
		if (loopLen_ == 0) {                 // initial pass: overwrite
			bufL_[writeIdx_] = inL;
			bufR_[writeIdx_] = inR;
			if ((++revThrottle_ & REV_THROTTLE_MASK) == 0)
				bumpWaveformRevision();   // throttled: content changes every sample while recording
			++writeIdx_;
			dispRecLen_.store(static_cast<std::uint32_t>(writeIdx_), std::memory_order_relaxed);
			if (writeIdx_ >= maxSamples_) {  // buffer ceiling -> auto-end
				loopLen_ = maxSamples_;
				invLoopLen_ = (loopLen_ > 0) ? 1.f / static_cast<float>(loopLen_) : 0.f;
				recording_ = false;
				writeIdx_ = 0;
				dispRecording_.store(false, std::memory_order_relaxed);
				publishLoop();
				// Re-bump AFTER the freeze is published: this sample's
				// bump above happened before loopLen_ was set, so a GUI
				// frame in that window could cache a bar-less waveform at
				// the final revision and never repaint the grid bars.
				bumpWaveformRevision();
			}
		} else {                             // overdub: mode-dependent write, wrap at loop length
			const float fb = writeFeedback();
			const float oldL = bufL_[writeIdx_], oldR = bufR_[writeIdx_];
			float fbL = oldL, fbR = oldR;
			if (writeMode_ == WriteMode::Decay) {
				decayLpL_ += decayLpA_ * (oldL - decayLpL_); fbL = decayLpL_;
				decayLpR_ += decayLpA_ * (oldR - decayLpR_); fbR = decayLpR_;
			}
			// At odGain_ == 1 this is fb·fbSrc + in; Add (fb = 1) is exactly
			// old + in.
			bufL_[writeIdx_] = oldL + odGain_ * (fb * fbL - oldL) + odGain_ * inL;
			bufR_[writeIdx_] = oldR + odGain_ * (fb * fbR - oldR) + odGain_ * inR;
			if ((++revThrottle_ & REV_THROTTLE_MASK) == 0)
				bumpWaveformRevision();   // throttled: content changes every sample while recording
			++writeIdx_;
			if (writeIdx_ >= loopLen_) writeIdx_ = 0;
			if (stopPending_) {
				odGain_ -= odGainStep_;
				if (odGain_ <= 0.f) {
					odGain_ = 0.f;
					stopPending_ = false;
					recording_ = false;
					dispRecording_.store(false, std::memory_order_relaxed);
					publishLoop();
					bumpWaveformRevision();   // stop transition: converge the display immediately
				}
			} else if (odGain_ < 1.f) {
				odGain_ += odGainStep_;
				if (odGain_ > 1.f) odGain_ = 1.f;
			}
		}
	}
	for (auto& o : heads) o = HeadOut{};
	// Advance every head's level smoother every sample, regardless of
	// loop/playing state, so levels are already settled when playback starts
	// (no post-record bleed of a stale target).
	for (int i = 0; i < numHeads_; ++i) {
		PlayHead& h = heads_[i];
		h.levelSm += levelAlpha_ * (h.level - h.levelSm);
	}
	if (loopLen_ > 0) {
		if (!slot_ && copying_)
			runHeads(CopySource{bufL_.data(), bufR_.data(), copied_, copying_->samples.get(),
								copying_->channels, copying_->scale}, heads, dispTick);
		else if (!slot_)
			runHeads(LiveSource{bufL_.data(), bufR_.data()}, heads, dispTick);
		else if (slot_->channels == 2)
			runHeads(SlotSource<2>{slot_->samples.get(), slot_->scale}, heads, dispTick);
		else
			runHeads(SlotSource<1>{slot_->samples.get(), slot_->scale}, heads, dispTick);
	}
	if (smoothJumps_) fadeJumps(heads);
}

float LoopEngine::process(float in) {
	std::array<HeadOut, NUM_HEADS> hs;
	process(in, in, hs);
	float out = 0.f;
	for (int i = 0; i < numHeads_; ++i) out += hs[i].l * heads_[i].levelSm;
	return out;
}

LoopEngine::DisplaySnapshot LoopEngine::displaySnapshot() const {
	DisplaySnapshot s;
	const std::uint32_t loop = dispLoopLen_.load(std::memory_order_relaxed);
	s.loopLen = loop & ~kOutlined;
	s.outlined = loop & kOutlined;
	s.recordedLen = dispRecLen_.load(std::memory_order_relaxed);
	s.recording = dispRecording_.load(std::memory_order_relaxed);
	s.grid = dispGrid_.load(std::memory_order_relaxed);
	for (int i = 0; i < NUM_HEADS; ++i) {
		s.headPos01[i] = dispPos01_[i].load(std::memory_order_relaxed);
		s.winStart01[i] = dispWinStart01_[i].load(std::memory_order_relaxed);
		s.winEnd01[i] = dispWinEnd01_[i].load(std::memory_order_relaxed);
		s.playing[i] = dispPlaying_[i].load(std::memory_order_relaxed);
	}
	return s;
}

// ---- Slots ----

void LoopEngine::playSlot(LoopSlot* slot, Arrive arrive) { requestSwitch(slot, arrive); }
void LoopEngine::playLive(Arrive arrive) { requestSwitch(nullptr, arrive); }

void LoopEngine::requestSwitch(LoopSlot* slot, Arrive arrive) {
	cancelSwitch();
	if (slot == slot_) {   // there already
		if (slot) slot->release();
		return;
	}
	nextSlot_ = slot;
	arrive_ = arrive;
	switchPending_ = true;
	wrapped_ = false;
}

void LoopEngine::cancelSwitch() {
	if (nextSlot_) nextSlot_->release();
	nextSlot_ = nullptr;
	switchPending_ = false;
}

// Wait: whether playhead 1 is at the end of its loop. That's where its seam
// crossfade would start, so the new loop takes the place of the next pass and
// keeps the time. With nothing moving there's no end to wait for.
bool LoopEngine::switchDue() const {
	if (arrive_ != Arrive::Wait) return true;
	const PlayHead& h = heads_[0];
	if (wrapped_ || loopLen_ == 0 || !h.playing) return true;
	const double sp = std::fabs(static_cast<double>(h.speed));
	if (sp < 1e-6) return true;
	double winStart, winLen;
	windowBoundsCached(h, 0, 0, h.jitterOff, winStart, winLen);
	const double dist = h.speed >= 0.f ? winStart + winLen - h.pos : h.pos - winStart;
	return dist < static_cast<double>(fadeLen(h, winLen)) * sp;
}

void LoopEngine::doSwitch() {
	const std::size_t before = loopLen_;
	if (!slot_) takeLen_ = loopLen_;
	else slot_->release();
	slot_ = nextSlot_;
	nextSlot_ = nullptr;
	switchPending_ = false;
	setLoopLength(slot_ ? slot_->length : takeLen_);
	if (slot_)
		outline_ = slot_->outline;
	else if (copying_)
		outline_ = copying_->outline;
	for (int i = 0; i < numHeads_; ++i) {
		PlayHead& h = heads_[i];
		if (!h.playing) continue;
		startFade(h);
		if (loopLen_ == 0) h.pos = 0.0;
		else if (arrive_ == Arrive::Keep && before > 0) {
			h.pos *= static_cast<double>(loopLen_) / static_cast<double>(before);
			enterWindow(h);
		}
		else restartHead(i);
	}
	publishLoop();
	bumpWaveformRevision();
}

// The slot playing becomes the recording. False if it's too long to.
bool LoopEngine::copySlotToTake() {
	if (slot_->length > maxSamples_) {
		++refusals_;
		return false;
	}
	if (copying_) copying_->release();   // the recording it was for is replaced
	copying_ = slot_;
	slot_ = nullptr;
	copied_ = 0;
	copyFromSlot();   // the overdub needs the first sample now
	publishLoop();
	return true;
}

void LoopEngine::copyFromSlot() {
	const std::size_t end = std::min(copied_ + kCopyFrames, copying_->length);
	const int16_t* p = copying_->samples.get();
	const float scale = copying_->scale;
	if (copying_->channels == 2)
		for (std::size_t i = copied_; i < end; ++i) {
			bufL_[i] = static_cast<float>(p[2 * i]) * scale;
			bufR_[i] = static_cast<float>(p[2 * i + 1]) * scale;
		}
	else
		for (std::size_t i = copied_; i < end; ++i)
			bufL_[i] = bufR_[i] = static_cast<float>(p[i]) * scale;
	copied_ = end;
	toCopy_.store(static_cast<uint32_t>(copying_->length - end), std::memory_order_release);
	if (end < copying_->length) return;
	copying_->release();
	copying_ = nullptr;
	publishLoop();
	bumpWaveformRevision();
}

bool LoopEngine::restoreTake(LoopSlot* slot, uint32_t replaces) {
	const bool free = replaces ? takeOrigin() == replaces : takeLength() == 0;
	if (recording_ || !free || slot->length == 0) {
		slot->release();
		return false;
	}
	slot->length = std::min(slot->length, maxSamples_);
	if (copying_) copying_->release();
	copying_ = slot;
	copied_ = 0;
	changeTake();
	restoredVersion_ = takeVersion_;
	restoredFrom_ = slot->id;
	const std::size_t length = slot->length;
	if (!slot_) outline_ = slot->outline;
	copyFromSlot();
	if (slot_) takeLen_ = length;   // the one playing plays on
	else {
		setLoopLength(length);
		for (int i = 0; i < numHeads_; ++i)
			if (heads_[i].playing) {
				startFade(heads_[i]);
				restartHead(i);
			}
	}
	publishLoop();
	bumpWaveformRevision();
	return true;
}

void LoopEngine::readTake(std::vector<float>& out) const {
	const bool first = recording_ && loopLen_ == 0;
	const std::size_t n = std::min(first ? writeIdx_ : takeLength(), bufL_.size());
	out.resize(2 * n);
	const loooop::LoopSlot* rest = copying_;
	for (std::size_t i = 0; i < n; ++i) {
		if (rest && i >= copied_ && i < rest->length) {
			const int16_t* p = &rest->samples[i * rest->channels];
			out[2 * i] = static_cast<float>(p[0]) * rest->scale;
			out[2 * i + 1] = static_cast<float>(p[rest->channels - 1]) * rest->scale;
		} else {
			out[2 * i] = bufL_[i];
			out[2 * i + 1] = bufR_[i];
		}
	}
}

bool LoopEngine::adoptSlot(LoopSlot* slot) {
	const bool same = slot->takeVersion == takeVersion_ && !recording_ && !copying_
		&& takeLength() == slot->length;
	if (!same) {
		slot->release();
		return false;
	}
	if (slot_) slot->release();   // another slot plays on
	else {
		slot_ = slot;
		outline_ = slot->outline;
		publishLoop();
		bumpWaveformRevision();
	}
	takeLen_ = 0;
	changeTake();
	return true;
}

void LoopEngine::copyTake(LoopTake* take) {
	finishTake(LoopTake::FAILED);
	take_ = take;
	takeFilling_ = 0;
}

void LoopEngine::fillTake() {
	const std::size_t n = takeLength();
	if (takeFilling_ != takeVersion_) {   // starting, or recorded on since
		if (n == 0 || n > take_->capacity) {
			finishTake(LoopTake::FAILED);
			return;
		}
		takeFilling_ = takeVersion_;
		takeFilled_ = 0;
	}
	const std::size_t end = std::min(takeFilled_ + kCopyFrames, n);
	float* out = take_->samples.get() + 2 * takeFilled_;
	for (std::size_t i = takeFilled_; i < end; ++i) {
		*out++ = bufL_[i];
		*out++ = bufR_[i];
	}
	takeFilled_ = end;
	if (end < n) return;
	take_->length = n;
	take_->version = takeVersion_;
	finishTake(LoopTake::DONE);
}

void LoopEngine::finishTake(int state) {
	if (!take_) return;
	take_->state.store(state, std::memory_order_release);
	take_->release();
	take_ = nullptr;
}

void LoopEngine::dropSlots() {
	if (slot_) slot_->release();
	if (copying_) copying_->release();
	slot_ = copying_ = nullptr;
	toCopy_.store(0, std::memory_order_release);
}
