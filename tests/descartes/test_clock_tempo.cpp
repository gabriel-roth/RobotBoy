// Descartes: TEMPO follows the tempo at CLOCK
#include "descartes/ClockTempo.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using descartes::ClockTempo;

static const double kDt = 1.0 / 48000.0;

// One clock: a rise, then the rest of `seconds`
static void clock(ClockTempo& t, int resolution, double seconds) {
	const int n = int(seconds / kDt + 0.5);
	for (int i = 0; i < n; i++)
		t.process(true, i == 0, resolution, kDt);
}
static float knob(const ClockTempo& t, float now = 33.f, float octaves = 0.f) {
	return t.knob(now, octaves, 20.f, 240.f);
}
static bool near(float a, float b, float tol) {
	return std::fabs(a - b) <= tol;
}

int main() {
	static const int kPpqn[3] = {4, 8, 24};
	for (int r = 0; r < 3; r++) {
		for (double bpm : {40.0, 120.0, 174.0}) {
			ClockTempo t;
			assert(knob(t) == 33.f);
			for (int i = 0; i < 3 * kPpqn[r]; i++)
				clock(t, r, 60.0 / bpm / kPpqn[r]);
			assert(near(knob(t), float(bpm), 0.15f));
			// The CV's share is taken off, so knob and CV make the clock's tempo
			assert(near(knob(t, 33.f, 0.5f) * std::exp2(0.5f), float(bpm), 0.15f));
			// At rest the knob isn't moved again
			const float k = knob(t);
			assert(knob(t, k + 0.01f) == k + 0.01f);
			// The clock stops: the knob stays where it is
			for (int i = 0; i < 96000 * 2; i++)
				t.process(true, false, r, kDt);
			assert(knob(t, 77.f) == 77.f);
		}
	}
	{
		// Swing at each resolution reads steady, wherever the beat is cut
		for (int r = 0; r < 2; r++) {
			ClockTempo t;
			const int half = kPpqn[r] / 4;  // clocks per sixteenth
			for (int i = 0; i < 40; i++) {
				const bool second = i / half % 2;
				clock(t, r, 0.125 / half * (second ? 0.7 : 1.3));
				if (i >= kPpqn[r] + 1)
					assert(near(knob(t), 120.f, 0.2f));
			}
		}
	}
	{
		// Outside the knob's range: its limits
		ClockTempo fast, slow;
		for (int i = 0; i < 12; i++) {
			clock(fast, 0, 60.0 / 400.0 / 4);
			clock(slow, 0, 60.0 / 10.0 / 4);
		}
		assert(knob(fast) == 240.f);
		assert(knob(slow) == 20.f);
	}
	{
		// Unpatched: no reading; a new resolution starts over
		ClockTempo t;
		for (int i = 0; i < 8; i++)
			clock(t, 0, 0.125);
		ClockTempo u = t;
		t.process(false, false, 0, kDt);
		assert(knob(t) == 33.f);
		u.process(true, false, 1, kDt);
		assert(knob(u) == 33.f);
	}
	std::printf("test_clock_tempo: all passed\n");
	return 0;
}
