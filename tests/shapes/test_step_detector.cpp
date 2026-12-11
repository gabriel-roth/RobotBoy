// Mockingbird live detector: trigger capture, change detection, slews, unstepped input
#include "shapes/StepDetector.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <type_traits>

using namespace shapes;

constexpr double kSr = 48000.0;

static bool near(double a, double b, double eps) {
	return std::fabs(a - b) < eps;
}

// Runs a no-cable recording of the given length; f gives the input at time t
static void runChange(StepDetector& d, EventLog& log, double seconds, const std::function<float(double)>& f,
                      const std::function<bool(long)>& tick = nullptr) {
	d.start(log, f(0.0), false);
	long total = (long)(seconds * kSr);
	for (long i = 1; i < total; i++) {
		double t = i / kSr;
		d.process(log, t, f(t), false, false, tick ? tick(i) : false);
	}
	d.stop(log);
}

static float staircase(double t) {
	return t < 0.1 ? 0.f : (t < 0.2 ? 1.f : 0.5f);
}

static void podCopy() {
	static_assert(std::is_trivially_copyable_v<EventLog>);
	StepSchmitt s;
	assert(!s.process(0.5f));
	assert(s.process(1.5f));
	assert(s.process(0.5f));  // hysteresis: still high
	assert(!s.process(0.05f));
}

static void triggerPerEdge() {
	StepDetector d;
	EventLog log;
	d.start(log, 0.f, true);
	StepSchmitt sch;
	double edges[8];
	for (int k = 0; k < 8; k++)
		edges[k] = 0.01 + 0.1 * k;
	for (long i = 0; i < (long)(0.9 * kSr); i++) {
		double t = i / kSr;
		bool gate = false;
		for (double e : edges)
			if (t >= e && t < e + 0.02)
				gate = true;
		bool high = sch.process(gate ? 5.f : 0.f);
		d.process(log, t, 0.25f, true, high, false);
	}
	d.stop(log);
	assert(log.count == 8);
	for (int k = 0; k < 8; k++) {
		assert(near(log.times[k], edges[k], 1.0 / kSr + 1e-9));
		assert(near(log.values[k], 0.25, 1e-6));
	}
}

static void triggerWaitsForSettle() {
	StepDetector d;
	EventLog log;
	d.start(log, 0.f, true);
	for (long i = 0; i < (long)(0.05 * kSr); i++) {
		double t = i / kSr;
		float in = t < 0.011 ? 0.f : 2.f;  // changes 1 ms after the edge at 10 ms
		d.process(log, t, in, true, t >= 0.010 && t < 0.02, false);
	}
	assert(log.count == 1);
	assert(near(log.times[0], 0.010, 1.0 / kSr + 1e-9));
	assert(near(log.values[0], 2.0, 1e-6));
}

static void triggerCaptureCapsAt5ms() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	EventLog log;
	d.start(log, 0.f, true);
	// Input keeps ramping, so it never settles: value is taken at 5 ms
	for (long i = 0; i < (long)(0.03 * kSr); i++) {
		double t = i / kSr;
		d.process(log, t, (float)(t * 100.0), true, t >= 0.010 && t < 0.02, false);
	}
	assert(log.count == 1);
	assert(near(log.values[0], 1.5, 0.02));
}

static void triggerFinalizedByNextEdgeAndStop() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	EventLog log;
	d.start(log, 0.f, true);
	d.process(log, 0.000, 0.f, true, false, false);
	d.process(log, 0.001, 1.f, true, true, false);  // edge, value pending
	d.process(log, 0.0012, 1.2f, true, false, false);
	d.process(log, 0.0014, 3.f, true, true, false);  // next edge finalizes the first with 3
	assert(log.count == 2 && near(log.values[0], 3.0, 1e-6));
	d.process(log, 0.0016, 4.f, true, true, false);
	d.stop(log);  // second takes the latest input
	assert(near(log.values[1], 4.0, 1e-6));
}

static void triggerModeStartsEmpty() {
	StepDetector d;
	EventLog log;
	log.count = 5;
	d.start(log, 1.f, true);
	assert(log.count == 0);
	d.start(log, 1.f, false);
	assert(log.count == 1 && log.values[0] == 1.f && log.times[0] == 0.0);
}

static void changeDetectsSteps() {
	StepDetector d;
	EventLog log;
	runChange(d, log, 0.3, staircase);
	assert(log.count == 3);
	assert(near(log.times[0], 0.0, 1e-9) && near(log.times[1], 0.1, 1.0 / kSr + 1e-9) && near(log.times[2], 0.2, 1.0 / kSr + 1e-9));
	assert(near(log.values[0], 0.0, 1e-4) && near(log.values[1], 1.0, 1e-4) && near(log.values[2], 0.5, 1e-4));
}

static void slewedStepOneEvent() {
	StepDetector d;
	d.slew = SlewTolerance::Medium;
	EventLog log;
	auto f = [](double t) -> float {
		auto ramp = [&](double t0, float a, float b) { return t < t0 ? a : (t > t0 + 0.005 ? b : (float)(a + (b - a) * (t - t0) / 0.005)); };
		if (t < 0.2)
			return ramp(0.1, 0.f, 1.f);
		return ramp(0.2, 1.f, 0.5f);
	};
	runChange(d, log, 0.3, f);
	assert(log.count == 3);
	assert(near(log.times[1], 0.1, 0.001) && near(log.times[2], 0.2, 0.001));
	assert(near(log.values[1], 1.0, 0.003) && near(log.values[2], 0.5, 0.003));
}

static void creepingValueIsMean() {
	StepDetector d;
	EventLog log;
	// Step to 1 V, then drift 0 -> 2 mV over 100 ms
	runChange(d, log, 0.3, [](double t) -> float { return t < 0.1 ? 0.f : (float)(1.0 + 0.002 * (t - 0.1) / 0.2); });
	assert(log.count == 2);
	assert(near(log.values[1], 1.001, 0.0003));
}

static void lfoIgnored() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	d.unstepped = Unstepped::Ignore;
	EventLog log;
	runChange(d, log, 2.0, [](double t) -> float { return (float)(5.0 * std::sin(2.0 * M_PI * t)); },
	          [](long i) { return i % 6000 == 0; });
	assert(log.count == 1);
}

static void lfoSampledOnClock() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	EventLog log;
	runChange(d, log, 1.0 + 0.001, [](double t) -> float { return (float)(5.0 * std::sin(2.0 * M_PI * t)); },
	          [](long i) { return i % 6000 == 0; });
	assert(log.count >= 8 && log.count <= 10);
	for (int k = 1; k < log.count; k++) {
		assert(near(std::fmod(log.times[k], 0.125), 0.0, 1e-6) || near(std::fmod(log.times[k], 0.125), 0.125, 1e-6));
		assert(log.times[k] >= log.times[k - 1]);
	}
}

static void settledInputNotSampledOnClock() {
	StepDetector d;
	EventLog log;
	runChange(d, log, 1.0, [](double) -> float { return 1.f; }, [](long i) { return i % 6000 == 0; });
	assert(log.count == 1);
}

static void slewedStepsNotSampledOnClock() {
	// Steps every 115.4 ms with an exponential slew (tau 4 ms, about 20 ms to settle) under Long, with
	// ticks every 125 ms out of phase with the source: each step is one event at its move start
	const float levels[4] = {0.f, 1.f, 0.5f, 1.5f};
	const double period = 0.1154, first = 0.05;
	auto f = [&](double t) -> float {
		if (t < first)
			return levels[0];
		int k = (int)((t - first) / period) + 1;
		double tk = first + (k - 1) * period;
		float from = levels[(k - 1) % 4], to = levels[k % 4];
		return (float)(to + (from - to) * std::exp(-(t - tk) / 0.004));
	};
	for (int noSlew = 0; noSlew < 2; noSlew++) {
		StepDetector d;
		d.slew = SlewTolerance::Long;
		EventLog log;
		auto g = [&](double t) -> float {
			if (!noSlew)
				return f(t);
			return t < first ? levels[0] : levels[((int)((t - first) / period) + 1) % 4];
		};
		runChange(d, log, 1.0, g, [](long i) { return (i + 1234) % 6000 == 0; });
		// The last step, 27 ms before the end, has not settled yet
		int steps = (int)((1.0 - 0.08 - first) / period) + 1;
		assert(log.count == steps + 1);
		for (int k = 1; k < log.count; k++) {
			assert(near(log.times[k], first + (k - 1) * period, 0.0005));
			assert(near(log.values[k], levels[k % 4], 0.003));
		}
	}
}

static void rampSampledThenSettles() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	EventLog log;
	// Ramp 0 -> 1 V from 10 to 310 ms: no tick at 125 ms (moving for less than a clock step), a sample
	// at 250 ms, then the settled 1 V gets its own event where the stretch began
	runChange(d, log, 0.5, [](double t) -> float { return (float)std::clamp((t - 0.01) / 0.3, 0.0, 1.0); },
	          [](long i) { return i % 6000 == 0; });
	assert(log.count == 3);
	assert(near(log.times[1], 0.25, 1e-6) && near(log.values[1], 0.8, 0.01));
	assert(near(log.times[2], 0.31, 0.001) && near(log.values[2], 1.0, 1e-4));

	// Ramp ending at 240 ms: the stretch already holds at the 250 ms sample, which takes the settled value
	runChange(d, log, 0.5, [](double t) -> float { return (float)std::clamp((t - 0.01) / 0.23, 0.0, 1.0); },
	          [](long i) { return i % 6000 == 0; });
	assert(log.count == 2);
	assert(near(log.times[1], 0.25, 1e-6) && near(log.values[1], 1.0, 1e-4));
}

static void stopsWhenFull() {
	StepDetector d;
	EventLog log;
	d.start(log, 0.f, false);
	assert(!d.full());
	long i = 1;
	while (!d.full() && i < 48000L * 1000) {
		double t = i / kSr;
		// Alternating 0 / 1 V, 20 ms each
		float v = ((long)(t / 0.02) % 2) ? 1.f : 0.f;
		d.process(log, t, v, false, false, false);
		i++;
	}
	assert(d.full() && log.count == kMaxEvents);
	d.process(log, i / kSr, 5.f, false, false, false);
	d.process(log, (i + 1000) / kSr, 5.f, false, false, false);
	assert(log.count == kMaxEvents);
}

static void fillsDuringMoveStaysInBounds() {
	StepDetector d;
	d.slew = SlewTolerance::Long;
	EventLog log;
	d.start(log, 0.f, false);
	// A ramp that never settles, with a clock tick every 10 ms, fills the log mid-move
	long i = 1;
	for (; i < 48000L * 30 && !d.full(); i++) {
		double t = i / kSr;
		d.process(log, t, (float)(5.0 * std::sin(2.0 * M_PI * 3.0 * t)), false, false, i % 480 == 0);
	}
	assert(d.full());
	// Then the input settles at a new value while the log is full
	for (long k = 0; k < 48000; k++, i++)
		d.process(log, i / kSr, 7.f, false, false, i % 480 == 0);
	assert(log.count == kMaxEvents);
}

static void nanAndRange() {
	StepDetector d;
	EventLog log;
	d.start(log, std::numeric_limits<float>::quiet_NaN(), false);
	assert(log.values[0] == 0.f);
	d.process(log, 0.1, 50.f, false, false, false);
	for (int k = 1; k < 200; k++)
		d.process(log, 0.1 + k / kSr, 50.f, false, false, false);
	assert(log.count == 2 && log.values[1] == 10.f);
}

static void thresholdIgnoresSmallJumps() {
	StepDetector d;
	d.threshold = 1.f / 12.f;
	EventLog log;
	runChange(d, log, 0.3, [](double t) { return t < 0.1 ? 0.f : (t < 0.15 ? 0.05f : (t < 0.2 ? 0.2f : 0.2f)); });
	assert(log.count == 2);
	assert(near(log.values[0], 0.0, 1e-3));
	assert(near(log.values[1], 0.2, 1e-3));
}

static void thresholdDefaultUnchanged() {
	StepDetector d;
	EventLog log;
	runChange(d, log, 0.3, [](double t) { return t < 0.1 ? 0.f : (t < 0.15 ? 0.05f : 0.2f); });
	assert(log.count == 3);
}

static void thresholdSettlesWithNoise() {
	auto noisy = [](double t) {
		long i = (long) (t * kSr);
		return (t < 0.1 ? 0.f : 0.5f) + ((i & 1) ? 0.01f : -0.01f);
	};
	StepDetector d;
	d.threshold = 1.f / 12.f;
	EventLog log;
	runChange(d, log, 0.4, noisy, nullptr);
	assert(log.count == 2);
	assert(near(log.values[1], 0.5, 0.005));
	// Default threshold: +-10 mV noise never settles within +-3 mV
	StepDetector d2;
	d2.unstepped = Unstepped::Ignore;
	EventLog log2;
	runChange(d2, log2, 0.4, noisy);
	assert(log2.count == 1);
}

static void bipolarTrigger() {
	BipolarTrigger b;
	assert(b.process(0.f) == 0);
	assert(b.process(5.f) == 1);   // rising past +1 V: next
	assert(b.process(5.f) == 0);   // held: once per edge
	assert(b.process(0.5f) == 0);  // hysteresis: still high
	assert(b.process(0.f) == 0);
	assert(b.process(5.f) == 1);
	assert(b.process(-5.f) == -1); // straight from + to -: previous
	assert(b.process(-5.f) == 0);
	assert(b.process(-0.5f) == 0);
	assert(b.process(0.f) == 0);
	assert(b.process(-1.5f) == -1);
	assert(b.process(0.9f) == 0);  // below the threshold either way
	assert(b.process(-0.9f) == 0);
}

int main() {
	podCopy();
	triggerPerEdge();
	triggerWaitsForSettle();
	triggerCaptureCapsAt5ms();
	triggerFinalizedByNextEdgeAndStop();
	triggerModeStartsEmpty();
	changeDetectsSteps();
	slewedStepOneEvent();
	creepingValueIsMean();
	lfoIgnored();
	lfoSampledOnClock();
	settledInputNotSampledOnClock();
	slewedStepsNotSampledOnClock();
	rampSampledThenSettles();
	stopsWhenFull();
	fillsDuringMoveStaysInBounds();
	nanAndRange();
	thresholdIgnoresSmallJumps();
	thresholdDefaultUnchanged();
	thresholdSettlesWithNoise();
	bipolarTrigger();
	puts("step detector: ok");
}
