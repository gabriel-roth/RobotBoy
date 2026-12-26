#pragma once
#include "ExpanderLink.hpp"
#include <cstdint>

// Tape's tape machine, apart from Rack so the tests can reach it.
namespace loooop {

constexpr int kTapeSpeeds = 6;
constexpr int kTapeNormal = 4;   // forward at normal speed

// The transport: play and pause, the chosen speed, and the tape's inertia.
// Speeds are multiples of normal, negative backward.
class TapeTransport {
public:
	bool playing() const { return playing_; }
	int choice() const { return choice_; }
	float speed() const { return speed_; }

	static float speedOf(int choice, bool superfast) {
		constexpr float kSpeeds[kTapeSpeeds] = {-2.f, -1.f, -0.5f, 0.5f, 1.f, 2.f};
		const float s = kSpeeds[choice];
		return superfast && std::fabs(s) == 2.f ? s * 2.f : s;
	}

	// These say whether anything changed. A speed chosen while paused waits
	// for play.
	bool choose(int choice) {
		choice = std::clamp(choice, 0, kTapeSpeeds - 1);
		const bool changed = choice != choice_;
		choice_ = choice;
		return changed;
	}
	bool step(int by) { return choose((choice_ + by + kTapeSpeeds) % kTapeSpeeds); }
	// Any speed but the current one, from a random 32-bit number
	bool random(uint32_t r) {
		const int i = int((uint64_t(r) * uint32_t(kTapeSpeeds - 1)) >> 32);
		return choose(i < choice_ ? i : i + 1);
	}
	bool play(bool on) {
		const bool changed = on != playing_;
		playing_ = on;
		return changed;
	}
	// The other way at once, without inertia. A paused tape stays paused.
	void reverse() {
		choice_ = kTapeSpeeds - 1 - choice_;
		speed_ = -speed_;
		target_ = -target_;
		rate_ = -rate_;
	}

	// Straight to the set speed, for when a patch opens
	void settle(bool superfast) {
		speed_ = target_ = goal(superfast);
		held_ = false;
	}

	// Moves on by dt seconds. A new speed takes `inertia` seconds to reach.
	void advance(float dt, float inertia, bool superfast) {
		const float want = goal(superfast);
		if (want != target_ || held_) {
			target_ = want;
			held_ = false;
			rate_ = (want - speed_) / inertia;
		}
		if (speed_ == target_)
			return;
		speed_ += rate_ * dt;
		if (rate_ == 0.f || (rate_ > 0.f ? speed_ >= target_ : speed_ <= target_))
			speed_ = target_;
	}
	// Instead of advance() while a hand is on the reel. Letting go takes the
	// tape back to its set speed, or to a stop.
	void hold(float speed) {
		speed_ = speed;
		held_ = true;
	}

private:
	float goal(bool superfast) const { return playing_ ? speedOf(choice_, superfast) : 0.f; }
	bool playing_ = true, held_ = false;
	int choice_ = kTapeNormal;
	float speed_ = 1.f, target_ = 1.f, rate_ = 0.f;
};

// The playheads fade out as the tape comes to a stop, rather than holding
// their last voltage: silent at rest, full from a twentieth of normal speed.
inline float tapeGain(float speed) {
	const float g = std::fabs(speed) * 20.f;
	return g < 1.f ? g : 1.f;
}

// The clunk of a transport button: a burst of noise over two short, damped
// tones. Costs one comparison when silent.
class TapeClick {
public:
	void fire(float sampleRate) {
		left_ = int(0.04f * sampleRate);
		set(low_, 170.f, 0.007f, 0.55f, sampleRate);
		set(high_, 1900.f, 0.002f, 0.35f, sampleRate);
		noise_ = 0.35f;
		noiseDecay_ = std::exp(-1.f / (0.0012f * sampleRate));
	}
	// -1..1
	float next() {
		if (left_ <= 0)
			return 0.f;
		--left_;
		rng_ = rng_ * 1664525u + 1013904223u;
		const float white = float(int32_t(rng_)) * (1.f / 2147483648.f);
		const float v = ring(low_) + ring(high_) + white * noise_;
		noise_ *= noiseDecay_;
		return v < 1.f ? (v > -1.f ? v : -1.f) : 1.f;
	}

private:
	struct Tone { float a = 0.f, b = 0.f, y1 = 0.f, y2 = 0.f; };
	static void set(Tone& t, float hz, float decay, float level, float sampleRate) {
		const float w = 6.2831853f * hz / sampleRate, r = std::exp(-1.f / (decay * sampleRate));
		t.a = 2.f * r * std::cos(w);
		t.b = -r * r;
		t.y1 = 0.f;
		t.y2 = -level * std::sin(w) / r;   // starts a sine at 0
	}
	static float ring(Tone& t) {
		const float y = t.a * t.y1 + t.b * t.y2;
		t.y2 = t.y1;
		t.y1 = y;
		return y;
	}
	Tone low_, high_;
	float noise_ = 0.f, noiseDecay_ = 0.f;
	int left_ = 0;
	uint32_t rng_ = 0x9E3779B9u;
};

// The link between Tape and a looper (see LooperExpander).
struct TapeLink : LooperExpander {
	// Tape to the looper, every control block: what to multiply each
	// playhead's speed and its output by
	std::atomic<float> speed{1.f}, gain{1.f};
	std::atomic<uint32_t> clicks{0};         // one more for each button sound
	std::atomic<bool> clicksToMix{false};    // menu: play them in the looper's mix
	// The looper sets it every control block; Tape clears it to see
	std::atomic<bool> served{false};
};

} // namespace loooop
