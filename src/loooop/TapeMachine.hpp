#pragma once
#include "ExpanderLink.hpp"
#include <cstdint>

// Tape's tape machine, apart from Rack so the tests can reach it.
namespace loooop {

// The speeds, slowest reverse to fastest forward. The first and last are the
// superfast ones.
constexpr int kTapeSpeeds = 8;
constexpr int kTapeNormal = 5;   // forward at normal speed
constexpr int tapeFirst(bool superfast) { return superfast ? 0 : 1; }
constexpr int tapeLast(bool superfast) { return kTapeSpeeds - 1 - tapeFirst(superfast); }

// SPEED's CV as a place in that list, before rounding
enum TapeSpeedRange { kSpeedSemitones, kSpeedBipolar5, kSpeedBipolar10, kSpeedUnipolar5, kSpeedUnipolar10, kSpeedRanges };
inline float tapeSpeedPosition(int range, float volts, bool superfast) {
	const float first = float(tapeFirst(superfast)), last = float(tapeLast(superfast));
	float along;   // steps past the first
	switch (range) {
		default: along = volts * 12.f; break;
		case kSpeedBipolar5: along = (volts + 5.f) * 0.1f * (last - first); break;
		case kSpeedBipolar10: along = (volts + 10.f) * 0.05f * (last - first); break;
		case kSpeedUnipolar5: along = volts * 0.2f * (last - first); break;
		case kSpeedUnipolar10: along = volts * 0.1f * (last - first); break;
	}
	return std::clamp(first + along, first, last);
}

// The transport: play and pause, the chosen speed, and the tape's inertia.
// Speeds are multiples of normal, negative backward.
class TapeTransport {
public:
	bool playing() const { return playing_; }
	int choice() const { return choice_; }
	float speed() const { return speed_; }

	static float speedOf(int choice) {
		constexpr float kSpeeds[kTapeSpeeds] = {-4.f, -2.f, -1.f, -0.5f, 0.5f, 1.f, 2.f, 4.f};
		return kSpeeds[choice];
	}

	// These say whether anything changed. A speed chosen while paused waits
	// for play.
	bool choose(int choice) {
		choice = std::clamp(choice, 0, kTapeSpeeds - 1);
		const bool changed = choice != choice_;
		choice_ = choice;
		return changed;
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
	void settle() {
		speed_ = target_ = goal();
		held_ = false;
	}

	// Moves on by dt seconds. A new speed takes `inertia` seconds to reach.
	void advance(float dt, float inertia) {
		const float want = goal();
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
	// Instead of advance() while SCRUB pulls the tape. Letting go takes it back
	// to its set speed, or to a stop.
	void hold(float speed) {
		speed_ = speed;
		held_ = true;
	}

private:
	float goal() const { return playing_ ? speedOf(choice_) : 0.f; }
	bool playing_ = true, held_ = false;
	int choice_ = kTapeNormal;
	float speed_ = 1.f, target_ = 1.f, rate_ = 0.f;
};

// SCRUB: a knob that pulls the tape by hand. Only its movement counts, not
// where it is. It takes hold when it moves, and lets go once it has been still
// for a moment.
class TapeScrub {
public:
	static constexpr float kTurn = 2.f;       // seconds of tape across the knob
	static constexpr float kStill = 0.2f;     // seconds
	static constexpr float kNoise = 0.004f;   // of the knob: less isn't movement
	static constexpr float kMaxSpeed = 8.f;

	// The knob is where it is, without having moved
	void prime(float knob) {
		mark_ = followed_ = knob;
		held_ = false;
		speed_ = 0.f;
	}
	// Whether it has hold of the tape. knob is 0..1.
	bool process(float knob, float dt) {
		if (std::fabs(knob - mark_) > kNoise) {
			if (!held_)
				followed_ = mark_;
			mark_ = knob;
			still_ = 0.f;
			held_ = true;
		}
		if (!held_)
			return false;
		// The tape follows within a twentieth of a second
		speed_ = std::clamp((mark_ - followed_) * (kTurn * 20.f), -kMaxSpeed, kMaxSpeed);
		followed_ += speed_ * dt * (1.f / kTurn);
		still_ += dt;
		if (still_ > kStill && std::fabs(mark_ - followed_) < 0.01f)
			held_ = false;
		return held_;
	}
	float speed() const { return speed_; }

private:
	float mark_ = 0.f, followed_ = 0.f, speed_ = 0.f, still_ = 0.f;
	bool held_ = false;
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
	std::atomic<float> clickLevel{0.f};      // 0..1: how loud the looper plays them
	std::atomic<float> drive{0.f}, wear{0.f};   // 0..1: how the tape sounds (TapeSound.hpp)
	std::atomic<bool> hiss{true};
	// The looper sets it every control block; Tape clears it to see
	std::atomic<bool> served{false};
};

} // namespace loooop
