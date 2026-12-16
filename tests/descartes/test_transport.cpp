// Descartes transport (src/descartes/Transport.hpp): clock, reset, resolution
// and output-mode handling around the engine, Rack-free. Pins plan Review
// Focus 1 (reset and clock), 2 (resolution/mode switches mid-pattern) and 4
// (gate mode with a clock that never falls).
#include "descartes/Transport.hpp"
#include <cstdio>
#include <random>

using namespace descartes;

static int failures = 0;

static void check(bool ok, const char* what, int a = 0, int b = 0) {
	if (!ok) {
		if (failures < 20)
			std::printf("  FAIL %s [%d][%d]\n", what, a, b);
		failures++;
	}
}

static const float kSampleRate = 48000.f;
static const int kPulseSamples = 48;  // 1 ms at 48 kHz

// Everything fires on step 0 with all fills up.
static Settings busy() {
	Settings s;
	s.x = 0;
	s.y = 0;
	s.fill[0] = s.fill[1] = s.fill[2] = 255;
	return s;
}

static Settings silent() {
	Settings s;
	s.fill[0] = s.fill[1] = s.fill[2] = 0;
	return s;
}

static TransportOut idle(Transport& t, const Settings& s, int samples) {
	TransportOut o = {0, 0};
	for (int i = 0; i < samples; i++)
		o = t.process(false, false, false, s);
	return o;
}

// One clock pulse: rising edge, `high` samples high, falling edge, `low`
// samples low. Returns the output on the rising-edge sample.
static TransportOut clockPulse(Transport& t, const Settings& s, int high = 100, int low = 100) {
	TransportOut o = t.process(true, false, false, s);
	idle(t, s, high - 1);
	t.process(false, true, false, s);
	idle(t, s, low - 1);
	return o;
}

static Transport makeTransport() {
	Transport t;
	t.setSampleRate(kSampleRate);
	return t;
}

// Review Focus 1: Reset with no clock running plays nothing; the next clock
// plays step 0, once.
static void reset_then_clock_plays_step0_without_extra_trigger() {
	const Settings s = busy();
	Transport fresh = makeTransport();
	TransportOut step0 = fresh.process(true, false, false, s);
	check(step0.triggers != 0, "reset_then_clock: precondition, step 0 fires");

	Transport t = makeTransport();
	for (int i = 0; i < 5; i++)
		clockPulse(t, s);
	check(t.engine().step() != 0, "reset_then_clock: precondition, mid-pattern");

	// Reset alone: no output on that sample or after it.
	TransportOut r = t.process(false, false, true, s);
	check(r.triggers == 0 && r.accents == 0, "reset_then_clock: reset sample silent", r.triggers, r.accents);
	bool any = false;
	for (int i = 0; i < 1000; i++) {
		TransportOut o = t.process(false, false, false, s);
		any |= o.triggers || o.accents;
	}
	check(!any, "reset_then_clock: no trigger while waiting for a clock");
	check(t.engine().step() == 0, "reset_then_clock: step 0 after reset", t.engine().step());

	// The next clock plays step 0 (Chaos 0: the pattern is deterministic).
	TransportOut o = t.process(true, false, false, s);
	check(o.triggers == step0.triggers, "reset_then_clock: step 0 triggers", o.triggers, step0.triggers);
	check(o.accents == step0.accents, "reset_then_clock: step 0 accents", o.accents, step0.accents);
	// 4 PPQN: two steps a clock, the second halfway to the next.
	check(t.engine().step() == 1, "reset_then_clock: advanced once", t.engine().step());
}

// Review Focus 1: a clock edge on the same sample as Reset (or while Reset is
// high) plays step 0: reset is processed first.
static void clock_and_reset_same_sample() {
	const Settings s = busy();
	Transport fresh = makeTransport();
	TransportOut step0 = fresh.process(true, false, false, s);

	for (int res = 0; res < 3; res++) {
		Transport t = makeTransport();
		t.setResolution(res);
		for (int i = 0; i < 7; i++)
			clockPulse(t, s);
		TransportOut o = t.process(true, false, true, s);
		check(o.triggers == step0.triggers, "clock_and_reset_same_sample: step 0 triggers", res, o.triggers);
		check(o.accents == step0.accents, "clock_and_reset_same_sample: step 0 accents", res, o.accents);
		int expectStep = res == 2 ? 0 : 1;
		check(t.engine().step() == expectStep, "clock_and_reset_same_sample: one tick after reset", res,
		      t.engine().step());
	}
}

// Gate mode: outputs high from the evaluating rising edge until the clock's
// falling edge, however long that is; trigger mode: 1 ms pulses.
static void gate_mode_high_until_fall() {
	const Settings s = busy();
	Transport t = makeTransport();
	t.setGateMode(true);
	TransportOut o = t.process(true, false, false, s);
	check(o.triggers != 0, "gate_mode_high_until_fall: high on rise");
	for (int i = 0; i < 5000; i++) {
		TransportOut h = t.process(false, false, false, s);
		if (h.triggers != o.triggers || h.accents != o.accents) {
			check(false, "gate_mode_high_until_fall: held while clock high", i);
			break;
		}
	}
	TransportOut f = t.process(false, true, false, s);
	check(f.triggers == 0 && f.accents == 0, "gate_mode_high_until_fall: low on fall", f.triggers, f.accents);

	// Trigger mode: exactly kPulseSamples samples high, clock still high.
	Transport tr = makeTransport();
	TransportOut p = tr.process(true, false, false, s);
	int high = p.triggers ? 1 : 0;
	for (int i = 0; i < 1000; i++)
		if (tr.process(false, false, false, s).triggers)
			high++;
	check(high == kPulseSamples, "gate_mode_high_until_fall: trigger is 1 ms", high, kPulseSamples);
}

// Review Focus 4: a clock that goes high and never falls. The next rising
// edge clears the gates before re-evaluating, so a step with nothing to play
// leaves everything low.
static void gate_mode_stuck_high_clock_clears_on_next_rise() {
	Transport t = makeTransport();
	t.setGateMode(true);
	TransportOut o = t.process(true, false, false, busy());
	check(o.triggers != 0, "gate_mode_stuck_high: precondition, gates high");
	idle(t, busy(), 1000);
	TransportOut n = t.process(true, false, false, silent());
	check(n.triggers == 0 && n.accents == 0, "gate_mode_stuck_high: cleared by next rise", n.triggers, n.accents);
	TransportOut later = idle(t, silent(), 1000);
	check(later.triggers == 0 && later.accents == 0, "gate_mode_stuck_high: stays low");

	// 24 PPQN: a rise that doesn't evaluate a step still clears.
	Transport u = makeTransport();
	u.setResolution(2);
	u.setGateMode(true);
	check(u.process(true, false, false, busy()).triggers != 0, "gate_mode_stuck_high: 24 PPQN precondition");
	TransportOut m = u.process(true, false, false, busy());  // pulse 1: not evaluated
	check(m.triggers == 0 && m.accents == 0, "gate_mode_stuck_high: unevaluated rise clears", m.triggers);

	// Switching trigger -> gate -> trigger mid-gate: nothing stays high.
	Transport v = makeTransport();
	v.setGateMode(true);
	v.process(true, false, false, busy());
	v.setGateMode(false);
	TransportOut w = idle(v, busy(), kPulseSamples + 1);
	check(w.triggers == 0 && w.accents == 0, "gate_mode_stuck_high: gate -> trigger falls within 1 ms", w.triggers);
}

// Review Focus 2: changing resolution resets the pulse counter and step, so
// the next clock evaluates step 0.
static void resolution_change_resets_pulse() {
	const Settings s = busy();
	Transport fresh = makeTransport();
	TransportOut step0 = fresh.process(true, false, false, s);

	Transport t = makeTransport();
	t.setResolution(2);  // 24 PPQN: 1 tick per clock, 3 clocks per step
	for (int i = 0; i < 4; i++)
		clockPulse(t, s);
	check(t.engine().step() == 1, "resolution_change: precondition step", t.engine().step());
	// Pulse counter is 1 here: the next 24 PPQN clock would not evaluate.
	t.setResolution(1);
	check(t.resolution() == 1, "resolution_change: stored");
	check(t.engine().step() == 0, "resolution_change: step reset", t.engine().step());
	TransportOut o = t.process(true, false, false, s);
	check(o.triggers == step0.triggers, "resolution_change: next clock plays step 0", o.triggers, step0.triggers);
	check(t.engine().step() == 1, "resolution_change: 8 PPQN advances one step", t.engine().step());

	// Setting the same resolution again is not a change: no reset.
	t.setResolution(1);
	check(t.engine().step() == 1, "resolution_change: same value doesn't reset", t.engine().step());

	// Out-of-range values clamp.
	t.setResolution(7);
	check(t.resolution() == 2, "resolution_change: clamps high", t.resolution());
	t.setResolution(-3);
	check(t.resolution() == 0, "resolution_change: clamps low", t.resolution());

	// Resolution change mid-gate: the gate still falls with the clock.
	Transport g = makeTransport();
	g.setGateMode(true);
	g.process(true, false, false, s);
	g.setResolution(2);
	TransportOut f = g.process(false, true, false, s);
	check(f.triggers == 0 && f.accents == 0, "resolution_change: no stuck gate", f.triggers);
}

// Review Focus 2: Mode switched at random points (and the lengths with it)
// never leaves the step out of range or percussion on at Ratio 0, and
// gates still fall.
static void mode_switch_mid_pattern_in_range() {
	std::mt19937 rng(3);
	std::uniform_int_distribution<int> byte(0, 255);
	for (int gate = 0; gate < 2; gate++) {
		for (int res = 0; res < 3; res++) {
			Transport t = makeTransport();
			t.setGateMode(gate);
			t.setResolution(res);
			Settings s;
			for (int c = 0; c < 3000; c++) {
				if (byte(rng) < 40) {
					s.euclidean = !s.euclidean;
					s.x = byte(rng);
					s.y = byte(rng);
					s.chaos = byte(rng);
					for (int i = 0; i < 3; i++)
						s.fill[i] = byte(rng);
					s.ratio = byte(rng);
				}
				TransportOut o = t.process(true, false, false, s);
				check(t.engine().step() < 32, "mode_switch: step in range", c, t.engine().step());
				check(!(o.triggers & 0x80) && !(o.accents & 0xF8), "mode_switch: output bits in range", c);
				if (s.ratio == 0)
					check(!(o.triggers & 0x78), "mode_switch: no percussion at Ratio 0", c);
				idle(t, s, 3);
				TransportOut f = t.process(false, true, false, s);
				// At 4 PPQN the 32nd between clocks has a gate of its own
				if (gate && res == 0)
					f = idle(t, s, 20);
				if (gate)
					check(f.triggers == 0 && f.accents == 0, "mode_switch: gate falls", c);
				idle(t, s, 3);
			}
		}
	}
}

int main() {
	reset_then_clock_plays_step0_without_extra_trigger();
	clock_and_reset_same_sample();
	gate_mode_high_until_fall();
	gate_mode_stuck_high_clock_clears_on_next_rise();
	resolution_change_resets_pulse();
	mode_switch_mid_pattern_in_range();
	if (failures) {
		std::printf("test_transport: %d failures\n", failures);
		return 1;
	}
	std::printf("test_transport: all passed\n");
	return 0;
}
