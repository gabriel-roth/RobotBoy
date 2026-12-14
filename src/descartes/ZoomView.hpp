// Calque (Robot Boy): the zoom and scrolling math for the Descartes pattern
// display, Rack-free so it can be tested on its own. Positions are in steps
// along the 32-step bar, which wraps: the step after 31 is 0.
#pragma once

#include <cmath>

namespace descartes {

static constexpr float kBarSteps = 32.f;

// x modulo 32, in [0, 32)
inline float wrapStep(float x) {
	float r = std::fmod(x, kBarSteps);
	if (r < 0.f)
		r += kBarSteps;
	// fmod of a tiny negative plus 32 can round up to 32
	if (r >= kBarSteps)
		r = 0.f;
	return r;
}

// Steps on screen for Zoom 0..1: 32 fully out to 8 fully in, geometric so
// each turn of the knob zooms by the same factor.
inline float visibleSteps(float zoom) {
	if (zoom < 0.f)
		zoom = 0.f;
	if (zoom > 1.f)
		zoom = 1.f;
	return kBarSteps * std::pow(0.25f, zoom);
}

// How far the window follows the cursor: 0 fully out (the bar, fixed), 1
// fully in (the cursor held a quarter from the left).
inline float followAmount(float visible) {
	float t = (kBarSteps - visible) / 24.f;
	return t < 0.f ? 0.f : t > 1.f ? 1.f : t;
}

// The step at the window's left edge, in [0, 32), for a cursor in [0, 32)
inline float windowStart(float cursor, float visible) {
	return wrapStep(followAmount(visible) * (cursor - visible * 0.25f));
}

// The cursor's position in the window, in steps from its left edge:
// c (1 - t) + t v / 4, which stays below v for cursors in [0, 32). Equal to
// wrapStep(cursor - windowStart(cursor, visible)).
inline float cursorOffset(float cursor, float visible) {
	float t = followAmount(visible);
	return cursor * (1.f - t) + t * visible * 0.25f;
}

}  // namespace descartes
