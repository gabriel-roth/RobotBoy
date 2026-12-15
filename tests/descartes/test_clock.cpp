// Descartes transport (Transport.hpp): the internal clock, swing on both
// clocks, RUN and the BAR output.
#include "descartes/Transport.hpp"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace descartes;

static int failures = 0;

static void check(bool ok, const char* what, int a = 0, int b = 0) {
	if (!ok) {
		if (failures < 20)
			std::printf("  FAIL %s [%d][%d]\n", what, a, b);
		failures++;
	}
}

// Euclidean, every loop one step long: K, S and H fire on every sixteenth.
static Settings everySixteenth() {
	Settings s;
	s.euclidean = true;
	s.x = s.y = s.chaos = 0;
	s.fill[0] = s.fill[1] = s.fill[2] = 255;
	return s;
}

struct Rig {
	Transport t;
	TransportIn in;
	Settings s = everySixteenth();
	int now = 0;
	bool kick = false, bar = false;
	std::vector<int> hits, falls, bars;

	Rig() {
		t.setSampleRate(48000.f);
		in.clockPatched = false;
	}
	void step() {
		TransportOut o = t.process(in, [this]() -> const Settings& { return s; });
		if ((o.triggers & 1) && !kick)
			hits.push_back(now);
		if (!(o.triggers & 1) && kick)
			falls.push_back(now);
		if (o.bar && !bar)
			bars.push_back(now);
		kick = o.triggers & 1;
		bar = o.bar;
		in.clockRise = in.clockFall = in.resetRise = false;
		now++;
	}
	void run(int samples) {
		for (int i = 0; i < samples; i++)
			step();
	}
	// An external clock, half high
	void clocks(int n, int period) {
		for (int c = 0; c < n; c++)
			for (int i = 0; i < period; i++) {
				in.clockRise = i == 0;
				in.clockFall = i == period / 2;
				step();
			}
	}
};

static bool near(int a, int b, int tolerance = 1) { return std::abs(a - b) <= tolerance; }

// 120 BPM: a sixteenth is 6000 samples at 48 kHz, a bar 96000.
static void internal_tempo() {
	Rig r;
	r.run(96000 * 2 + 10);
	check(r.hits.size() == 33, "internal: sixteenths in two bars", r.hits.size());
	for (size_t i = 0; i < r.hits.size(); i++)
		check(near(r.hits[i], 6000 * i), "internal: evenly spaced", i, r.hits[i]);
	check(r.bars.size() == 3 && near(r.bars[1], 96000) && near(r.bars[2], 192000), "internal: BAR once a bar",
	      r.bars.size());
	Rig d;
	d.in.bpm = 240.f;
	d.run(96000);
	check(d.hits.size() == 32, "internal: 240 BPM is twice as fast", d.hits.size());
}

// Full swing: the pair of sixteenths keeps its length, the second lands at
// (1 + 42/128) / 2 of it, on either clock and at every resolution.
static void swing_places_offbeats() {
	const int offbeat = int(6000 * (1 + 42.0 / 128.0) + 0.5);
	Rig r;
	r.in.swing = 1.f;
	r.run(96000);
	check(r.hits.size() == 16, "swing: internal, all sixteenths", r.hits.size());
	for (size_t i = 0; i < r.hits.size(); i++)
		check(near(r.hits[i], (i / 2) * 12000 + (i & 1 ? offbeat : 0)), "swing: internal", i, r.hits[i]);

	const int periods[3] = {6000, 3000, 1000};
	for (int res = 0; res < 3; res++) {
		Rig e;
		e.in.clockPatched = true;
		e.t.setResolution(res);
		e.in.swing = 1.f;
		e.clocks(96000 * 2 / periods[res], periods[res]);
		check(e.hits.size() == 32, "swing: external, all sixteenths", res, e.hits.size());
		// From the second pair, once the period is known
		for (size_t i = 2; i < e.hits.size(); i++)
			check(near(e.hits[i], (i / 2) * 12000 + (i & 1 ? offbeat : 0), 2), "swing: external", res, i);
	}
}

// Swing 0 plays each external clock on its own sample.
static void no_swing_is_immediate() {
	Rig r;
	r.in.clockPatched = true;
	r.clocks(40, 777);
	check(r.hits.size() == 40, "no swing: one hit a clock", r.hits.size());
	for (size_t i = 0; i < r.hits.size(); i++)
		check(r.hits[i] == int(i) * 777, "no swing: same sample", i, r.hits[i]);
}

// A swung gate is as long as the clock's, and always falls.
static void swung_gates() {
	Rig r;
	r.in.clockPatched = true;
	r.t.setGateMode(true);
	r.in.swing = 1.f;
	r.clocks(32, 6000);
	r.run(6000);
	check(r.hits.size() == 32 && r.falls.size() == 32, "swung gates: all rise and fall", r.hits.size(), r.falls.size());
	for (size_t i = 2; i < r.falls.size(); i++)
		check(near(r.falls[i] - r.hits[i], 3000, 2), "swung gates: the clock's width", i, r.falls[i] - r.hits[i]);
	// Reset while a gate's delayed fall is waiting: it doesn't stay up
	Rig q;
	q.in.clockPatched = true;
	q.t.setGateMode(true);
	q.in.swing = 1.f;
	q.clocks(5, 6000);
	q.in.clockRise = true;
	q.run(3000);
	q.in.clockFall = true;
	q.run(10);
	check(q.kick, "swung gates: precondition, the fall is waiting");
	q.in.resetRise = true;
	q.run(2);
	check(!q.kick, "swung gates: reset drops the gate");
	// Internal: half a step (1.5 ticks of 1000 samples)
	Rig g;
	g.t.setGateMode(true);
	g.run(48000);
	check(g.falls.size() == g.hits.size(), "internal gates fall", g.hits.size(), g.falls.size());
	for (size_t i = 0; i < g.falls.size(); i++)
		check(near(g.falls[i] - g.hits[i], 1500, 2), "internal gates: half a step", i, g.falls[i] - g.hits[i]);
}

// No step is lost or doubled when the tempo and swing jump around.
static void swing_survives_tempo_changes() {
	for (int res = 0; res < 3; res++) {
		Rig r;
		r.in.clockPatched = true;
		r.t.setResolution(res);
		const int periods[6] = {6000, 300, 4000, 50, 12000, 700};
		const float swings[4] = {1.f, 0.f, 0.6f, 1.f};
		const int perSixteenth = 6 / ticksPerClock(res);
		for (int k = 0; k < 60; k++) {
			r.in.swing = swings[k % 4];
			r.clocks(perSixteenth, periods[k % 6]);
		}
		r.run(40000);
		check(r.t.engine().ticks() == (60 * 6) % 96, "tempo changes: every clock counted", res, r.t.engine().ticks());
	}
	// After a long pause the next offbeats aren't held back by it
	Rig p;
	p.in.clockPatched = true;
	p.in.swing = 1.f;
	p.clocks(17, 6000);
	p.run(480000);
	const int from = p.now;
	p.clocks(1, 6000);
	check(p.hits.back() < from + 6000, "pause: offbeat on time", p.hits.back() - from);
}

static void run_stops_and_continues() {
	Rig r;
	r.run(6000 * 3 + 100);
	const int at = r.t.engine().ticks();
	const size_t hits = r.hits.size();
	r.in.run = false;
	r.run(50000);
	check(r.hits.size() == hits && r.t.engine().ticks() == at, "run: stopped, internal", r.hits.size(), hits);
	r.in.run = true;
	r.run(6000);
	check(r.hits.size() == hits + 1, "run: continues", r.hits.size(), hits);
	// Reset while stopped: silent, then step 0 on starting
	r.in.run = false;
	r.run(10);
	r.in.resetRise = true;
	const size_t bars = r.bars.size();
	r.run(1000);
	check(r.bars.size() == bars, "run: reset while stopped is silent");
	r.in.run = true;
	const int start = r.now;
	r.run(10);
	check(r.bars.size() == bars + 1 && r.bars.back() == start, "run: starts on step 0", r.bars.size());

	// External: clocks while stopped don't count, gates fall
	Rig e;
	e.in.clockPatched = true;
	e.t.setGateMode(true);
	e.clocks(3, 1000);
	e.in.clockRise = true;
	e.step();
	e.in.run = false;
	e.step();
	check(!e.kick, "run: gates fall on stopping");
	const int pos = e.t.engine().ticks();
	e.clocks(5, 1000);
	check(e.t.engine().ticks() == pos, "run: stopped, external", e.t.engine().ticks(), pos);

	// Stopped while an offbeat waits for its swing: it plays on starting
	Rig w;
	w.in.clockPatched = true;
	w.in.swing = 1.f;
	w.clocks(5, 6000);
	w.in.clockRise = true;
	w.run(10);
	const size_t n = w.hits.size();
	check(w.t.engine().ticks() == 30, "run: the offbeat is waiting", w.t.engine().ticks());
	w.in.run = false;
	w.run(6000);
	check(w.hits.size() == n, "run: a waiting step doesn't play once stopped");
	w.in.run = true;
	w.clocks(1, 6000);
	check(w.hits.size() == n + 1 && w.t.engine().ticks() == 36, "run: it plays next", w.t.engine().ticks());
}

// Internal reset plays step 0 on the same sample.
static void internal_reset_restarts() {
	Rig r;
	r.run(20000);
	r.in.resetRise = true;
	const int at = r.now;
	r.run(6001);
	check(r.bars.size() == 2 && r.bars[1] == at, "internal reset: at once", r.bars.size());
	check(near(r.hits.back(), at + 6000), "internal reset: the clock restarts too", r.hits.back() - at);
}

// Patching a clock while the internal one is between steps: every later
// clock still plays (a leftover pulse would leave 4 PPQN silent for good).
static void patching_a_clock_realigns() {
	Rig r;
	r.run(7500);
	check(r.t.engine().ticks() % 3 != 0, "patching: precondition, between steps");
	r.in.clockPatched = true;
	const size_t n = r.hits.size();
	r.clocks(8, 6000);
	check(r.hits.size() == n + 8, "patching: every clock plays", r.hits.size() - n);
	// Unpatching carries on from the same place
	const int at = r.t.engine().ticks();
	r.in.clockPatched = false;
	r.step();
	check(r.t.engine().ticks() == at + 1, "unpatching: carries on", r.t.engine().ticks(), at);
}

int main() {
	internal_tempo();
	swing_places_offbeats();
	no_swing_is_immediate();
	swung_gates();
	swing_survives_tempo_changes();
	run_stops_and_continues();
	internal_reset_restarts();
	patching_a_clock_realigns();
	if (failures) {
		std::printf("test_clock: %d failures\n", failures);
		return 1;
	}
	std::printf("test_clock: all passed\n");
	return 0;
}
