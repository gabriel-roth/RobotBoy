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
}

// FREEZE during a fill repeats the bar with the fill in it, until unfrozen
static void freeze_holds_the_fill() {
	for (int clock = -1; clock < 3; clock++)
		for (int gates = 0; gates < 2; gates++)
			for (int beats : {1, 2, 4}) {
				Rig r(clock, gates);
				r.s.chaos = 200;
				r.fill(kFillRatchet + 1, beats, 0);
				// From the second bar: the first clock has no known period
				r.run(1);
				if (beats == 4)
					r.run(95000);
				else
					r.run(96000);
				r.t.queueFill();
				r.run(2 * 96000 - 11300 - r.now);
				check(r.t.fillPlaying(), "freeze holds: precondition", clock);
				r.t.engine().pressFreeze(r.s);
				// Knobs and fill controls no longer matter
				r.s.x = 200;
				r.fill(kFillCut + 1, 3, 2);
				r.run(11300 + 3 * 96000);
				for (int bar = 2; bar < 5; bar++)
					check(same(r.bar(96000), r.bar(bar * 96000)), "freeze holds: every bar", clock, beats, bar);
				check(r.fillUp.size() == 4, "freeze holds: the output too", clock, beats, int(r.fillUp.size()));
				Preview p;
				FillView v;
				r.t.engine().preview(r.s, p);
				r.t.fillView(r.s, p, v);
				check(v.fillStart == kUnitsPerBar - beats * 48 && v.kind == kFillRatchet, "freeze holds: view", clock, beats);
				check(same(v.bar, r.bar(96000), v.start), "freeze holds: view hits", clock, beats);
				// Unfreezing waits for the bar line, and takes the fill with it
				r.fill(0, 2, 0);
				r.run(100);
				r.t.engine().pressFreeze(r.s);
				const size_t fills = r.fillUp.size();
				r.run(96000 * 3);
				check(r.fillUp.size() == fills + (beats < 4), "unfreeze: last time", clock, beats, int(r.fillUp.size()));
				check(!same(r.bar(96000), r.bar(6 * 96000)), "unfreeze: live", clock, beats);
			}
	// Not waiting for the bar: it stops at once
	Rig r;
	r.fill(kFillBuild + 1, 4, 0);
	r.t.engine().setWaitForBar(false);
	r.t.queueFill();
	r.run(50000);
	r.t.engine().pressFreeze(r.s);
	r.run(1000);
	r.t.engine().pressFreeze(r.s);
	r.run(100);
	check(!r.t.fillPlaying() && !r.last.fill, "unfreeze now");
	r.run(96000 * 2);
	check(r.fillUp.size() == 1, "unfreeze now: gone");
	// Reset restarts the frozen bar
	Rig q;
	q.fill(kFillRoll + 1, 2, 0);
	q.t.queueFill();
	q.run(60000);
	q.t.engine().pressFreeze(q.s);
	q.in.resetRise = true;
	const int at = q.now;
	q.run(96000 - 10);
	check(same(q.bar(at), expected(q.s, kFillRoll, 2, false)), "frozen fill: after reset");
}

// A channel frozen during a fill keeps its own fill hits, the others go on
static void channel_freeze_holds_its_part() {
	for (int clock = -1; clock < 3; clock++)
		for (int gates = 0; gates < 2; gates++)
			for (int euclidean = 0; euclidean < 2; euclidean++) {
				Rig r(clock, gates), plain(clock, gates);
				for (Rig* g : {&r, &plain}) {
					// Sixteen steps each, so a held loop stays on the bar
					g->s.euclidean = euclidean;
					if (euclidean)
						g->s.x = g->s.y = g->s.chaos = 15 << 3;
					g->fill(kFillRatchet + 1, 2, 0);
					g->t.queueFill();
					g->run(60100);
				}
				r.t.engine().setChannelFreeze(2, true, r.s);
				r.run(3 * 96000 - 60100);
				plain.run(3 * 96000 - 60100);
				const int id = clock * 10 + gates;
				for (int bar = 1; bar < 3; bar++) {
					check(same(r.bar(0), r.bar(bar * 96000), 0, kUnitsPerBar, 4), "held part repeats", id, euclidean, bar);
					check(same(plain.bar(bar * 96000), r.bar(bar * 96000), 0, kUnitsPerBar, 3), "the others are live", id, euclidean, bar);
				}
				check(!same(plain.bar(96000), r.bar(96000), 0, kUnitsPerBar, 4), "held part has the fill", id, euclidean);
				check(r.fillUp.size() == 1, "no fill output for a held part", id, euclidean);
				if (gates) {
					// The other channels' gates are as long as ever
					std::vector<int> a, b;
					for (const Hit& h : r.falls)
						if (h.channel == 0 && h.at > 97000)
							a.push_back(h.at);
					for (const Hit& h : plain.falls)
						if (h.channel == 0 && h.at > 97000)
							b.push_back(h.at);
					bool ok = a.size() == b.size();
					for (size_t i = 0; ok && i < a.size(); i++)
						ok = near(a[i], b[i], 3);
					check(ok, "gate lengths", id, euclidean);
				}
				Preview p;
				FillView v;
				r.t.engine().preview(r.s, p);
				r.t.fillView(r.s, p, v);
				check(v.start == 96 && v.kind < 0 && v.fillStart < 0, "held part: view", id, v.start, v.kind);
				check(same(v.bar, r.bar(0), 96, kUnitsPerBar, 4), "held part: view hits", id);
				r.t.engine().setChannelFreeze(2, false, r.s);
				r.run(2 * 96000);
				plain.run(2 * 96000);
				check(same(plain.bar(4 * 96000), r.bar(4 * 96000)), "released: live", id, euclidean);
			}
}

// Saved and reloaded, a frozen fill plays on from the start of the bar
static void frozen_fills_reload() {
	Rig a;
	a.fill(kFillRush + 1, 2, 0);
	a.t.queueFill();
	a.run(60000);
	a.t.engine().setChannelFreeze(2, true, a.s);
	a.t.engine().pressFreeze(a.s);
	a.run(36000 + 96000);
	Rig b;
	b.t.engine().restoreFrozen(a.t.engine().frozenState());
	for (int c = 0; c < kNumChannels; c++)
		b.t.engine().restoreChannel(c, a.t.engine().heldChannel(c));
	b.t.restoreFills(a.t.frozenFills());
	b.run(96000);
	check(same(a.bar(96000), b.bar(0)), "reload: the same bar");
	check(b.fillUp.size() == 1, "reload: the output");
	// Loading a patch over a playing fill: nothing is held by accident
	Rig c;
	c.fill(kFillBuild + 1, 4, 0);
	c.t.queueFill();
	c.run(1000);
	c.t.engine().restoreFrozen(a.t.engine().frozenState());
	c.t.restoreFills(FrozenFills());
	c.run(96000 * 2);
	check(c.fillUp.size() == 1, "reload over a fill");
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

static void random_skips() {
	const int all = (1 << kNumFillKinds) - 1;
	auto kinds = [](Rig& r, bool mayRepeat, const char* what) {
		int last = -1, seen = 0;
		for (int i = 0; i < 100; i++) {
			r.t.queueFill();
			const int next = r.t.fillKind();
			check(mayRepeat || next != last, what, i, next);
			r.run(96000);
			seen |= 1 << next;
			last = next;
		}
		return seen;
	};
	// Skipped whatever was drawn before, and the rest all still come
	for (int skips : {1 << kFillCut | 1 << kFillRoll, 1 << kFillBuild, all & ~(1 << kFillEcho | 1 << kFillGaps)}) {
		Rig r;
		r.t.seedFills(777);
		r.fill(0, 1, 0);
		r.run(100);
		r.t.setRandomSkips(skips);
		check(kinds(r, false, "skips: no repeats") == (all & ~skips), "skips: the others only", skips);
		// All but one: that one every time, and back to variety afterwards
		r.t.setRandomSkips(all & ~(1 << kFillSwap));
		check(kinds(r, true, "") == 1 << kFillSwap, "skips: the only one left", skips);
		r.t.setRandomSkips(0);
		check(r.t.fillKind() != kFillSwap, "skips: no repeat once there are others", skips);
		check(kinds(r, false, "skips off: no repeats") == all, "skips: off again", skips);
		// Every one: as none
		r.t.setRandomSkips(all);
		check(kinds(r, false, "all skipped: no repeats") == all, "skips: all is none", skips);
	}
	// TYPE set to a skipped fill still plays it
	Rig r;
	r.t.setRandomSkips(1 << kFillCut);
	r.fill(kFillCut + 1, 1, 0);
	check(r.t.fillKind() == kFillCut, "skips: TYPE's own choice stays");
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
		FillView before, during;
		r.t.engine().preview(r.s, p);
		r.t.fillView(r.s, p, before);
		check(before.start == 48 && before.fillStart == 48 && before.kind == kind, "view: before", kind);
		r.run(50000);
		r.t.engine().preview(r.s, p);
		r.t.fillView(r.s, p, during);
		check(during.start == 48, "view: during", kind);
		r.run(96000);
		check(same(before.bar, r.bar(96000)) && same(during.bar, before.bar), "view: as played", kind);
		r.t.engine().preview(r.s, p);
		r.t.fillView(r.s, p, during);
		check(during.start == -1, "view: none in this bar", kind);
	}
}

int main() {
	hits_land_on_every_clock();
	every_counts_from_reset();
	queue_and_cancel();
	back_to_back();
	freezes();
	freeze_holds_the_fill();
	channel_freeze_holds_its_part();
	frozen_fills_reload();
	leaves_the_rest_alone();
	silent_channels_stay_silent();
	random_never_repeats();
	random_skips();
	swing_stop_and_run();
	view_matches();
	std::printf(failures ? "FAILED: %d\n" : "fill transport: all passed\n", failures);
	return failures != 0;
}
