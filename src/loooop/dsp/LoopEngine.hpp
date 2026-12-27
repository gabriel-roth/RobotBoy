#pragma once
#include <vector>
#include <cstddef>
#include <array>
#include <cstdint>
#include <atomic>
#include "LoopSlot.hpp"

// Platform-agnostic loop recorder/player. One shared record buffer read by
// NUM_HEADS independent interpolating playheads. Inspired by Cutlasses Gloop.
class LoopEngine {
public:
	static constexpr int NUM_HEADS = 4;

	struct HeadOut { float l = 0.f, r = 0.f; };

	explicit LoopEngine(int numHeads = NUM_HEADS)
		: numHeads_(numHeads < 1 ? 1 : (numHeads > NUM_HEADS ? NUM_HEADS : numHeads)) {}
	~LoopEngine();
	int numHeads() const { return numHeads_; }

	// Allocates the record buffers (sampleRate * maxSeconds per channel) and
	// returns the engine to its initial state. All-or-nothing: if the
	// allocation fails, std::bad_alloc propagates and the engine is left
	// exactly as it was, still safe to keep processing. Hosts call this from
	// their constructors and let the throw escape — the MetaModule firmware
	// catches it and refuses to add the module, which is the intended
	// behaviour. See the comment on the definition.
	void reset(float sampleRate, float maxSeconds = 60.f);
	// Retune to a new sample rate WITHOUT destroying a recorded loop: the
	// loop plays back repitched. Only reallocates (full reset) when there is
	// nothing to lose (no loop, not recording) — never audio-adjacent with
	// content in the buffer (see the clear() comment for why that matters).
	// Never throws: the firmware's set_samplerate path has no try/catch above
	// it, so an escaping exception would reach std::terminate. If the buffer
	// for the new rate can't be allocated, the engine keeps the one it has
	// (shorter maximum loop time) and raises bufferShortfall().
	void setSampleRate(float sampleRate) noexcept;
	void process(float inL, float inR, std::array<HeadOut, NUM_HEADS>& heads);
	// Mono convenience: inL=inR=in, returns the level-weighted sum of head L
	// (mix-like, no pan) — mirrors the hosts' Mix path.
	float process(float in);

	// Momentary toggle: record <-> stop/overdub. continueOverdub only affects
	// the toggle that CLOSES the initial recording pass: when true (and overdub
	// is enabled, i.e. not Lock), the loop length freezes and recording keeps
	// going as an overdub pass instead of stopping.
	void toggleRecord(bool continueOverdub = false);
	void clear();                 // erase loop
	void setOverdub(bool on) { overdubEnabled_ = on; }   // gate post-loop record toggles
	void setCrossfade(bool on) { crossfade_ = on; }      // declick each head's loop seam
	void setGrid(int segments);   // snap windows to N equal loop segments; <2 = off
	void setGridExclude(int head, bool exclude);   // head ignores the grid entirely

	// Overdub write mode. These enum values are engine-internal: hosts
	// map their UI/alt-param index through loooop::overdubWriteMode, whose
	// index 0 = Layer is the fresh-patch default on both hosts.
	enum class WriteMode { Add = 0, Replace = 1, Layer = 2, Decay = 3 };
	// Hot path: applyOverdub calls this every sample. Keep the no-op case
	// inline; only a real mode change drops out-of-line to reseed the filter.
	void setWriteMode(WriteMode m) {
		if (m == writeMode_) return;
		changeWriteMode(m);
	}
	WriteMode writeMode() const { return writeMode_; }
	// Fixed sound-on-sound decay per overdub pass (Layer/Decay).
	static constexpr float LAYER_FEEDBACK = 0.9f;

	void setSpeed(int head, float x);        // 1=normal, <0=reverse
	void setPosition(int head, float c01);   // sub-loop centre, 0..1
	void setSize(int head, float s01);       // sub-loop size, 0..1
	void setLevel(int head, float g);        // mix gain, 0..1 (head outs stay full-level)
	void setJitter(int head, float j01);     // window wander amount, 0..1

	// Smoothed Level the hosts apply to this head's Mix contribution. Level is
	// mix-only: the per-head outputs carry the full-level signal so a head can
	// be removed from the Mix (Level CCW) while still feeding its own outs.
	float smoothedLevel(int head) const {
		return (head >= 0 && head < numHeads_) ? heads_[head].levelSm : 0.f;
	}

	// Trigger-jack operations (hosts translate jack edges into these calls)
	void restartHead(int head);           // snap to window start (direction-aware)
	void setOneShot(int head, bool on);   // on: stop + arm (silent); off: resume looping
	void triggerOneShot(int head);        // (re)start a one-shot pass
	void jumpHead(int head, float t01);   // pos = winStart + t01 * (winLen - 1)

	// Keyframe recall, called after the setters have the new window. Both
	// leave a silent one-shot head waiting. With setSmoothJumps on they fade
	// over the jump, unless Crossfade is off; it costs a little every sample,
	// so hosts turn it on only while an expander is attached.
	void setSmoothJumps(bool on) { smoothJumps_ = on; }
	// recallHead: restart the head, or let it run on (from the window's
	// start if its position is now outside).
	void recallHead(int head, bool restart);
	// While the window glides: carries a head it has left behind with it.
	void keepHeadInWindow(int head);

	// Slots: loops from outside (Reels' WAV files) that play in place of the
	// recording, which waits untouched meanwhile. The engine takes over one of
	// the caller's references to each block passed in, and releases it when
	// it's done with it. Everything here is for the audio thread.
	enum class Arrive {
		Restart,   // the playheads start the new loop at once
		Keep,      // they keep their place in it, in proportion
		Wait       // they start it when playhead 1 gets to the end of its loop
	};
	// Both wait for a recording to end.
	void playSlot(loooop::LoopSlot* slot, Arrive arrive);
	void playLive(Arrive arrive);
	// Moves the recording into a slot made from a copy of it (copyTake),
	// without a change in the sound; the recording is then empty. False, with
	// nothing changed, if it has been recorded on since the copy.
	bool adoptSlot(loooop::LoopSlot* slot);
	// Copies the recording, once nothing is being recorded, a few frames per
	// process(). Sets the take's state when it has finished.
	void copyTake(loooop::LoopTake* take);
	// Makes a slot the recording, for one kept from an earlier session. Only
	// when there's no recording, or it's still as it came from the slot with the
	// id `replaces`. False, with nothing changed, otherwise.
	bool restoreTake(loooop::LoopSlot* slot, uint32_t replaces);
	// The id of the slot the recording was restored from, 0 once it has changed
	uint32_t takeOrigin() const { return takeVersion_ == restoredVersion_ ? restoredFrom_ : 0; }
	// For another thread that keeps the recording: all of it so far,
	// interleaved. Wait until framesToCopy() is 0, or no longer goes down as
	// the audio has stopped. Not during a sample-rate change.
	void readTake(std::vector<float>& out) const;
	uint32_t framesToCopy() const { return toCopy_.load(std::memory_order_acquire); }

	uint32_t playingSlot() const { return slot_ ? slot_->id : 0; }   // its id; 0 is the recording
	static constexpr uint32_t kNoSlot = ~0u;
	uint32_t waitingSlot() const {   // the one it will switch to; kNoSlot is none
		return !switchPending_ ? kNoSlot : nextSlot_ ? nextSlot_->id : 0;
	}
	std::size_t takeLength() const { return slot_ ? takeLen_ : loopLen_; }
	// Changes each time the recording does; never 0
	uint32_t takeVersion() const { return takeVersion_; }
	// How often Record was refused because the slot playing is longer than the
	// record buffer
	uint32_t recordRefusals() const { return refusals_; }

	// Real record-buffer capacity in samples. Normally
	// sampleRate * maxSeconds, but after a failed sample-rate change it is the
	// (smaller) capacity the engine kept — always == the actual buffer size,
	// so it is the only source of truth for "how long can this loop be".
	std::size_t maxLoopSamples() const { return maxSamples_; }

	// Introspection
	std::size_t loopLength() const { return loopLen_; }
	bool isRecording() const { return recording_; }
	bool hasLoop() const { return loopLen_ > 0; }

	// Raw loop buffer, one channel. The display renderer reads [0, axisLen)
	// (loopLength() frozen or displaySnapshot().recordedLen while recording) to draw the
	// waveform per-sample. Read unlatched from the GUI thread — same model as
	// the display snapshot: a torn read during overdub self-corrects on the
	// next waveformRevision() bump.
	const float* sampleData(int ch = 0) const { return (ch ? bufR_ : bufL_).data(); }
	// Drawn in place of sampleData when the snapshot says so. The engine's own
	// copy, so the slot can go while it's being drawn.
	const loooop::LoopOutline& outline() const { return outline_; }

	// GUI-thread introspection for the display. All fields cross the
	// audio->GUI boundary via single-word atomics; the double playhead pos is
	// mirrored into an atomic<float> because a raw 64-bit read can tear on
	// 32-bit ARM. The raw loop buffers (bufL_/bufR_) are read unlatched by the
	// display: the audio thread writes, the GUI reads, tolerating a transient
	// tear that self-corrects on the next waveformRevision() bump.
	struct DisplaySnapshot {
		std::uint32_t loopLen;      // frozen loop length, samples; 0 = no loop yet
		bool outlined;              // draw outline(), not sampleData()
		std::uint32_t recordedLen;  // samples written so far in the initial record pass
		bool recording;
		std::uint32_t grid;         // grid segments; 0 = off
		std::array<float, NUM_HEADS> headPos01;              // per-head position, 0..1
		std::array<float, NUM_HEADS> winStart01, winEnd01;   // per-head window, 0..1
		// false = head is silent awaiting a trigger (one-shot armed, or its
		// pass finished); displays draw the lane asleep so an armed head
		// doesn't look broken.
		std::array<bool, NUM_HEADS> playing;
	};
	// Buffer-shortfall flag. Set when setSampleRate() could not allocate the
	// record buffer for the new rate and kept the (smaller) buffer it already
	// had: the engine stays fully usable, but maxLoopSamples() — the maximum
	// loop time — is now less than maxSeconds at the new rate. Cleared by any
	// later successful reset()/setSampleRate(), since the condition no longer
	// holds. Hosts use this to tell the user once, e.g.
	//
	//     engine.setSampleRate(sr);
	//     if (engine.consumeBufferShortfall()) notify("...");
	//
	// Safe to read from the GUI/display thread while audio runs: it is a
	// single relaxed atomic, like the dispPos01_ display mirrors.
	bool bufferShortfall() const {
		return bufferShortfall_.load(std::memory_order_relaxed);
	}
	// Read-and-clear: returns true exactly once per shortfall event.
	bool consumeBufferShortfall() {
		return bufferShortfall_.exchange(false, std::memory_order_relaxed);
	}

	DisplaySnapshot displaySnapshot() const;
	std::uint32_t waveformRevision() const {
		return waveformRevision_.load(std::memory_order_acquire);
	}

private:
	void changeWriteMode(WriteMode m);   // slow path for setWriteMode
	void updateRateScalars(float sampleRate);
	void armOverdubPass();

	static constexpr double MINIMUM_LOOP_MILLISECONDS = 1.0;

	struct PlayHead {
		double pos = 0.0;
		float speed = 1.f, level = 1.f, centre = 0.5f, size = 1.f;
		bool oneShot = false, playing = true;
		float jitter = 0.f, jitterOff = 0.f, jitterNext = 0.f;
		float osRamp = 1.f;   // one-shot retrigger ramp-in gain
		float levelSm = 1.f;  // one-pole-smoothed level, matches the 1.0 level default
		bool gridExclude = false;   // this head ignores Grid quantization
		// Fade over a jump: the step between the last output before it and
		// the first after, added back and faded out.
		bool fadeStart = false;
		float fade = 0.f;                  // 1 -> 0 over the fade
		float fadeL = 0.f, fadeR = 0.f;    // the step
		float lastL = 0.f, lastR = 0.f;    // the previous sample's output
	};

	// Non-hot uncached entry points (restartHead, jumpHead, triggerOneShot):
	// delegate to windowBoundsUncached without touching the per-head cache.
	void windowBounds(const PlayHead& h, double& winStart, double& winLen) const;
	void windowBoundsUncached(const PlayHead& h, float jitterOff,
							  double& winStart, double& winLen) const;
	// Value-compare cache for the hot per-sample call sites:
	// grid-path windowBounds costs 3 double divides + 2 lround libm calls, but
	// all its inputs are control-rate, so recomputing every sample is wasted
	// work. Hosts call the setters every sample, so the cache MUST compare
	// values, not a dirty flag (a flag would be set every sample = always
	// dirty). flavor distinguishes the two call shapes sharing a head: 0 =
	// jitterOff (main window), 1 = jitterNext (seam preview).
	void windowBoundsCached(const PlayHead& h, int headIdx, int flavor,
							float jitterOff, double& winStart, double& winLen) const;
	struct WinCache {
		float size = -1.f, centre = -2.f, jitterOff = -2.f;
		int grid = -1; bool gridExclude = false;
		std::size_t loopLen = static_cast<std::size_t>(-1);
		double winStart = 0.0, winLen = 1.0;
	};
	// [head][flavor]: flavor 0 = h.jitterOff calls, 1 = h.jitterNext calls.
	mutable std::array<std::array<WinCache, 2>, NUM_HEADS> winCache_{};
	// Where the playheads read: Src gives a sample by channel and index. The
	// recording's, a slot's, or both while a slot is copied to be overdubbed.
	struct LiveSource;
	template <int Channels> struct SlotSource;
	struct CopySource;
	template <class Src>
	void runHeads(const Src& src, std::array<HeadOut, NUM_HEADS>& heads, bool dispTick);
	template <class Src>
	float readInterpolated(const PlayHead& h, const Src& src, int ch,
						   double winStart, double winLen) const;
	// Shared L/R Catmull-Rom read: one index computation for both channels.
	// Interior taps are read directly, matching readInterpolated
	// exactly; within 2 samples of a window edge it falls back to
	// readInterpolated per channel.
	template <class Src>
	void readInterpolatedLR(const PlayHead& h, const Src& src, double winStart, double winLen,
							float& outL, float& outR) const;
	template <class Src>
	float readRaw(double p, const Src& src, int ch) const;
	template <class Src>
	float tapWrapped(double x, double winStart, double winLen, const Src& src, int ch) const;
	template <class Src>
	void readHead(const PlayHead& h, int headIdx, const Src& src, double winStart, double winLen,
				  float& outL, float& outR) const;
	// Seam crossfade length in output samples for this head/window, capped to
	// half the window's output period; 0 disables (window too short,
	// crossfade off, or a one-shot head).
	int fadeLen(const PlayHead& h, double winLen) const;
	// One-shot end-of-pass fade length and gain: fadeLen's sizing, for any
	// head.
	int oneShotFadeLen(const PlayHead& h, double winLen) const;
	float oneShotFadeGain(const PlayHead& h, double winStart, double winLen, int F) const;
	void startFade(PlayHead& h);
	void fadeJumps(std::array<HeadOut, NUM_HEADS>& heads);
	// Moves a head outside its window to the window's start (its end in
	// reverse); true if it had to.
	bool enterWindow(PlayHead& h);
	void rollJitter(PlayHead& h);
	void commitJitter(PlayHead& h);
	// dispTick gates the position/window display-mirror stores:
	// dispPlaying_ is NOT gated here — one-shot pass endings must
	// publish immediately regardless of the throttle.
	void advanceHead(PlayHead& h, int idx, double winStart, double winLen, bool dispTick);
	// Slots
	void requestSwitch(loooop::LoopSlot* slot, Arrive arrive);
	void cancelSwitch();
	bool switchDue() const;
	void doSwitch();
	bool copySlotToTake();
	void copyFromSlot();
	void dropSlots();
	void fillTake();
	void finishTake(int state);
	void changeTake() {
		if (++takeVersion_ == 0) takeVersion_ = 1;
	}
	// The loop length as the display sees it, in one word with how to draw it
	void publishLoop() {
		const bool outlined = slot_ || copying_;
		dispLoopLen_.store(static_cast<std::uint32_t>(loopLen_) | (outlined ? kOutlined : 0u),
						   std::memory_order_relaxed);
	}
	void setLoopLength(std::size_t n) {
		loopLen_ = n;
		invLoopLen_ = n > 0 ? 1.f / static_cast<float>(n) : 0.f;
	}

	// Waveform-cache invalidation: bumped (release) after any change to the
	// recorded audio so display hosts re-render the static waveform only when
	// recorded audio actually changed. Only the audio thread writes; the
	// counter is kept non-atomic and published with a single atomic store.
	void bumpWaveformRevision() {
		waveformRevision_.store(++waveformRevisionCounter_, std::memory_order_release);
	}

	int numHeads_ = NUM_HEADS;
	std::vector<float> bufL_, bufR_;
	std::size_t maxSamples_ = 0;
	std::size_t writeIdx_ = 0;
	std::size_t loopLen_ = 0;
	float invLoopLen_ = 0.f;   // 1/loopLen_, kept in sync at every loopLen_ assignment; 0 when no loop
	// The slot playing, if one is; loopLen_ is then its length, and takeLen_
	// keeps the recording's
	loooop::LoopSlot* slot_ = nullptr;
	std::size_t takeLen_ = 0;
	uint32_t takeVersion_ = 1;
	uint32_t restoredVersion_ = 0, restoredFrom_ = 0;   // restoreTake's
	uint32_t refusals_ = 0;
	// Overdubbing a slot: it's copied to the record buffer from the start, well
	// ahead of the write position. copying_ is the slot while that goes on.
	static constexpr std::size_t kCopyFrames = 16;   // per sample
	loooop::LoopSlot* copying_ = nullptr;
	std::size_t copied_ = 0;
	std::atomic<uint32_t> toCopy_{0};   // frames of it left
	// A switch asked for that hasn't happened yet; nextSlot_ null is the recording
	bool switchPending_ = false;
	bool wrapped_ = false;   // playhead 1 has reached its loop's end
	Arrive arrive_ = Arrive::Restart;
	loooop::LoopSlot* nextSlot_ = nullptr;
	// The copy being made for copyTake
	loooop::LoopTake* take_ = nullptr;
	std::size_t takeFilled_ = 0;
	uint32_t takeFilling_ = 0;   // the version being copied
	loooop::LoopOutline outline_;

	bool recording_ = false;
	bool overdubEnabled_ = true;
	bool crossfade_ = true;
	bool smoothJumps_ = false;
	int grid_ = 0;                     // window snap grid, segments; 0 = off
	WriteMode writeMode_ = WriteMode::Add;
	// Decay-mode one-pole LP along the write path (HF rolloff per pass).
	// Fixed corner; the coefficient follows the sample rate.
	static constexpr float DECAY_LP_HZ = 6000.f;
	float decayLpL_ = 0.f, decayLpR_ = 0.f;
	float decayLpA_ = 1.f;
	// Overdub declick: write gain ramps 0->1 on overdub start, 1->0 on
	// stop, over xfadeSamples_. Gain is applied write-then-advance, so the
	// first sample of an overdub pass is written at gain 0.
	float odGain_ = 1.f;
	float odGainStep_ = 0.f;   // per-sample increment; 0 when xfadeSamples_==0
	bool stopPending_ = false;
	float writeFeedback() const {
		switch (writeMode_) {
			case WriteMode::Replace: return 0.f;
			case WriteMode::Layer:
			case WriteMode::Decay:   return LAYER_FEEDBACK;
			default:                 return 1.f;
		}
	}
	std::uint32_t xfadeSamples_ = 0;   // ~5 ms at the current sample rate; set in reset()
	float fadeStep_ = 1.f;     // 1 / xfadeSamples_
	float osRampStep_ = 1.f;   // ~1 ms retrigger ramp-in; set with xfadeSamples_
	// Head-level one-pole smoothing coefficient, ~2 ms; ==1 at test rates.
	float levelAlpha_ = 1.f;
	double minWinLen_ = 48.0;   // ceil(sampleRate · 1 ms); set in reset()/setSampleRate()
	float sampleRate_ = 48000.f;
	float maxSeconds_ = 60.f;
	std::uint32_t rng_ = 0x9E3779B9u;
	PlayHead heads_[NUM_HEADS];

	// display mirrors (audio thread stores, GUI thread loads)
	static constexpr std::uint32_t kOutlined = 1u << 31;
	std::atomic<std::uint32_t> dispLoopLen_{0};   // see publishLoop
	std::atomic<std::uint32_t> dispRecLen_{0};
	std::atomic<bool> dispRecording_{false};
	std::atomic<std::uint32_t> dispGrid_{0};
	std::atomic<std::uint32_t> waveformRevision_{0};
	std::uint32_t waveformRevisionCounter_ = 0;
	// Per-sample bump throttle during recording: a release store is a full
	// memory barrier on ARMv7, and the churn also makes MetaModule's GUI
	// re-scan the whole waveform every frame while recording. Throttled to
	// ~23 Hz at 48 kHz; recording-state transitions bump unconditionally so
	// the display still converges immediately at pass boundaries.
	std::uint32_t revThrottle_ = 0;
	static constexpr std::uint32_t REV_THROTTLE_MASK = 2047;
	// Display-mirror store throttle: advanceHead's per-head
	// position/window stores (and the parked-head display block in process())
	// are gated to ~750 Hz at 48 kHz -- far above any display frame rate.
	// dispPlaying_ is excluded: state transitions (e.g. a one-shot pass
	// ending) must publish immediately, not wait for the next tick.
	std::uint32_t dispThrottle_ = 0;
	std::array<std::atomic<float>, NUM_HEADS> dispPos01_{};
	std::array<std::atomic<float>, NUM_HEADS> dispWinStart01_{};
	std::array<std::atomic<float>, NUM_HEADS> dispWinEnd01_{};
	std::array<std::atomic<bool>, NUM_HEADS> dispPlaying_{};

	// Sticky "running on a smaller buffer than requested" flag (see
	// bufferShortfall()). Atomic because the GUI thread polls it while the
	// audio thread's setSampleRate() may be setting it.
	std::atomic<bool> bufferShortfall_{false};
};
