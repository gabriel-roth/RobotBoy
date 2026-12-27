#pragma once
#include "Keyframes.hpp"

// Frames' display beside Particules: a picture of the grains its knobs make.
// Apart from Rack so the tests can reach it.
namespace loooop {

// One grain. Across and up run 0 to 1, from the oldest audio to the newest
// and from the lowest pitch to the highest; the length is of the same width.
struct GrainBar {
	float x, y, length;   // its left end, its middle, how long
	bool forward;
	float pan;     // -1 left to 1 right
	float alpha;   // 0 to 1
};

struct GrainPortrait {
	static constexpr int kMax = 15;
	std::array<GrainBar, kMax> bars{};
	int count = 0;
	float point = 0.f;   // SHAPE: the length of the bars' points, in bar heights

	// The same scatter every time, so a keyframe always looks like itself:
	// -1 to 1, another for each grain and use
	static float scatter(int grain, int use) {
		uint32_t h = uint32_t(grain * 8 + use + 1) * 2654435761u;
		h = (h ^ h >> 15) * 2246822519u;
		h = (h ^ h >> 13) * 3266489917u;
		return float((h ^ h >> 16) >> 8) / float(1 << 23) - 1.f;
	}

	explicit GrainPortrait(const Keyframe& f) {
		auto clamped = [](float v, float lo, float hi) { return std::min(std::max(v, lo), hi); };
		auto knob = [&](int k) { return beadsKnobClamp(kFromParticules, k, f.values[k]); };
		// DENSITY: more grains either way from noon, steady to the left and
		// scattered to the right. Noon makes none, but one dim bar stays to
		// show the other knobs. The last bar fades in as the number grows.
		const float turn = (knob(BK_DENSITY) - 0.5f) * 2.f, more = std::fabs(turn) * (kMax - 1);
		const float random = std::max(turn, 0.f);
		count = std::min(int(std::ceil(more)) + 1, kMax);
		// SIZE: shortest at about 10 o'clock, reversed below it
		constexpr float kShortest = -1.f / 3.f;
		const float size = knob(BK_SIZE);
		const bool forward = size >= kShortest;
		const float longer = forward ? (size - kShortest) / (1.f - kShortest) : (size - kShortest) / (-1.f - kShortest);
		const float timeAr = std::fabs(knob(BK_TIME_AR)), pitchAr = std::fabs(knob(BK_PITCH_AR));
		const float sizeAr = std::fabs(knob(BK_SIZE_AR)), shapeAr = std::fabs(knob(BK_SHAPE_AR));
		// As in Beads, anything random spreads the grains in stereo too
		const float spread = std::min(1.5f * random + timeAr + pitchAr + sizeAr + shapeAr, 1.f);
		const float wet = 0.45f + 0.55f * knob(BK_DRY_WET);
		point = 0.3f + 1.1f * knob(BK_SHAPE);

		for (int i = 0; i < count; ++i) {
			const float along = more > 0.f ? (clamped(float(i) / more, 0.f, 1.f) - 0.5f) * std::min(more, 1.f) : 0.f;
			const float length = clamped((0.05f + 0.45f * longer) * (1.f + 0.7f * sizeAr * scatter(i, 2)), 0.02f, 1.f);
			const float middle = 1.f - knob(BK_TIME) + along * (0.08f + 0.22f * std::fabs(turn))
				+ scatter(i, 0) * (0.1f * random + 0.5f * timeAr);
			GrainBar& b = bars[i];
			b.length = length;
			b.x = clamped(middle - length / 2.f, 0.f, 1.f - length);
			b.y = clamped(knob(BK_PITCH) + scatter(i, 1) * (0.04f * random + 0.42f * pitchAr), 0.f, 1.f);
			b.forward = forward;
			b.pan = i == 0 && count == 1 ? 0.f : clamped(scatter(i, 3) * spread, -1.f, 1.f);
			const float there = i == 0 ? 0.35f + 0.65f * std::min(more, 1.f) : std::min(more + 1.f - float(i), 1.f);
			b.alpha = wet * clamped(there, 0.f, 1.f);
		}
	}
};

} // namespace loooop
