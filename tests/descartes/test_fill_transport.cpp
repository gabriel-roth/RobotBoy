// Descartes fills in the transport (Transport.hpp): when they start and end,
// where their hits land on each clock, gates, and what they leave alone.
#include "descartes/Transport.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace descartes;

static int failures = 0;
static void check(bool ok, const char* what, int a = 0, int b = 0, int c = 0) {
	if (!ok && failures++ < 25)
		std::printf("  FAIL %s [%d][%d][%d]\n", what, a, b, c);
}

struct Hit { int at, channel; };   // 0-6, 10-12 accents

// 120 BPM at 48 kHz: 1000 samples a tick, 96000 a bar
struct Rig {
	Transport t;
	TransportIn in;
	Settings s;
	int now = 0;
	TransportOut last = {0, 0};
	std::vector<Hit> hits, falls;
	std::vector<int> fillUp, fillDown, bars;
	int ticks = 0;   // per external clock; 0 = internal

	explicit Rig(int resolution = -1, bool gates = false) {
		t.setSampleRate(48000.f);
		t.setGateMode(gates);
		s.x = 64;
		s.y = 96;
		s.ratio = 110;
		in.clockPatched = resolution >= 0;
		if (resolution >= 0) {
			t.setResolution(resolution);
			ticks = ticksPerClock(resolution);
		}
	}
	void fill(int type, int beats, int every) {
		FillSettings f;
		f.type = type;
		f.beats = beats;
		f.every = every;
		t.setFill(f);
	}
	void step() {
		if (ticks) {
			const int period = ticks * 1000;
			in.clockRise = now % period == 0;
			in.clockFall = now % period == period / 2;
		}
		const TransportOut o = t.process(in, [this]() -> const Settings& { return s; });
		const int was = last.triggers | last.accents << 10, is = o.triggers | o.accents << 10;
		for (int c = 0; c < 13; c++) {
			if ((is & ~was) >> c & 1)
				hits.push_back({now, c});
			if ((was & ~is) >> c & 1)
				falls.push_back({now, c});
		}
		if (o.fill && !last.fill)
			fillUp.push_back(now);
		if (!o.fill && last.fill)
			fillDown.push_back(now);
		if (o.bar && !last.bar)
			bars.push_back(now);
		last = o;
		in.resetRise = false;
		now++;
	}
	void run(int n) {
		while (n-- > 0)
			step();
	}
	// Hits from `from` for a bar, as units
	FillPattern bar(int from) const {
		FillPattern p;
		for (const Hit& h : hits) {
			const int u = int(std::lround((h.at - from) / 500.0));
			if (u < 0 || u >= kUnitsPerBar)
				continue;
			(h.channel < 10 ? p.triggers : p.accents)[u] |= 1 << h.channel % 10;
		}
		return p;
	}
};

static bool same(const FillPattern& a, const FillPattern& b, int from = 0, int to = kUnitsPerBar, int mask = 0x7F) {
	for (int u = from; u < to; u++)
		if ((a.triggers[u] ^ b.triggers[u]) & mask || (a.accents[u] ^ b.accents[u]) & mask)
			return false;
	return true;
}
static bool near(int a, int b, int by = 2) { return std::abs(a - b) <= by; }

static FillPattern expected(const Settings& s, int kind, int beats, bool sixteenths) {
	Engine e;
	Preview p;
	e.tick(s, 1);
	e.preview(s, p);
	FillPattern g;
	fillSource(p, sixteenths, g);
	if (kind >= 0)
		buildFill(kind, beats, g);
	return g;
}

// Every fill and length on every clock, triggers and gates: each hit of the
// pattern comes out as its own edge, in its place, and the fill output spans it
static void hits_land_on_every_clock() {
	for (int clock = -1; clock < 3; clock++)
		for (int gates = 0; gates < 2; gates++)
			for (int kind = 0; kind < kNumFillKinds; kind++)
				for (int beats = 1; beats <= 4; beats++) {
					Rig r(clock, gates);
					r.fill(kind + 1, beats, 2);
					r.run(3 * 96000);
					const int id = (clock + 1) * 10 + gates;
					const bool six = clock == 0;
					check(same(r.bar(0), expected(r.s, -1, 1, six)), "bar before", id, kind, beats);
					check(same(r.bar(96000), expected(r.s, kind, beats, six)), "fill bar", id, kind, beats);
					check(same(r.bar(192000), expected(r.s, -1, 1, six)), "bar after", id, kind, beats);
					check(r.fillUp.size() == 1 && near(r.fillUp[0], 192000 - beats * 24000), "fill rises", id, kind, beats);
					check(r.fillDown.size() == 1 && near(r.fillDown[0], 192000), "fill falls on the downbeat", id, kind, beats);
					check(r.bars.size() == 3, "a BAR pulse a bar", id, kind, beats);
					for (const Hit& h : r.hits) {
						const double u = h.at / 500.0;
						check(std::abs(u - std::lround(u)) * 500 <= 2, "on the grid", id, kind, h.at);
					}
				}
}

static void every_counts_from_reset() {
	for (int every : {2, 4, 8}) {
		Rig r;
		r.fill(kFillCut + 1, 1, every);
		r.run(3 * every * 96000 - 100);
		check(r.fillUp.size() == 3, "every: how many", every, int(r.fillUp.size()));
		for (size_t i = 0; i < r.fillUp.size(); i++)
			check(near(r.fillUp[i], int(i + 1) * every * 96000 - 24000), "every: where", every, int(i), r.fillUp[i]);
	}
	// Reset mid-fill ends it, and starts the count again
	Rig r;
	r.fill(kFillRoll + 1, 2, 2);
	r.run(96000 + 60000);
	check(r.t.fillPlaying(), "reset: precondition");
	r.in.resetRise = true;
	const int at = r.now;
	r.run(2 * 96000 - 100);
	check(r.fillDown.size() == 2 || r.fillDown.size() == 1, "reset: ends", int(r.fillDown.size()));
	check(!r.fillDown.empty() && near(r.fillDown[0], at), "reset: ends at once", at);
	check(r.fillUp.size() == 2 && near(r.fillUp[1], at + 96000 + 48000), "reset: counts again");
}

static void queue_and_cancel() {
	Rig r;
	r.fill(kFillBuild + 1, 2, 0);
	r.run(1000);
	check(!r.t.fillComing(), "queue: nothing coming");
	r.t.queueFill();
	check(r.t.fillComing() && r.t.fillQueued(), "queue: queued");
	r.run(95000);
	check(r.fillUp.size() == 1 && near(r.fillUp[0], 48000), "queue: this bar");
	check(!r.t.fillQueued(), "queue: used up");
	// Too late for this bar
	r.run(60000);
	r.t.queueFill();
	r.run(96000 * 2);
	check(r.fillUp.size() == 2 && near(r.fillUp[1], 2 * 96000 + 48000), "queue: next bar");
	r.t.queueFill();
	r.t.cancelFill();
	r.run(96000 * 2);
	check(r.fillUp.size() == 2, "queue: cancelled");
}

// Whole-bar fills, one after the other: the output still drops between them
static void back_to_back() {
	Rig r;
	r.fill(kFillThrees + 1, 4, 0);
	r.t.queueFill();
	r.run(50000);
	r.t.queueFill();
	r.run(96000 * 2);
	check(r.fillUp.size() == 2 && r.fillDown.size() == 2, "back to back", int(r.fillUp.size()), int(r.fillDown.size()));
	check(r.fillUp.size() == 2 && near(r.fillDown[0], 96000) && near(r.fillUp[1], 96048), "back to back: 1 ms gap");
}

static void freezes() {
	// A frozen channel plays on
	Rig a, b;
	a.fill(kFillCut + 1, 4, 2);
	a.run(500);
	b.run(500);
	a.t.engine().setChannelFreeze(2, true, a.s);
	a.run(192000);
	b.run(192000);
	check(same(a.bar(96000), b.bar(96000), 0, kUnitsPerBar, 4), "held channel plays through");
	check(!same(a.bar(96000), b.bar(96000), 0, kUnitsPerBar, 3), "held channel: the others don't");
	// The main FREEZE stops one, and keeps one waiting
	Rig r;
	r.fill(kFillCut + 1, 2, 0);
	r.t.queueFill();
	r.t.engine().pressFreeze(r.s);
	r.run(3 * 96000);
	check(r.fillUp.empty() && r.t.fillQueued(), "frozen: waits");
	r.t.engine().pressFreeze(r.s);
	r.run(2 * 96000);
	check(r.fillUp.size() == 1, "unfrozen: plays");
	Rig m;
	m.fill(kFillCut + 1, 2, 0);
	m.t.queueFill();
	m.run(60000);
	check(m.t.fillPlaying(), "freeze during: precondition");
	m.t.engine().pressFreeze(m.s);
	m.run(1100);
	check(!m.t.fillPlaying() && !m.last.fill, "freeze during: stops");
}

// Chaos and VARY draw at random: a fill must not shift the draws
static void leaves_the_rest_alone() {
	for (int euclidean = 0; euclidean < 2; euclidean++) {
		Rig a, b;
		for (Rig* r : {&a, &b}) {
			r->s.chaos = 200;
			r->s.jitter = kJitterMax;
			r->s.euclidean = euclidean;
		}
		a.fill(0, 2, 2);
		a.run(8 * 96000);
		b.run(8 * 96000);
		for (int bar = 0; bar < 8; bar++)
			check(same(a.bar(bar * 96000), b.bar(bar * 96000), 0, bar & 1 ? kUnitsPerBar / 2 : kUnitsPerBar),
				"the rest is unchanged", euclidean, bar);
	}
}

static void silent_channels_stay_silent() {
	for (int kind = 0; kind < kNumFillKinds; kind++) {
		Rig r;
		r.s.fill[1] = 0;
		Tuning t;
		t.densityScale[kHandHi] = t.densityScale[kHandLo] = 0;
		r.t.engine().setTuning(t);
		r.fill(kind + 1, 2, 2);
		r.run(2 * 96000);
		for (const Hit& h : r.hits)
			check(h.channel != 1 && h.channel != 3 && h.channel != 4 && h.channel != 11, "silenced", kind, h.channel, h.at);
	}
}

static void random_never_repeats() {
	Rig r;
	r.t.seedFills(12345);
	r.fill(0, 1, 0);
	r.run(100);   // past the bar line, where the last fill ends
	int last = -1, seen = 0;
	for (int i = 0; i < 200; i++) {
		r.t.queueFill();
		const int next = r.t.fillKind();
		check(next >= 0 && next < kNumFillKinds && next != last, "random", i, next);
		r.run(80000);
		check(r.t.fillPlaying() && r.t.fillKind() == next, "random: plays the one it named", i);
		r.run(16000);
		seen |= 1 << next;
		last = next;
	}
	check(seen == (1 << kNumFillKinds) - 1, "random: all of them", seen);
}

// Swing and a stopping clock: hits keep their order, no gate stays up
static void swing_stop_and_run() {
	for (int clock = -1; clock < 3; clock++) {
		Rig r(clock, true);
		r.in.swing = 1.f;
		r.fill(kFillRatchet + 1, 4, 2);
		r.run(3 * 96000);
		int n = 0, want = 0;
		const FillPattern p = expected(r.s, kFillRatchet, 4, clock == 0);
		for (const Hit& h : r.hits)
			n += h.channel < 10 && h.at >= 96000 - 2 && h.at < 192000 - 2;
		for (uint8_t t : p.triggers)
			want += __builtin_popcount(t);
		check(n == want, "swing: every hit", clock, n, want);
		// RUN off mid-fill, then on
		Rig q(clock, true);
		q.fill(kFillRatchet + 1, 4, 2);
		q.run(96000 + 70300);
		q.in.run = false;
		q.run(50000);
		check(!q.last.triggers && !q.last.fill, "stopped: all low", clock);
		const size_t hits = q.hits.size();
		q.run(22000 - 300);
		check(q.hits.size() == hits, "stopped: silent", clock);
		q.in.run = true;
		q.run(3 * 96000);
		check(q.fillUp.size() >= 2, "running again: the fill goes on", clock);
	}
	// The cable goes quiet mid-fill
	for (int clock = 0; clock < 3; clock++) {
		Rig r(clock, true);
		r.fill(kFillRatchet + 1, 4, 2);
		r.run(96000 + 72100);
		r.ticks = 0;
		r.in.clockRise = r.in.clockFall = false;
		r.run(20000);
		check(!r.last.triggers && !r.last.accents, "clock stops: gates fall", clock);
	}
}

// What Comte is given is what plays
static void view_matches() {
	for (int kind = 0; kind < kNumFillKinds; kind++) {
		Rig r;
		r.fill(kind + 1, 3, 2);
		r.run(96000 + 5000);
		r.t.engine().setChannelFreeze(2, true, r.s);
		Preview p;
		FillPattern before, during;
		r.t.engine().preview(r.s, p);
		check(r.t.fillView(r.s, p, before) == 48, "view: before", kind);
		r.run(50000);
		r.t.engine().preview(r.s, p);
		check(r.t.fillView(r.s, p, during) == 48, "view: during", kind);
		r.run(96000);
		check(same(before, r.bar(96000)) && same(during, before), "view: as played", kind);
		r.t.engine().preview(r.s, p);
		check(r.t.fillView(r.s, p, during) == -1, "view: none in this bar", kind);
	}
}

int main() {
	hits_land_on_every_clock();
	every_counts_from_reset();
	queue_and_cancel();
	back_to_back();
	freezes();
	leaves_the_rest_alone();
	silent_channels_stay_silent();
	random_never_repeats();
	swing_stop_and_run();
	view_matches();
	std::printf(failures ? "FAILED: %d\n" : "fill transport: all passed\n", failures);
	return failures != 0;
}
