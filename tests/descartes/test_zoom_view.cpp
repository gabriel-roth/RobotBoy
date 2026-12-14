// Calque's zoom and scrolling math (src/descartes/ZoomView.hpp), Rack-free.
#include "descartes/ZoomView.hpp"
#include <cmath>
#include <cstdio>

using namespace descartes;

static int failures = 0;

static void check(bool ok, const char* what, float a = 0.f, float b = 0.f) {
	if (!ok) {
		if (failures < 20)
			std::printf("  FAIL %s [%g][%g]\n", what, a, b);
		failures++;
	}
}

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

int main() {
	// Visible steps: 32 fully out, 8 fully in, geometric in between
	check(near(visibleSteps(0.f), 32.f), "visible at zoom 0", visibleSteps(0.f));
	check(near(visibleSteps(1.f), 8.f), "visible at zoom 1", visibleSteps(1.f));
	check(near(visibleSteps(0.5f), 16.f), "visible at zoom 0.5", visibleSteps(0.5f));
	check(near(visibleSteps(-1.f), 32.f) && near(visibleSteps(2.f), 8.f), "zoom clamped");

	// Fully out the window is the bar, fixed, wherever the cursor is
	for (int i = 0; i <= 320; i++) {
		float c = i * 0.1f;
		check(near(windowStart(c, 32.f), 0.f), "start 0 fully out", c, windowStart(c, 32.f));
	}

	// The cursor is always on screen: its position in the window is in [0, v)
	static const float kCursors[] = {31.9f, 31.99f, 31.999f, 0.001f, 7.9f, 15.99f};
	for (int z = 0; z <= 100; z++) {
		float v = visibleSteps(z / 100.f);
		auto onScreen = [&](float c) {
			float start = windowStart(c, v);
			check(start >= 0.f && start < 32.f, "start in [0, 32)", start, c);
			float pos = cursorOffset(c, v);
			check(pos >= 0.f && pos < v, "cursor on screen", pos, v);
			// The same position as the cursor's distance from the window start
			float d = wrapStep(c - start) - pos;
			check(std::fabs(d) < 1e-3f || std::fabs(std::fabs(d) - 32.f) < 1e-3f, "offset matches start", pos, d);
		};
		for (int i = 0; i <= 320; i++)
			onScreen(i * 0.1f < 32.f ? i * 0.1f : 0.f);
		for (float c : kCursors)
			onScreen(c);
	}

	// Fully in the cursor sits a quarter from the left
	check(near(cursorOffset(20.f, 8.f), 2.f), "cursor at v/4 fully in");

	// The window wraps modulo 32: fully in, cursor 1 puts the start at 31
	check(near(windowStart(1.f, 8.f), 31.f), "wraps below 0", windowStart(1.f, 8.f));
	check(near(windowStart(0.f, 8.f), 30.f), "wraps at cursor 0", windowStart(0.f, 8.f));
	check(near(wrapStep(1.f - windowStart(1.f, 8.f)), 2.f), "offset across the wrap");
	check(near(wrapStep(33.f), 1.f) && near(wrapStep(-1.f), 31.f) && near(wrapStep(32.f), 0.f), "wrapStep");

	if (failures) {
		std::printf("test_zoom_view: %d failures\n", failures);
		return 1;
	}
	std::printf("test_zoom_view: all passed\n");
	return 0;
}
