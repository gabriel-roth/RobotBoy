#pragma once
#include "Keyframes.hpp"
#include "GrainPortrait.hpp"

// Frames' display beside Retours: a picture of the echoes its knobs make.
// Apart from Rack so the tests can reach it.
namespace loooop {

// One echo. Across runs 0 to 1, from the longest ago to now; up, from the
// lowest pitch to the highest. Its outline from the left: `rise` tall at the
// start, full height at `peak` of the way across, `fall` tall at the end.
struct EchoBar {
	float x, width;       // its left end
	float bottom, top;
	float rise, peak, fall;
	float alpha;          // 0 to 1
	bool second;          // of the extra tap, right of Interval's noon
	int repeat;           // 0 for the first
};

struct EchoPortrait {
	static constexpr int kRepeats = 12, kMax = 2 * kRepeats;
	std::array<EchoBar, kMax> bars{};
	int count = 0;
	float dry = 1.f;   // how bright the line at now is

	explicit EchoPortrait(const Keyframe& f) {
		auto clamped = [](float v, float lo, float hi) { return std::min(std::max(v, lo), hi); };
		auto knob = [&](int k) { return beadsKnobClamp(kFromRetours, k, f.values[k]); };
		// INTERVAL: longest at noon, closer together either way. TIME is up to
		// 16 times that. The first echo stays on the screen however late it is.
		const float turn = std::fabs(knob(BK_INTERVAL) - 0.5f) * 2.f;
		const float gap = (0.025f + 0.475f * std::pow(1.f - turn, 1.6f)) * (1.f + 15.f * knob(BK_TIME));
		const float extra = clamped((knob(BK_INTERVAL) - 0.5f) * 25.f, 0.f, 1.f);
		// FEEDBACK: level from repeat to repeat at the arrow, 82% of the way
		const float level = std::min(knob(BK_FEEDBACK) / 0.82f, 1.f);
		const float pitch = knob(BK_PITCH) - 0.5f;
		const float filter = (knob(BK_FILTER) - 0.5f) * 2.f;
		const float timeAr = std::fabs(knob(BK_TIME_AR)), pitchAr = std::fabs(knob(BK_PITCH_AR)), shapeAr = std::fabs(knob(BK_SHAPE_AR));
		const float wet = 0.45f + 0.55f * knob(BK_DRY_WET);
		dry = 1.f - 0.65f * knob(BK_DRY_WET);
		const float width = std::min(0.04f, gap * 0.6f);

		float strength = 1.f, open = 1.f;
		for (int i = 0; i < kRepeats; ++i) {
			// Each repeat is filtered and shifted again
			open *= 1.f - 0.5f * std::fabs(filter);
			for (int tap = 0; tap < (extra > 0.f ? 2 : 1); ++tap) {
				const int seed = i * 2 + tap;
				const float loud = strength * (tap ? 0.8f : 1.f);
				// The faintest fade out, and so do those leaving on the left
				float ago = gap * (float(i) + (tap ? 0.77f : 1.f)) + GrainPortrait::scatter(seed, 0) * 0.35f * timeAr * gap;
				if (i == 0)
					ago = std::min(ago, 1.f - width / 2.f);
				const float leaving = clamped((1.f - ago) / width + 0.5f, 0.f, 1.f);
				const float there = clamped((loud - 0.03f) * 20.f, 0.f, 1.f) * (i == 0 ? 1.f : leaving) * (tap ? extra : 1.f);
				if (there <= 0.f)
					continue;
				const float tall = std::max(0.8f * loud, 0.05f);
				const float middle = 0.5f + pitch * 0.7f * float(i + 1) * std::max(gap, 0.12f) + GrainPortrait::scatter(seed, 1) * 0.3f * pitchAr;
				EchoBar& b = bars[count++];
				b.width = width;
				b.x = clamped(1.f - ago - width / 2.f, 0.f, 1.f - width);
				// Low-pass takes the top off, high-pass the bottom
				const float cut = tall * (1.f - std::max(open, 0.12f));
				const float low = clamped(middle, 0.03f, 0.97f) - tall / 2.f;
				b.bottom = clamped(low + (filter > 0.f ? cut : 0.f), 0.f, 0.97f);
				b.top = clamped(low + tall - (filter < 0.f ? cut : 0.f), b.bottom + 0.03f, 1.f);
				// SHAPE, as Beads draws it out: flat, then a decay, a swell, a ramp
				const float shape = clamped(knob(BK_SHAPE) + GrainPortrait::scatter(seed, 2) * 0.5f * shapeAr, 0.f, 1.f);
				b.fall = std::max(1.f - 5.f * shape, 0.f);
				b.rise = b.fall;
				b.peak = shape <= 0.4f ? 0.f : shape <= 0.6f ? (shape - 0.4f) * 2.5f : 0.5f + (shape - 0.6f) * 1.25f;
				b.alpha = wet * there;
				b.second = tap;
				b.repeat = i;
			}
			strength *= level;
		}
	}
};

} // namespace loooop
