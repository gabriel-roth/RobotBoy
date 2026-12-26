#pragma once
#include "../shared/dsp_utils.hpp"
#include "../shared/halfband.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

// How Tape sounds: DRIVE pushes the tape, WEAR ages it. Based on the tape
// modules of ChowDSP-VCV by Jatin Chowdhury (GPL v3,
// https://github.com/jatinchowdhury18/ChowDSP-VCV): DRIVE is ChowTape and
// ChowTape Compression, WEAR is Loss, Degrade and Chew. Apart from Rack so the
// tests can reach it.
//
// Settings are worked out once per kInterval samples and ramped between, so
// moving a control costs no more than leaving it still.
namespace loooop {

// A value that moves evenly to its next setting over one control interval
struct TapeRamp {
	float value = 0.f, step = 0.f;
	void to(float target, float perSample) { step = (target - value) * perSample; }
	void jump(float v) { value = v; step = 0.f; }
	float next() { return value += step; }
};

// The shared 47-tap halfband pair (halfband.hpp), four taps at a time. Only the
// even taps and the center one aren't zero, and the even ones are symmetrical,
// so the history can run forward.
class TapeOversampler {
public:
	static constexpr int kDelay = robotboy::kHbCenter;   // there and back, in samples

	void reset() { *this = TapeOversampler(); }

	void up(float x, float* two) {
		const float* past = up_.push(x);
		two[0] = 2.f * dot(past);
		two[1] = 2.f * kCenterTap * past[kTaps - 1 - robotboy::kHbCenterDelay];
	}
	float down(float a, float b) {
		const float* first = first_.push(a);
		return dot(second_.push(b)) + kCenterTap * first[kTaps - 1 - robotboy::kHbCenterDelay];
	}

private:
	static constexpr int kTaps = robotboy::kHbHalf;
	static constexpr float kCenterTap = robotboy::kHalfbandTaps[robotboy::kHbCenter];
	static constexpr std::array<float, kTaps> kEven = [] {
		std::array<float, kTaps> t{};
		for (int i = 0; i < kTaps; i++)
			t[size_t(i)] = robotboy::kHalfbandTaps[2 * i];
		return t;
	}();

	// The last kTaps samples in one piece, oldest first: each is written twice
	struct History {
		float v[2 * kTaps] = {};
		int at = 0;
		const float* push(float x) {
			v[at] = v[at + kTaps] = x;
			at = at + 1 == kTaps ? 0 : at + 1;
			return v + at;
		}
	};

	static float dot(const float* x) {
#ifdef __ARM_NEON
		float32x4_t sum = vmulq_f32(vld1q_f32(x), vld1q_f32(kEven.data()));
		for (int i = 4; i < kTaps; i += 4)
			sum = vmlaq_f32(sum, vld1q_f32(x + i), vld1q_f32(kEven.data() + i));
		const float32x2_t half = vadd_f32(vget_low_f32(sum), vget_high_f32(sum));
		return vget_lane_f32(vpadd_f32(half, half), 0);
#else
		float sum[4] = {};
		for (int i = 0; i < kTaps; i += 4)
			for (int k = 0; k < 4; k++)
				sum[k] += x[i + k] * kEven[size_t(i + k)];
		return (sum[0] + sum[2]) + (sum[1] + sum[3]);
#endif
	}

	History up_, first_, second_;
};

// Magnetic hysteresis (Jiles-Atherton), as in ChowTape's
// HysteresisProcessing, in single precision. Its RK2 solver, with the last
// step's change standing in for the first of the two evaluations: half the
// work, and the same harmonics as the original's best solver to about 1.5 dB.
// The model depends on how far the input moves, not how fast, so the sample
// rate drops out.
class TapeHysteresis {
public:
	struct Settings {
		float ms = 1.f, invA = 4.f;   // saturation level; 1 / the curve's width
		float c = 0.7f, nc = 0.3f;    // reversible and irreversible shares
		float slope = 2.8f;           // c * ms / a
		// ChowTape's Drive, Saturation and Bias, 0..1
		void set(float drive, float sat, float bias) {
			ms = 1.5f - sat;
			invA = (1e-6f + 6.f * drive) / ms;
			c = std::sqrt(bias) - 0.01f;
			nc = 1.f - c;
			slope = c * ms * invA;
		}
	};

	void reset() { m_ = h_ = dh_ = dm_ = 0.f; }

	float process(float h, const Settings& s) {
		// The input's movement, by the alpha transform (alpha 0.25)
		const float dh = 1.25f * (h - h_) - 0.25f * dh_;
		dm_ = change(m_ + 0.5f * dm_, 0.5f * (h + h_), 0.5f * (dh + dh_), s);
		m_ += dm_;
		// Magnetization can't pass saturation
		m_ = m_ < s.ms ? (m_ > -s.ms ? m_ : -s.ms) : s.ms;
		h_ = h;
		dh_ = dh;
		return m_;
	}

private:
	static constexpr float kAlpha = 1.6e-3f, kK = 0.47875f;

	// The Langevin function coth(x) - 1/x and its slope, from a table up to
	// kReach. Past it coth is 1.
	static constexpr int kPerUnit = 16, kReach = 16;
	struct Point { float l, d; };
	static const Point* table() {
		static const auto points = [] {
			std::array<Point, kReach * kPerUnit + 2> p{};
			for (size_t i = 1; i < p.size(); i++) {
				const double x = double(i) / kPerUnit, coth = 1.0 / std::tanh(x);
				p[i] = {float(coth - 1.0 / x), float(1.0 / (x * x) - coth * coth + 1.0)};
			}
			p[0] = {0.f, 1.f / 3.f};
			return p;
		}();
		return points.data();
	}
	const Point* const table_ = table();

	// How far the magnetization moves as the field moves by dh
	float change(float m, float h, float dh, const Settings& s) const {
		const float q = (h + kAlpha * m) * s.invA, x = std::fabs(q);
		float l, d;
		if (x < float(kReach)) {
			const float at = x * float(kPerUnit);
			const int i = int(at);
			const float f = at - float(i);
			const Point &a = table_[i], &b = table_[i + 1];
			l = a.l + f * (b.l - a.l);
			d = a.d + f * (b.d - a.d);
		}
		else {
			const float r = 1.f / x;
			l = 1.f - r;
			d = r * r;
		}
		const float diff = s.ms * (q < 0.f ? -l : l) - m;
		const bool up = dh >= 0.f;
		// Only movement toward the curve is irreversible
		const float irr = up == (diff > 0.f) ? s.nc * diff : 0.f;
		const float den = (up ? s.nc * kK : -s.nc * kK) - kAlpha * diff;
		const float rev = s.slope * d;
		return dh * (irr + rev * den) / (den * (1.f - kAlpha * rev));
	}

	float m_ = 0.f, h_ = 0.f, dh_ = 0.f, dm_ = 0.f;
};

struct TapeSoundSettings {
	float drive = 0.f, wear = 0.f;   // 0..1
	float speed = 1.f;               // of the tape: negative backward
	float gain = 1.f;                // fades the hiss as the tape stops
	bool hiss = true;
};

class TapeSound {
public:
	static constexpr int kInterval = 32;

	TapeSound() { setSampleRate(48000.f); }

	void setSampleRate(float sampleRate) {
		sampleRate_ = sampleRate;
		dt_ = kInterval / sampleRate;
		envAttack_ = robotboy::smootherAlpha(sampleRate, 0.005f);
		envRelease_ = robotboy::smootherAlpha(sampleRate, 0.12f);
		for (Side& s : sides_)
			s.dc.setCutoff(15.f, sampleRate);
		reset();
	}

	void reset() {
		driveOn_ = wearOn_ = false;
		driveMix_.jump(0.f);
		wearMix_.jump(0.f);
		resetDrive();
		resetWear();
	}

	// Anything to do? If not, process() needn't be called.
	bool active() const { return driveOn_ || wearOn_; }

	// Every kInterval samples
	void control(const TapeSoundSettings& s) {
		controlDrive(s);
		controlWear(s);
	}

	// Stereo, where 1 is 5 V
	void process(float& l, float& r) {
		if (driveOn_)
			processDrive(l, r);
		if (wearOn_)
			processWear(l, r);
	}

private:
	static constexpr float kPerSample = 1.f / kInterval;
	static constexpr float kFade = 0.01f;    // seconds to bring an effect in or out
	// A knob counts as up past the first of these and as down below the
	// second, so noise at zero doesn't switch it on and off
	static constexpr float kOn = 0.006f, kOff = 0.003f;
	static constexpr int kDelay = TapeOversampler::kDelay;

	struct Side {
		// DRIVE
		TapeOversampler over;
		TapeHysteresis tape;
		robotboy::DcBlocker dc;
		float dry[kDelay] = {};
		// WEAR
		float low1 = 0.f, low2 = 0.f;    // the muffling's two poles
		float bump1 = 0.f, bump2 = 0.f;  // the low bump's
		TapeRamp level, drop;
		float wander = 0.f;              // this side's own unsteadiness
		float dropShare = 1.f;           // of the dropout under way
	};

	// 0 or 1 by the knob, moving there over kFade. True while it's in use.
	bool engage(TapeRamp& mix, bool wasOn, float knob) const {
		mix.value = std::clamp(mix.value, 0.f, 1.f);
		const bool want = knob > (wasOn && mix.step >= 0.f ? kOff : kOn);
		const float move = dt_ / kFade;
		const float target = want ? std::min(mix.value + move, 1.f) : std::max(mix.value - move, 0.f);
		mix.to(target, kPerSample);
		if (!want && mix.value < 1e-6f) {
			mix.jump(0.f);
			return false;
		}
		return true;
	}

	// DRIVE

	void resetDrive() {
		for (Side& s : sides_) {
			s.over.reset();
			s.tape.reset();
			s.dc.reset();
			std::fill(std::begin(s.dry), std::end(s.dry), 0.f);
		}
		env_ = 0.f;
		dryAt_ = 0;
	}

	void controlDrive(const TapeSoundSettings& s) {
		const bool was = driveOn_;
		driveOn_ = engage(driveMix_, was, s.drive);
		if (!driveOn_)
			return;
		const float d = std::clamp(s.drive, 0.f, 1.f);
		const float rough = std::max(d - 0.6f, 0.f) * 2.5f;
		hysteresis_.set(0.15f + 0.75f * d, 0.3f + 0.5f * d, 0.5f - 0.25f * rough);
		// The knob's first few percent bring the tape in over the clean loop
		const float blend = std::min(d * 25.f, 1.f);
		const float in = compression(6.f * d), out = makeup(d);
		if (!was) {
			resetDrive();
			driveBlend_.jump(blend);
			driveIn_.jump(in);
			driveOut_.jump(out);
		}
		driveBlend_.to(blend, kPerSample);
		driveIn_.to(in, kPerSample);
		driveOut_.to(out, kPerSample);
	}

	// ChowTape Compression's curve: quiet passages come up by `amount` dB,
	// loud ones go down. One gain for both sides, from the louder.
	float compression(float amount) const {
		const float db = 20.f * std::log10(std::max(env_, 1e-5f));
		const float over = db + 2.f * amount;
		const float gain = over < 0.f ? amount : std::log(over + 1.f) - amount - db;
		return std::pow(10.f, 0.05f * gain);
	}

	// Evens out the loudness: measured for loops around 5 V peaks
	static constexpr int kMakeups = 9;
	static float makeup(float d) {
		constexpr float kMakeup[kMakeups] = {3.560f, 2.160f, 1.536f, 1.164f, 0.984f, 0.877f, 0.852f, 0.851f, 0.888f};
		const float at = d * float(kMakeups - 1);
		const int i = std::min(int(at), kMakeups - 2);
		return kMakeup[i] + (at - float(i)) * (kMakeup[i + 1] - kMakeup[i]);
	}

	void processDrive(float& l, float& r) {
		const float peak = std::max(std::fabs(l), std::fabs(r));
		env_ += (peak > env_ ? envAttack_ : envRelease_) * (peak - env_);
		const float mix = driveMix_.next(), in = driveIn_.next(), out = driveOut_.next();
		const float blend = driveBlend_.next();
		l = driveSide(sides_[0], l, mix, blend, in, out);
		r = driveSide(sides_[1], r, mix, blend, in, out);
		dryAt_ = dryAt_ + 1 == kDelay ? 0 : dryAt_ + 1;
	}

	float driveSide(Side& s, float x, float mix, float blend, float in, float out) {
		// The clean loop, held back to line up with the oversampled one
		const float dry = s.dry[dryAt_];
		s.dry[dryAt_] = x;
		float two[2];
		s.over.up(std::clamp(x * in, -8.f, 8.f), two);
		const float a = s.tape.process(two[0], hysteresis_);
		const float b = s.tape.process(two[1], hysteresis_);
		const float wet = s.dc.process(s.over.down(a, b)) * out;
		const float y = dry + blend * (wet - dry);
		return x + mix * (y - x);
	}

	// WEAR

	void resetWear() {
		for (Side& s : sides_) {
			s.low1 = s.low2 = s.bump1 = s.bump2 = 0.f;
			s.level.jump(1.f);
			s.drop.jump(0.f);
			s.wander = 0.f;
		}
		wander_ = dropLeft_ = dropped_ = 0.f;
		dropWait_ = 1.f;
	}

	void controlWear(const TapeSoundSettings& s) {
		const bool was = wearOn_;
		wearOn_ = engage(wearMix_, was, s.wear);
		if (!wearOn_)
			return;
		if (!was)
			resetWear();
		const float w = std::clamp(s.wear, 0.f, 1.f);
		const float speed = std::min(std::fabs(s.speed), 8.f);
		// Damage is on the tape, so it goes by as fast as the tape does
		const float moved = dt_ * speed;

		const float pull = std::min(moved * 12.f, 1.f), kick = std::sqrt(pull);
		wander_ += pull * -wander_ + kick * (uniform() - 0.5f);
		const float drop = dropouts(w, moved);

		// Tape holds waves of a fixed length, so what it loses moves with speed
		const float dull = 1.f - 0.75f * drop;
		const float cutoff = 40000.f * std::exp(-3.f * w + 0.8f * w * wander_) * speed * dull;
		const float low = 1.f - std::exp(-6.2831853f * std::clamp(cutoff, 40.f, 0.45f * sampleRate_) / sampleRate_);
		const float g = 3.1415927f * std::clamp(90.f * speed, 20.f, 400.f) / sampleRate_;
		const float bump = 0.45f * std::min(w * 3.f, 1.f);
		const float worn = std::max(w - 0.3f, 0.f) * (1.f / 0.7f);
		const float hiss = s.hiss ? 0.07f * worn * std::sqrt(worn) * s.gain : 0.f;
		if (!was) {
			low_.jump(low);
			bumpG_.jump(g);
			bumpGain_.jump(bump);
			hiss_.jump(hiss);
		}
		low_.to(low, kPerSample);
		bumpG_.to(g, kPerSample);
		bumpGain_.to(bump, kPerSample);
		hiss_.to(hiss, kPerSample);
		for (Side& side : sides_) {
			side.wander += pull * -side.wander + kick * (uniform() - 0.5f);
			// Up to about 4 dB either way, mostly shared
			const float unsteady = w * (0.7f * wander_ + 0.3f * side.wander);
			side.level.to(std::clamp(1.f + 0.5f * unsteady, 0.4f, 1.5f), kPerSample);
			side.drop.to(drop * side.dropShare, kPerSample);
		}
	}

	// How far into a dropout the tape is, 0..1. They come from 60% of the knob
	// up: every few seconds at first, several a second at the top.
	float dropouts(float w, float moved) {
		const float bad = std::max(w - 0.6f, 0.f) * 2.5f;
		float target = 0.f;
		if (dropLeft_ > 0.f) {
			dropLeft_ -= moved;
			target = dropDepth_;
		}
		else if (bad > 0.f && (dropWait_ -= moved * (0.25f + 2.5f * bad * bad)) <= 0.f) {
			dropWait_ = 0.3f + 1.4f * uniform();
			dropLeft_ = 0.03f + (0.05f + 0.15f * bad) * uniform();
			dropDepth_ = (0.35f + 0.65f * bad) * (0.6f + 0.4f * uniform());
			// Both sides, one of them less
			sides_[0].dropShare = sides_[1].dropShare = 1.f;
			sides_[uniform() < 0.5f].dropShare = 0.4f + 0.6f * uniform();
		}
		dropped_ += std::min(dt_ * (1.f / 0.008f), 1.f) * (target - dropped_);
		return dropped_;
	}

	void processWear(float& l, float& r) {
		const float mix = wearMix_.next(), low = low_.next(), hiss = hiss_.next();
		const float g = bumpG_.next(), bump = bumpGain_.next();
		l += mix * (wearSide(sides_[0], l, low, hiss, g, bump) - l);
		r += mix * (wearSide(sides_[1], r, low, hiss, g, bump) - r);
	}

	float wearSide(Side& s, float x, float low, float hiss, float g, float bump) {
		// In a dropout the tape loses contact, and quiet parts go first
		const float drop = s.drop.next();
		float y = x;
		if (drop > 1e-4f)
			y *= 1.f - drop * (1.f - 0.6f * std::min(std::fabs(x), 1.f));
		y += hiss * noise();
		s.low1 += low * (y - s.low1);
		s.low2 += low * (s.low1 - s.low2);
		y = s.low2;
		// The low bump: a gentle bandpass (state variable, Q near 1) added in
		s.bump1 += 2.f * g * (y - s.bump1 - s.bump2);
		s.bump2 += 2.f * g * s.bump1;
		return (y + bump * s.bump1) * s.level.next();
	}

	// Chance

	uint32_t random() { return rng_ = rng_ * 1664525u + 1013904223u; }
	float uniform() { return float(random() >> 8) * (1.f / 16777216.f); }
	float noise() { return float(int32_t(random())) * (1.f / 2147483648.f); }

	float sampleRate_ = 48000.f, dt_ = 0.f;
	Side sides_[2];
	uint32_t rng_ = 0x2545F491u;

	bool driveOn_ = false;
	TapeHysteresis::Settings hysteresis_;
	TapeRamp driveMix_, driveBlend_, driveIn_, driveOut_;
	float env_ = 0.f, envAttack_ = 1.f, envRelease_ = 1.f;
	int dryAt_ = 0;

	bool wearOn_ = false;
	TapeRamp wearMix_, low_, bumpG_, bumpGain_, hiss_;
	float wander_ = 0.f;
	float dropLeft_ = 0.f, dropWait_ = 1.f, dropDepth_ = 0.f, dropped_ = 0.f;
};

} // namespace loooop
