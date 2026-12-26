#pragma once
#include "dsp/LoopEngine.hpp"
#include "ExpanderLink.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

// Frame' keyframes, apart from Rack so the tests can reach them.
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

// Every playhead knob's value, and which looper they came from: 1 playhead
// (Löp) or 4 (Loooop). A frame only sets the knobs its looper had.
struct Keyframe {
	int heads = 0;
	std::array<float, kKeyframeValues> values{};

	static constexpr int index(int head, int knob) { return head * KF_KNOBS + knob; }
	bool has(int head, int knob) const {
		return head < heads && (heads > 1 || knob <= KF_JITTER);
	}
	// The same as another, as far as the knobs in the mask go: the patch
	// keeps six decimals.
	bool matches(const Keyframe& other, int knobs) const {
		for (int h = 0; h < kKeyframeHeads; ++h)
			for (int k = 0; k < KF_KNOBS; ++k)
				if ((knobs >> k & 1) && has(h, k) && other.has(h, k)
						&& std::fabs(values[index(h, k)] - other.values[index(h, k)]) > 1e-4f)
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

	bool update(const Keyframe& f) {
		if (current() < 0)
			return false;
		frames_[current()] = f;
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

	// Previous and next, wrapping around
	bool step(int by) {
		const int n = count();
		return n > 0 && select(((current() + by) % n + n) % n);
	}

	// Any frame but the current one, from a random 32-bit number
	bool random(uint32_t r) {
		const int n = count();
		if (n < 2 || current() < 0)
			return select(0);
		const int i = int((uint64_t(r) * uint32_t(n - 1)) >> 32);
		return select(i < current() ? i : i + 1);
	}

private:
	std::array<Keyframe, kMax> frames_{};
	std::atomic<int> count_{0};
	std::atomic<int> current_{-1};
};

// GLIDE: moves the knobs to a keyframe over time. A knob turned meanwhile
// stays where it was put.
class KeyframeGlide {
public:
	bool active() const { return moving_ != 0; }
	void stop() { moving_ = 0; }

	void begin(const Keyframe& from, const Keyframe& to, int knobs, float seconds) {
		moving_ = 0;
		for (int h = 0; h < kKeyframeHeads; ++h)
			for (int k = 0; k < KF_KNOBS; ++k)
				if ((knobs >> k & 1) && from.has(h, k) && to.has(h, k))
					moving_ |= 1u << Keyframe::index(h, k);
		from_ = last_ = from.values;
		to_ = to.values;
		time_ = 0.f;
		rate_ = 1.f / seconds;
	}

	// Moves on by dt seconds. now: the knobs as they are. Calls
	// set(head, knob, value) for each knob still moving.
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

// The link between Frame and a looper (see LooperExpander). The looper
// fills `now`; Frame fills `target`, then counts the recall. If two
// recalls overlap, the second one's count makes the looper read again.
struct KeyframeLink : LooperExpander {
	using Values = std::array<std::atomic<float>, kKeyframeValues>;

	// Looper to Frame, every control block. 0 heads: nothing yet
	Values now{};
	std::atomic<int> nowHeads{0};
	std::atomic<bool> gliding{false};
	// Frame to the looper
	Values target{};
	std::atomic<int> targetHeads{0};
	std::atomic<uint32_t> recalls{0};
	std::atomic<float> glideSeconds{0.f};
	// Menu: the knobs a recall moves, a bit each, and whether it restarts
	// the running playheads. A glide never restarts them.
	std::atomic<int> recallKnobs{kAllKnobs};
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
