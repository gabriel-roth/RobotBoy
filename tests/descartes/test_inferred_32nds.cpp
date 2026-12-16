// Descartes at 4 PPQN: the 32nds between clocks play halfway, so the pattern is
// the one an 8 PPQN clock plays.
#include "descartes/Transport.hpp"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace descartes;

static int failures = 0;
static void check(bool ok, const char* what, int a = 0, int b = 0, int c = 0) {
	if (!ok && failures++ < 25)
		std::printf("  FAIL %s [%d][%d][%d]\n", what, a, b, c);
}

struct Hit { int at, channel; };   // 0-6, 8-10 accents

struct Rig {
	Transport t;
	TransportIn in;
	Settings s;
	int now = 0, was = 0;
	std::vector<Hit> hits, falls;

	Rig(int resolution, bool gates) {
		t.setSampleRate(48000.f);
		t.setResolution(resolution);
		t.setGateMode(gates);
	}
	void step() {
		const TransportOut o = t.process(in, [this]() -> const Settings& { return s; });
		const int is = o.triggers | o.accents << 8;
		for (int c = 0; c < 11; c++) {
			if ((is & ~was) >> c & 1)
				hits.push_back({now, c});
			if ((was & ~is) >> c & 1)
				falls.push_back({now, c});
		}
		was = is;
		in.clockRise = in.clockFall = in.resetRise = false;
		now++;
	}
	void clocks(int n, int period, double duty = 0.5) {
		for (int c = 0; c < n; c++)
			for (int i = 0; i < period; i++) {
				in.clockRise = i == 0;
				in.clockFall = i == int(period * duty);
				step();
			}
	}
	void idle(int n) {
		while (n-- > 0)
			step();
	}
};

static Settings randomSettings(std::mt19937& rng) {
	std::uniform_int_distribution<int> byte(0, 255);
	Settings s;
	s.x = byte(rng);
	s.y = byte(rng);
	s.chaos = byte(rng);
	for (uint8_t& f : s.fill)
		f = 128 + byte(rng) / 2;
	s.ratio = byte(rng);
	s.jitter = byte(rng) / 4;
	return s;
}

// The busiest node: plenty of 32nds, and parts that play two steps running
static Settings busy() {
	Settings s;
	s.chaos = 255;
	s.fill[0] = s.fill[1] = s.fill[2] = 255;
	return s;
}

// Hits off the sixteenths, from `from` on
static int oddHits(const Rig& r, int from, int period = 6000) {
	int n = 0;
	for (const Hit& h : r.hits)
		n += h.at >= from && h.at % period > period / 4 && h.at % period < period * 3 / 4;
	return n;
}

static void same_as_8_ppqn() {
	std::mt19937 rng(5);
	int odd = 0;
	for (int gates = 0; gates < 2; gates++)
		for (float swing : {0.f, 0.5f, 1.f})
			for (double duty : {0.1, 0.5, 0.9})
				for (int k = 0; k < 40; k++) {
					// Long gates and swing: at any resolution a clock's gate can
					// reach the next step and join it
					if (gates && duty > 0.5 && swing > 0.f)
						continue;
					Rig a(0, gates), b(1, gates);
					a.s = b.s = k ? randomSettings(rng) : busy();
					a.in.swing = b.in.swing = swing;
					FillSettings f;
					f.every = k % 3 ? 0 : 2;
					f.type = 1 + k % kNumFillKinds;
					a.t.setFill(f);
					b.t.setFill(f);
					a.clocks(64, 6000, duty);
					b.clocks(128, 3000, duty);
					// From the second beat: the first clocks have no known period
					std::vector<Hit> x, y;
					for (const Hit& h : a.hits)
						if (h.at > 23000)
							x.push_back(h);
					for (const Hit& h : b.hits)
						if (h.at > 23000)
							y.push_back(h);
					check(x.size() == y.size(), "8 PPQN: as many hits", gates, int(x.size()), int(y.size()));
					if (x.size() == y.size()) {
						// Swing rounds a hit a sample either way
						std::vector<bool> used(y.size());
						for (const Hit& h : x) {
							bool found = false;
							for (size_t i = 0; i < y.size() && !found; i++)
								if (!used[i] && y[i].channel == h.channel && std::abs(y[i].at - h.at) <= 3)
									used[i] = found = true;
							check(found, "8 PPQN: the same hits", gates, h.at, h.channel);
						}
					}
					if (swing == 0.f)
						odd += oddHits(a, 23000);
				}
	check(odd > 1000, "8 PPQN: precondition, there are 32nds", odd);
}

static void every_gate_falls() {
	for (double duty : {0.1, 0.5, 0.9}) {
		Rig r(0, true);
		r.s = busy();
		r.clocks(64, 6000, duty);
		check(oddHits(r, 0) > 0, "gates: precondition");
		for (const Hit& h : r.hits) {
			int fall = -1;
			for (const Hit& f : r.falls)
				if (fall < 0 && f.channel == h.channel && f.at > h.at)
					fall = f.at;
			const int in = h.at % 6000;
			if (in > 1500 && in < 4500 && fall >= 0)
				check(std::abs(fall - h.at - 1500) <= 3, "gates: half a 32nd", h.at, fall - h.at);
		}
		r.idle(20000);
		check(r.was == 0, "gates: none stays up once the clock stops", r.was);
	}
}

// Nothing is known about the first clock, so its 32nd is silent
static void first_clock() {
	Rig r(0, false);
	r.s = busy();
	r.clocks(1, 6000);
	check(oddHits(r, 0) == 0 && r.t.engine().playedMask() == 1, "first clock: no 32nd");
	r.clocks(1, 6000);
	check((r.t.engine().playedMask() & 2) == 0, "first clock: its 32nd isn't shown as played");
	check(r.t.engine().ticks() == 12, "first clock: in step", r.t.engine().ticks());
}

// A clock that beats the 32nd to it: the 32nd is dropped, the place is kept
static void early_clock() {
	Rig r(0, false);
	r.s = busy();
	r.clocks(8, 6000);
	const int from = r.now;
	r.clocks(1, 2000);
	r.clocks(1, 100);
	int n = 0;
	for (const Hit& h : r.hits)
		n += h.at > from && h.at < from + 2000;
	check(n == 0, "early clock: nothing in between", n);
	r.clocks(22, 6000);
	check(r.t.engine().ticks() == 0, "early clock: in step", r.t.engine().ticks());
}

// Stopped or reset between a clock and its 32nd
static void stop_and_reset() {
	for (int reset = 0; reset < 2; reset++)
		for (int gates = 0; gates < 2; gates++) {
			Rig r(0, gates);
			r.s = busy();
			r.clocks(8, 6000);
			r.in.clockRise = true;
			r.idle(1000);
			const size_t n = r.hits.size();
			if (reset)
				r.in.resetRise = true;
			else
				r.in.run = false;
			r.idle(10000);
			check(r.hits.size() == n, "stop and reset: no 32nd", reset, gates);
			r.in.clockFall = true;
			r.idle(2);
			check(r.was == 0, "stop and reset: all low", reset, gates);
			r.in.run = true;
			r.clocks(4, 6000);
			check(r.t.engine().ticks() == (reset ? 24 : 78), "stop and reset: in step", reset, r.t.engine().ticks());
		}
}

// Once the last clock's 32nd has had its turn
static void stopped_clock() {
	Rig r(0, false);
	r.s = busy();
	r.clocks(9, 6000);
	const size_t n = r.hits.size();
	r.idle(100000);
	check(r.hits.size() == n, "stopped clock: silent");
}

static void frozen_bars_repeat() {
	Rig r(0, false);
	r.s = busy();
	r.clocks(20, 6000);
	r.t.engine().pressFreeze(r.s);
	r.s = Settings();
	r.clocks(12 + 32, 6000);
	std::vector<Hit> a, b;
	for (const Hit& h : r.hits) {
		if (h.at >= 192000 && h.at < 288000)
			a.push_back({h.at - 192000, h.channel});
		if (h.at >= 288000 && h.at < 384000)
			b.push_back({h.at - 288000, h.channel});
	}
	check(oddHits(r, 192000) > 0, "frozen: 32nds play");
	bool same = a.size() == b.size() && !a.empty();
	for (size_t i = 0; same && i < a.size(); i++)
		same = a[i].at == b[i].at && a[i].channel == b[i].channel;
	check(same, "frozen: every bar the same", int(a.size()), int(b.size()));
}

// peek() is the tick that follows it
static void peek_is_the_next_step() {
	std::mt19937 rng(9);
	for (int k = 0; k < 60; k++) {
		Engine e;
		Settings s = randomSettings(rng);
		s.euclidean = k & 1;
		e.tick(s, 3);
		if (k % 3 == 0)
			e.setChannelFreeze(k % kNumChannels, true, s);
		for (int i = 1; i < 32; i++) {
			const StepOutput p = e.peek(s), o = e.tick(s, 3);
			check(p.triggers == o.triggers && p.accents == o.accents, "peek", k, i);
		}
	}
}

int main() {
	same_as_8_ppqn();
	every_gate_falls();
	first_clock();
	early_clock();
	stop_and_reset();
	stopped_clock();
	frozen_bars_repeat();
	peek_is_the_next_step();
	std::printf(failures ? "FAILED: %d\n" : "inferred 32nds: all passed\n", failures);
	return failures != 0;
}
