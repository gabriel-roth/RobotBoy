// Mockingbird: the tempo read from CLOCK in's pulses
#include "shapes/TriggerTempo.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace shapes;

static const double kDt = 1.0 / 48000.0;

// Pulses of 1 ms every `interval` seconds, for `seconds`
static void pulses(TriggerTempo& t, double interval, double seconds, double& clock) {
	double end = clock + seconds;
	double phase = 0.0;
	for (; clock < end; clock += kDt) {
		t.process(phase < 0.001, kDt);
		phase += kDt;
		if (phase >= interval)
			phase -= interval;
	}
}

static void silence(TriggerTempo& t, double seconds) {
	for (double s = 0.0; s < seconds; s += kDt)
		t.process(false, kDt);
}

static bool near(double a, double b, double tol) {
	return std::fabs(a - b) <= tol;
}

int main() {
	double clock = 0.0;
	{
		// Nothing until two edges
		TriggerTempo t;
		assert(t.bpm(16) == 0.0);
		t.process(true, kDt);
		silence(t, 0.05);
		assert(t.bpm(16) == 0.0);
	}
	{
		// 16th notes at 120 BPM: 0.125 s apart; 16 steps to the bar reads 120
		TriggerTempo t;
		pulses(t, 0.125, 2.0, clock);
		assert(near(t.bpm(16), 120.0, 0.1));
		// The same pulses at 8 steps to the bar are 8ths, so twice the tempo
		assert(near(t.bpm(8), 240.0, 0.2));
	}
	{
		// Swung pulses (0.15 / 0.10 s) read the mean, steadily
		TriggerTempo t;
		for (int i = 0; i < 12; i++) {
			t.process(true, kDt);
			for (double s = kDt; s < (i % 2 ? 0.10 : 0.15); s += kDt)
				t.process(false, kDt);
		}
		assert(near(t.bpm(16), 120.0, 0.5));
	}
	{
		// Stopped triggers: gone once twice the interval passes with no edge
		TriggerTempo t;
		pulses(t, 0.125, 1.0, clock);
		// The last edge was 0.125 s before the end of the pulses
		silence(t, 0.1);
		assert(t.bpm(16) > 0.0);
		silence(t, 0.05);
		assert(t.bpm(16) == 0.0);
		// A pulse after a long gap starts over: one edge is no tempo yet
		t.process(true, kDt);
		t.process(false, kDt);
		assert(t.bpm(16) == 0.0);
	}
	{
		// Bounce within 1 ms doesn't count as a step
		TriggerTempo t;
		for (int i = 0; i < 6; i++) {
			t.process(true, kDt);
			t.process(false, kDt);
			t.process(true, kDt);  // bounce
			for (double s = 3 * kDt; s < 0.125; s += kDt)
				t.process(false, kDt);
		}
		assert(near(t.bpm(16), 120.0, 0.5));
	}
	{
		// A tempo change settles within four steps
		TriggerTempo t;
		pulses(t, 0.125, 1.0, clock);
		pulses(t, 0.25, 1.1, clock);
		assert(near(t.bpm(16), 60.0, 0.5));
	}
	std::printf("test_trigger_tempo: all passed\n");
	return 0;
}
