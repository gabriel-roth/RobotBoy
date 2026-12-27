#pragma once
#include "dsp/LoopEngine.hpp"
#include "ExpanderLink.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

// Frames' keyframes, apart from Rack so the tests can reach them.
namespace loooop {

// A playhead's knobs, in the order both loopers have them. Löp's playhead
// has the first four.
enum KeyframeKnob { KF_SIZE, KF_POSITION, KF_SPEED, KF_JITTER, KF_PAN, KF_LEVEL, KF_KNOBS };
constexpr int kKeyframeHeads = LoopEngine::NUM_HEADS;
constexpr int kKeyframeValues = kKeyframeHeads * KF_KNOBS;

inline float keyframeClamp(int knob, float v) {
	const float lo = knob == KF_SPEED ? -2.f : knob == KF_PAN ? -1.f : 0.f;
	const float hi = knob == KF_SPEED ? 2.f : 1.f;
	return v < hi ? (v > lo ? v : lo) : hi;
}

// Particules' knobs and then its trimpots, each in panel order, and Retours',
// which has others in three of the places. Their keyframes hold these in
// place of a looper's.
enum BeadsKnob {
	BK_TIME, BK_DENSITY, BK_PITCH, BK_SIZE, BK_SHAPE, BK_FEEDBACK, BK_REVERB, BK_DRY_WET,
	BK_TIME_AR, BK_PITCH_AR, BK_SIZE_AR, BK_SHAPE_AR, BK_FEEDBACK_CV, BK_REVERB_CV, BK_DRY_WET_CV,
	BK_KNOBS,
	BK_INTERVAL = BK_DENSITY, BK_FILTER = BK_SIZE, BK_FILTER_CV = BK_SIZE_AR
};
static_assert(BK_KNOBS <= kKeyframeValues);
constexpr int kFromParticules = -1, kFromRetours = -2;   // in place of a number of playheads
// Which bit of Recall's mask a knob goes by: the trimpots share the last
constexpr int kBeadsRecalls = BK_TIME_AR + 1;
constexpr int kAllBeadsKnobs = (1 << kBeadsRecalls) - 1;
inline bool recalls(int mask, int beadsKnob) {
	return mask >> std::min(beadsKnob, int(BK_TIME_AR)) & 1;
}

// from: kFromParticules or kFromRetours. Of the large knobs only SIZE goes below 0
inline float beadsKnobClamp(int from, int knob, float v) {
	const float lo = (knob == BK_SIZE && from == kFromParticules) || knob >= BK_TIME_AR ? -1.f : 0.f;
	return v < 1.f ? (v > lo ? v : lo) : 1.f;
}

// Every playhead knob's value, and which looper they came from: 1 playhead
// (Löp) or 4 (Loooop). A frame only sets the knobs its looper had. Or, with
// heads at kFromParticules or kFromRetours, the first BK_KNOBS values are
// that module's, and the frame has no playheads.
struct Keyframe {
	int heads = 0;
	std::array<float, kKeyframeValues> values{};

	static constexpr int index(int head, int knob) { return head * KF_KNOBS + knob; }
	bool has(int head, int knob) const {
		return head < heads && (heads > 1 || knob <= KF_JITTER);
	}
	bool fromBeads() const { return heads < 0; }
	// Whether value i is one of its own
	bool holds(int i) const { return fromBeads() ? i < BK_KNOBS : has(i / KF_KNOBS, i % KF_KNOBS); }
	// Whether a recall with this mask sets value i in both frames
	bool shares(const Keyframe& other, int i, int mask) const {
		if (fromBeads() || other.fromBeads())
			return heads == other.heads && i < BK_KNOBS && recalls(mask, i);
		const int h = i / KF_KNOBS, k = i % KF_KNOBS;
		return (mask >> k & 1) && has(h, k) && other.has(h, k);
	}
	// The same as another, as far as the knobs in the mask go: the patch
	// keeps six decimals.
	bool matches(const Keyframe& other, int mask) const {
		for (int i = 0; i < kKeyframeValues; ++i)
			if (shares(other, i, mask) && std::fabs(values[i] - other.values[i]) > 1e-4f)
				return false;
		return true;
	}
};
constexpr int kAllKnobs = (1 << KF_KNOBS) - 1;

// The list of keyframes and the current one. A fixed array: the UI thread
// reads it to save the patch while the audio thread edits it, and nothing
// may move under the reader.
class KeyframeBank {
public:
	static constexpr int kMax = 64;

	int count() const { return count_.load(std::memory_order_relaxed); }
	int current() const { return current_.load(std::memory_order_relaxed); }   // -1: none
	const Keyframe& frame(int i) const { return frames_[i]; }

	void clear() {
		current_.store(-1, std::memory_order_relaxed);
		count_.store(0, std::memory_order_relaxed);
	}

	// Adds a frame at the end and makes it current. False when full.
	bool save(const Keyframe& f) {
		const int n = count();
		if (n >= kMax)
			return false;
		frames_[n] = f;
		count_.store(n + 1, std::memory_order_relaxed);
		current_.store(n, std::memory_order_relaxed);
		return true;
	}

	// Deletes the current frame; the next one takes its number, or the one
	// before when it was the last.
	bool remove() {
		const int n = count(), c = current();
		if (c < 0)
			return false;
		for (int i = c; i + 1 < n; ++i)
			frames_[i] = frames_[i + 1];
		current_.store(std::min(c, n - 2), std::memory_order_relaxed);
		count_.store(n - 1, std::memory_order_relaxed);
		return true;
	}

	// Makes a frame current, the nearest if there's no such number. False
	// when there are none.
	bool select(int i) {
		if (count() == 0)
			return false;
		current_.store(std::clamp(i, 0, count() - 1), std::memory_order_relaxed);
		return true;
	}

	// Where a knob from 0 to 1 points among the frames there are, 0-based
	float at(float knob) const { return knob * float(std::max(count() - 1, 0)); }

	// Previous and next, wrapping around
	bool step(int by) {
		const int n = count();
		return n > 0 && select(((current() + by) % n + n) % n);
	}

private:
	std::array<Keyframe, kMax> frames_{};
	std::atomic<int> count_{0};
	std::atomic<int> current_{-1};
};

// A list for each kind of module, so that Frames shows only the keyframes made
// on the kind it's beside and keeps the others until it's back with them. A
// kind goes by its keyframes' heads.
class KeyframeBanks {
public:
	static constexpr int kKinds = 4;
	static constexpr int kKind[kKinds] = {1, kKeyframeHeads, kFromParticules, kFromRetours};

	KeyframeBank& operator[](int i) { return banks_[i]; }
	const KeyframeBank& operator[](int i) const { return banks_[i]; }
	// The list for a kind; null for none
	KeyframeBank* of(int heads) {
		const int i = find(heads);
		return i < 0 ? nullptr : &banks_[i];
	}

	// The list in use, which stays in use while nothing is attached
	KeyframeBank& active() { return banks_[active_.load(std::memory_order_relaxed)]; }
	bool serves(int heads) const { return find(heads) == active_.load(std::memory_order_relaxed); }
	void serve(int heads) {
		const int i = find(heads);
		if (i >= 0)
			active_.store(i, std::memory_order_relaxed);
	}

	void clear() {
		for (KeyframeBank& b : banks_)
			b.clear();
	}

private:
	static int find(int heads) {
		for (int i = 0; i < kKinds; ++i)
			if (kKind[i] == heads)
				return i;
		return -1;
	}
	std::array<KeyframeBank, kKinds> banks_{};
	std::atomic<int> active_{0};
};

// GLIDE: moves the knobs to a keyframe over time. A knob turned meanwhile
// stays where it was put.
class KeyframeGlide {
public:
	bool active() const { return moving_ != 0; }
	void stop() { moving_ = 0; }

	void begin(const Keyframe& from, const Keyframe& to, int mask, float seconds) {
		moving_ = 0;
		for (int i = 0; i < kKeyframeValues; ++i)
			if (from.shares(to, i, mask))
				moving_ |= 1u << i;
		from_ = last_ = from.values;
		to_ = to.values;
		time_ = 0.f;
		rate_ = 1.f / seconds;
	}

	// Moves on by dt seconds. now: the knobs as they are. Calls
	// set(head, knob, value) for each knob still moving. Particules'
	// and Retours' come as
	// if they were a looper's: Keyframe::index() gives which.
	template <class Set>
	void step(const Keyframe& now, float dt, Set&& set) {
		time_ += dt * rate_;
		const bool done = time_ >= 1.f;
		for (int h = 0; h < kKeyframeHeads; ++h)
			for (int k = 0; k < KF_KNOBS; ++k) {
				const int i = Keyframe::index(h, k);
				if (!(moving_ >> i & 1))
					continue;
				if (now.values[i] != last_[i]) {
					moving_ &= ~(1u << i);
					continue;
				}
				last_[i] = done ? to_[i] : from_[i] + (to_[i] - from_[i]) * time_;
				set(h, k, last_[i]);
			}
		if (done)
			moving_ = 0;
	}

private:
	static_assert(kKeyframeValues <= 32);
	uint32_t moving_ = 0;   // a bit per value
	std::array<float, kKeyframeValues> from_{}, to_{}, last_{};
	float time_ = 0.f, rate_ = 1.f;
};

// Marks Particules and Retours, the other modules Frames works for.
struct KeyframeHost {
	virtual ~KeyframeHost() = default;
};

// The link between Frames and a looper (see LooperExpander) or one of these,
// which does the same as a looper here. The looper fills `now`; Frames
// fills `target`, then counts the recall. If two recalls overlap, the second
// one's count makes the looper read again.
struct KeyframeLink : LooperExpander {
	using Values = std::array<std::atomic<float>, kKeyframeValues>;

	// The Particules or Retours it has chosen, in place of a looper
	std::atomic<const KeyframeHost*> beadsHost{nullptr};
	// Looper to Frames, every control block. 0 heads: nothing yet
	Values now{};
	std::atomic<int> nowHeads{0};
	std::atomic<bool> gliding{false};
	// Frames to the looper
	Values target{};
	std::atomic<int> targetHeads{0};
	std::atomic<uint32_t> recalls{0};
	std::atomic<float> glideSeconds{0.f};
	// Menu: the knobs a recall moves, a bit each, and whether it restarts
	// the running playheads.
	std::atomic<int> recallKnobs{kAllKnobs};
	std::atomic<int> recallBeadsKnobs[2] = {{kAllBeadsKnobs}, {kAllBeadsKnobs}};   // Particules', Retours'
	std::atomic<int>& beadsRecall(int from) { return recallBeadsKnobs[from == kFromRetours]; }
	std::atomic<bool> restart{true};

	void recall(const Keyframe& f) {
		write(target, targetHeads, f);
		recalls.fetch_add(1, std::memory_order_release);
	}
	Keyframe knobs() const { return read(now, nowHeads); }

	static void write(Values& values, std::atomic<int>& heads, const Keyframe& f) {
		for (int i = 0; i < kKeyframeValues; ++i)
			values[i].store(f.values[i], std::memory_order_relaxed);
		heads.store(f.heads, std::memory_order_relaxed);
	}
	static Keyframe read(const Values& values, const std::atomic<int>& heads) {
		Keyframe f;
		f.heads = heads.load(std::memory_order_relaxed);
		for (int i = 0; i < kKeyframeValues; ++i)
			f.values[i] = values[i].load(std::memory_order_relaxed);
		return f;
	}
};

} // namespace loooop
