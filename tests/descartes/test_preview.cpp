// Engine::preview(): the const bar picture equals what tick() plays, and never
// disturbs the engine. Also lastStep().
#include "descartes/DescartesEngine.hpp"
#include <cstdio>
#include <initializer_list>

using namespace descartes;

static int failures = 0;
static void check(bool ok, const char* what, int a = 0, int b = 0) {
	if (!ok) {
		if (failures < 20)
			std::printf("  FAIL %s [%d][%d]\n", what, a, b);
		failures++;
	}
}

static Settings drum(uint8_t x, uint8_t y, uint8_t chaos, uint8_t f, uint8_t ratio) {
	Settings s;
	s.x = x; s.y = y; s.chaos = chaos;
	s.fill[0] = f; s.fill[1] = uint8_t(f + 40); s.fill[2] = uint8_t(f + 90);
	s.ratio = ratio;
	return s;
}

static void testLastStep() {
	Engine e;
	Settings s;
	check(e.lastStep() == -1, "lastStep after construction");
	e.tick(s, 3);  // 8 PPQN: step 0 evaluated
	check(e.lastStep() == 0, "lastStep after first tick", e.lastStep());
	e.tick(s, 3);
	check(e.lastStep() == 1, "lastStep second", e.lastStep());
	e.tick(s, 1);  // pulse 0 -> evaluated? 6 pulses done, step_=2
	e.reset();
	check(e.lastStep() == -1, "lastStep after reset");
}

// Bar-start state, then every evaluated step of the bar equals preview.
static void testDrums(uint8_t tpc, const Settings& s, int tag, const Tuning& tuning = Tuning()) {
	Engine e;
	e.setTuning(tuning);
	e.seed(0x1234 + tag, 0x4321 + tag);
	// run a couple of bars first so draws are non-trivial
	for (int i = 0; i < 40 * 32; i++) e.tick(s, tpc);
	StepOutput o;
	do { o = e.tick(s, tpc); } while (!(o.evaluated && e.lastStep() == 0));
	Preview p;
	e.preview(s, p);
	check(p.triggers[0] == o.triggers && p.accents[0] == o.accents, "drum step 0", tag, tpc);
	int seen = 1;
	for (int i = 0; i < 32 * 6; i++) {
		int before = e.step();
		o = e.tick(s, tpc);
		if (!o.evaluated) continue;
		int k = e.lastStep();
		if (k == 0 && i > 0) break;  // next bar
		(void)before;
		check(p.triggers[k] == o.triggers, "drum trig", tag * 100 + tpc, k);
		check(p.accents[k] == o.accents, "drum acc", tag * 100 + tpc, k);
		seen++;
	}
	check(seen == (tpc == 6 ? 16 : tpc == 3 ? 32 : 32), "evaluated count", seen, tpc);
}

static void testEuclid(uint8_t x, uint8_t y, uint8_t z, int tag) {
	Settings s;
	s.euclidean = true;
	s.x = x; s.y = y; s.chaos = z;
	s.fill[0] = 100; s.fill[1] = 150; s.fill[2] = 200;
	Engine e;
	// mid-bar: stop after several ticks at 24 PPQN
	int nPre = 37 * 3 + tag * 3 + 1;  // 24 PPQN: 3 ticks per step; odd offsets too
	StepOutput played[32] = {};
	bool have[32] = {};
	// record outputs in the same pass
	int tickCount = 0;
	// first a few bars to wander counters
	for (int i = 0; i < 5 * 96 + nPre; i++) e.tick(s, 1);
	// rewind the "pass" bookkeeping: record from the next bar start
	while (e.step() != 0 || tickCount < 0) { e.tick(s, 1); }
	// we are at step_ 0, pulse_ 0 or ahead; ensure pulse boundary
	Engine f = e;  // copy
	for (int i = 0; i < 20 * 3 + (tag % 3); i++) {
		StepOutput o = f.tick(s, 1);
		if (o.evaluated) { played[f.lastStep()] = o; have[f.lastStep()] = true; }
	}
	Preview p;
	f.preview(s, p);
	int next = f.step();
	// backward columns (recorded this pass)
	for (int k = 0; k < next; k++) {
		if (!have[k]) continue;
		check(p.triggers[k] == played[k].triggers && p.accents[k] == played[k].accents, "euc back", tag, k);
	}
	// forward columns: next ticks
	Engine g = f;
	for (int i = 0; i < 32 * 3; i++) {
		StepOutput o = g.tick(s, 1);
		if (!o.evaluated) continue;
		int k = g.lastStep();
		if (k < next) break;
		check(p.triggers[k] == o.triggers && p.accents[k] == o.accents, "euc fwd", tag, k);
	}
	for (int k = 1; k < 32; k += 2)
		check(p.triggers[k] == 0 && p.accents[k] == 0, "euc odd empty", tag, k);
}

static void testNoDisturb() {
	Settings s = drum(90, 200, 180, 120, 100);
	Engine a, b;
	Preview p;
	for (int i = 0; i < 32 * 3 * 10; i++) {
		b.preview(s, p);
		StepOutput oa = a.tick(s, 1), ob = b.tick(s, 1);
		check(oa.evaluated == ob.evaluated && oa.triggers == ob.triggers && oa.accents == ob.accents, "no disturb", i);
	}
	s.euclidean = true; s.x = 90; s.y = 100; s.chaos = 44;
	for (int i = 0; i < 32 * 3 * 10; i++) {
		b.preview(s, p);
		StepOutput oa = a.tick(s, 1), ob = b.tick(s, 1);
		check(oa.triggers == ob.triggers && oa.accents == ob.accents, "no disturb euc", i);
	}
}

// Played steps (Calque's "Keep played steps"): the engine records what it
// output on each step of the bar; settings changed mid-bar leave the recorded
// part alone while the preview after the cursor follows them. Bar start and
// reset clear the record.
static void testPlayed() {
	Settings a = drum(60, 190, 0, 150, 200), b = drum(220, 30, 0, 40, 90);
	Engine e;
	for (int k = 0; k < 16; k++)
		e.tick(a, 6);                       // one bar, so step 0 is next
	StepOutput out[32] = {};
	for (int k = 0; k < 8; k++)             // steps 0..14 at 4 PPQN
		out[2 * k] = e.tick(a, 6);
	check(e.playedMask() == 0x5555u && e.lastStep() == 14, "played mask: even steps 0-14", int(e.playedMask()));
	for (int k = 0; k <= 14; k += 2)
		check(e.played().triggers[k] == out[k].triggers && e.played().accents[k] == out[k].accents, "played = output",
		      k);
	// Settings change mid-bar: the record keeps what played; the preview after
	// the cursor is the new settings' and differs from the old ones'
	Preview pa, pb;
	e.preview(a, pa);
	e.preview(b, pb);
	bool differs = false;
	for (int k = 16; k < 32; k++)
		differs |= pa.triggers[k] != pb.triggers[k] || pa.accents[k] != pb.accents[k];
	check(differs, "preview after the cursor follows the new settings");
	for (int k = 8; k < 16; k++) {
		StepOutput o = e.tick(b, 6);
		check(o.triggers == pb.triggers[2 * k] && o.accents == pb.accents[2 * k], "rest of bar plays the preview", k);
		check(e.played().triggers[2 * k] == o.triggers, "played records the new steps", k);
	}
	for (int k = 0; k <= 14; k += 2)
		check(e.played().triggers[k] == out[k].triggers, "earlier steps keep what played", k);
	check(e.playedMask() == 0x55555555u, "whole bar played");
	// Bar start clears: after step 0 only bit 0 is set
	e.tick(b, 6);
	check(e.playedMask() == 1u, "bar start clears the record", int(e.playedMask()));
	e.tick(b, 6);
	e.reset();
	check(e.playedMask() == 0u, "reset clears the record");
	// A stopped clock leaves the record as it is
	e.tick(b, 6);
	e.tick(b, 6);
	uint32_t m = e.playedMask();
	Preview p;
	e.preview(a, p);
	check(e.playedMask() == m && m == 0x5u, "preview leaves the record", int(m));

	// What Calque shows (keptStep): the cursor's step and those before it that
	// played show what played, even with the preview now different
	Engine k;
	for (int t = 0; t < 16; t++)
		k.tick(a, 6);
	StepOutput got[32] = {};
	for (int t = 0; t < 6; t++)
		got[2 * t] = k.tick(a, 6);         // steps 0..10; cursor on 10
	Preview now;
	k.preview(b, now);
	const int cursor = k.lastStep();
	check(cursor == 10, "cursor", cursor);
	for (int s = 0; s < 32; s++) {
		uint8_t tr, ac;
		keptStep(now, k.played(), k.playedMask(), cursor, s, tr, ac);
		if (s <= cursor && !(s & 1)) {
			check(tr == got[s].triggers && ac == got[s].accents, "kept: played steps show what played", s);
		} else if (s < cursor) {
			check(tr == 0 && ac == 0, "kept: an unplayed step before the cursor is empty", s);
		} else {
			check(tr == now.triggers[s] && ac == now.accents[s], "kept: after the cursor, the preview", s);
		}
	}
	// The cursor's step not yet played (right after reset: no cursor; or a
	// cursor whose bit is clear) falls back to the preview
	uint8_t tr, ac;
	keptStep(now, k.played(), 0u, 4, 4, tr, ac);
	check(tr == now.triggers[4] && ac == now.accents[4], "kept: unplayed cursor step shows the preview");
	k.reset();
	for (int s = 0; s < 32; s++) {
		keptStep(now, k.played(), k.playedMask(), k.lastStep(), s, tr, ac);
		check(tr == now.triggers[s] && ac == now.accents[s], "kept: after reset, all preview", s);
	}
}

int main() {
	testLastStep();
	const Settings cfgs[] = {drum(0, 0, 0, 128, 0), drum(255, 255, 255, 200, 0), drum(90, 160, 200, 60, 128),
	                         drum(30, 220, 90, 255, 255), drum(128, 128, 128, 128, 40)};
	int tag = 0;
	for (const Settings& s : cfgs) {
		tag++;
		for (uint8_t tpc : {6, 3, 1}) testDrums(tpc, s, tag);
	}
	// Non-default tuning: preview still equals playback
	Tuning t;
	t.setPair(0, 1, 20);
	t.setPair(2, 3, 90);
	t.ksh[3][1] = 0;
	t.ksh[3][2] = 120;
	t.densityScale[0] = 160;
	t.densityScale[2] = 40;
	t.sparseFloor[0] = 150;
	t.sparseFloor[2] = 10;
	t.ksh[0][0] = 70;   // HI vs K
	t.ksh[1][2] = 50;   // LO vs H
	t.ksh[2][1] = 90;   // BELL vs S
	for (Settings s : cfgs) {
		tag++;
		s.jitter = kJitterMax;
		for (uint8_t tpc : {6, 3, 1}) testDrums(tpc, s, tag, t);
	}
	t.ksh[0][0] = 0;
	t.ksh[3][0] = 120;  // SHAKER vs K
	for (Settings s : cfgs) {
		s.jitter = 40;
		tag++;
		for (uint8_t tpc : {6, 3, 1}) testDrums(tpc, s, tag, t);
	}
	testEuclid(0x50, 0x68, 0x78, 1);   // lengths 11, 14, 16
	testEuclid(0x28, 0x58, 0x98, 2);   // 6, 12, 20
	testEuclid(0x90, 0xB0, 0xF8, 3);   // 19, 23, 32
	testNoDisturb();
	testPlayed();
	if (failures) { std::printf("test_preview: %d failures\n", failures); return 1; }
	std::printf("test_preview: all passed\n");
	return 0;
}
