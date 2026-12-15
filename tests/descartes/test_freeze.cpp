// Descartes FREEZE (DescartesEngine.hpp Engine::pressFreeze): frozen, the
// pattern repeats whatever the settings, Chaos and JITTER do; unfreezing is
// immediate or waits for the bar; a pending unfreeze can be cancelled;
// preview matches playback while frozen.
#include "descartes/DescartesEngine.hpp"
#include <cstdio>
#include <cstring>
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

static Settings settingsA() {
	Settings s;
	s.x = 60; s.y = 190; s.chaos = 140;
	s.fill[0] = 150; s.fill[1] = 120; s.fill[2] = 200;
	s.ratio = 200; s.interplay = 100; s.jitter = kJitterMax;
	return s;
}

static Settings settingsB() {
	Settings s;
	s.x = 220; s.y = 30; s.chaos = 255;
	s.fill[0] = 40; s.fill[1] = 250; s.fill[2] = 90;
	s.ratio = 90; s.interplay = 200; s.jitter = 50;
	return s;
}

static Tuning tuningB() {
	Tuning t;
	t.setPair(0, 1, 0);
	t.ksh[3][1] = 150;
	t.densityScale[3] = 200;
	t.strictKs = 10;
	return t;
}

// One bar at 4 PPQN: 16 ticks, the trigger and accent bits per sixteenth
struct Bar {
	uint8_t trig[16], acc[16];
	bool operator==(const Bar& o) const {
		return !std::memcmp(trig, o.trig, 16) && !std::memcmp(acc, o.acc, 16);
	}
};

static Bar playBar(Engine& e, const Settings& s) {
	Bar b;
	for (int k = 0; k < 16; k++) {
		StepOutput o = e.tick(s, 6);
		b.trig[k] = o.triggers;
		b.acc[k] = o.accents;
	}
	return b;
}

// 1. Frozen, every setting, the Tuning, Chaos and JITTER changing: every bar
// repeats the frozen one. The latched state is the settings at freezing.
static void frozenRepeats() {
	for (bool euclid : {false, true}) {
		Engine e, twin;   // twin: the latched settings, live, never frozen
		Settings a = settingsA(), b = settingsB();
		a.euclidean = euclid;
		b.euclidean = !euclid;
		if (euclid)
			a.jitter = 0;   // the twin would draw anew every bar
		playBar(e, a);
		playBar(twin, a);
		e.pressFreeze(a);
		check(e.frozen() && !e.unfreezePending(), "frozen after a press", euclid);
		Bar first = playBar(e, a);
		playBar(twin, a);
		for (int bar = 0; bar < 6; bar++) {
			Settings live = bar & 1 ? b : a;
			live.chaos = uint8_t(37 * bar);
			live.jitter = uint8_t(bar * 20);
			e.setTuning(bar & 1 ? tuningB() : Tuning());
			Bar got = playBar(e, live);
			Bar want = playBar(twin, a);
			if (euclid)
				// Euclidean lengths keep cycling, so bars needn't repeat; they
				// are what the latched lengths and fills play live (no draws)
				check(got == want, "frozen euclidean = latched live", bar);
			else
				check(got == first, "frozen bar repeats", bar);
		}
	}
	// Euclidean: frozen plays exactly what the latched settings play live
	Engine frozen, live;
	Settings a = settingsA(), b = settingsB();
	a.euclidean = true;
	a.jitter = 0;
	frozen.pressFreeze(a);
	for (int t = 0; t < 5 * 16; t++) {
		StepOutput f = frozen.tick(t % 3 ? b : a, 6);
		StepOutput l = live.tick(a, 6);
		check(f.triggers == l.triggers && f.accents == l.accents, "frozen euclidean = latched live", t);
	}
}

// 2. Wait off: the very next step plays the live settings
static void unfreezeNow() {
	Settings a = settingsA(), b = settingsB();
	a.chaos = b.chaos = 0;
	a.jitter = b.jitter = 0;
	Engine e, ref;
	e.setWaitForBar(false);
	e.pressFreeze(a);
	for (int k = 0; k < 7; k++) {
		e.tick(b, 6);
		ref.tick(b, 6);
	}
	e.pressFreeze(b);
	check(!e.frozen(), "wait off: unfrozen at once");
	// No Chaos or JITTER, so the draws don't matter: live from this step on
	for (int k = 7; k < 40; k++) {
		StepOutput o = e.tick(b, 6), r = ref.tick(b, 6);
		check(o.triggers == r.triggers && o.accents == r.accents, "wait off: next step is live", k);
	}
}

// 3. Wait on: frozen until the bar start, live from step 0; reset releases too
static void unfreezeAtBar() {
	Settings a = settingsA(), b = settingsB();
	Engine e;
	e.pressFreeze(a);
	Bar frozenBar = playBar(e, b);
	for (int k = 0; k < 5; k++)
		e.tick(b, 6);
	e.pressFreeze(b);
	check(e.frozen() && e.unfreezePending(), "wait on: pending");
	for (int k = 5; k < 16; k++) {
		StepOutput o = e.tick(b, 6);
		check(o.triggers == frozenBar.trig[k] && o.accents == frozenBar.acc[k], "pending: rest of bar frozen", k);
	}
	check(e.unfreezePending(), "still pending before step 0");
	// From step 0: exactly an engine that never froze and always had the live
	// settings (same seeds, same ticks), its draws included (b has Chaos and
	// JITTER, so the bar depends on them)
	Engine never;
	for (int k = 0; k < 32; k++)
		never.tick(b, 6);
	for (int bar = 0; bar < 2; bar++)
		for (int k = 0; k < 16; k++) {
			StepOutput o = e.tick(b, 6), n = never.tick(b, 6);
			if (bar == 0 && k == 0)
				check(!e.frozen() && !e.unfreezePending(), "live at step 0");
			check(o.triggers == n.triggers && o.accents == n.accents, "live from step 0 = never frozen", bar, k);
		}

	// Reset during a pending unfreeze releases it
	Engine r;
	r.pressFreeze(a);
	for (int k = 0; k < 6; k++)
		r.tick(b, 6);
	r.pressFreeze(b);
	r.reset();
	check(!r.frozen(), "reset releases a pending unfreeze");
	// After the release the engine plays live settings with fresh draws:
	// with no Chaos or JITTER that's a twin that never froze
	Settings c = settingsB();
	c.chaos = 0;
	c.jitter = 0;
	Engine twin;
	twin.reset();
	for (int k = 0; k < 32; k++) {
		StepOutput o = r.tick(c, 6), t = twin.tick(c, 6);
		check(o.triggers == t.triggers && o.accents == t.accents, "after reset: live", k);
	}
}

// 4. A second press while pending cancels: still frozen through bar starts
static void cancelPending() {
	Settings a = settingsA(), b = settingsB();
	Engine e;
	e.pressFreeze(a);
	Bar first = playBar(e, b);
	for (int k = 0; k < 3; k++)
		e.tick(b, 6);
	e.pressFreeze(b);
	e.pressFreeze(b);
	check(e.frozen() && !e.unfreezePending(), "cancelled: frozen, nothing pending");
	for (int k = 3; k < 16; k++)
		e.tick(b, 6);
	for (int bar = 0; bar < 3; bar++)
		check(playBar(e, b) == first, "cancelled: still frozen", bar);
}

// 5. Preview matches playback while frozen, with other live settings given
static void previewFrozen() {
	for (bool euclid : {false, true}) {
		Settings a = settingsA(), b = settingsB();
		a.euclidean = euclid;
		Engine e;
		playBar(e, a);
		e.pressFreeze(a);
		e.setTuning(tuningB());
		for (int k = 0; k < 16; k++)
			e.tick(b, 6);
		Preview p;
		e.preview(b, p);
		for (int k = 0; k < 16; k++) {
			StepOutput o = e.tick(b, 6);
			int step = 2 * k;
			check(o.triggers == p.triggers[step] && o.accents == p.accents[step], "frozen preview = playback", euclid,
			      step);
		}
	}
}

// 6. Frozen for a few bars, then unfrozen at the bar: from there identical to
// an engine that never froze, Chaos and JITTER draws included (the golden and
// parity tests cover the never-frozen values)
static void unfrozenUnchanged() {
	Settings a = settingsA();   // Chaos and JITTER on
	Engine e, ref;
	e.pressFreeze(settingsB());
	for (int k = 0; k < 3 * 16 + 5; k++) {   // frozen bars, then mid-bar
		e.tick(a, 6);
		ref.tick(a, 6);
	}
	e.pressFreeze(a);                         // pending until the bar
	for (int k = 5; k < 16; k++) {
		e.tick(a, 6);
		ref.tick(a, 6);
	}
	for (int k = 0; k < 64; k++) {
		StepOutput o = e.tick(a, 6), r = ref.tick(a, 6);
		check(o.triggers == r.triggers && o.accents == r.accents, "unfrozen = never frozen", k);
	}
}

// Wait-for-bar turned off while an unfreeze is pending: the next tick is live
static void waitOffReleases() {
	Settings a = settingsA(), b = settingsB();
	Engine e, never;
	e.pressFreeze(a);
	for (int k = 0; k < 16 + 6; k++) {
		e.tick(b, 6);
		never.tick(b, 6);
	}
	e.pressFreeze(b);
	check(e.unfreezePending(), "pending before wait off");
	e.setWaitForBar(false);
	for (int k = 6; k < 16 + 16; k++) {
		StepOutput o = e.tick(b, 6), n = never.tick(b, 6);
		if (k == 6)
			check(!e.frozen(), "wait off releases at the next tick");
		check(o.triggers == n.triggers && o.accents == n.accents, "wait off: live = never frozen", k);
	}
}

int main() {
	frozenRepeats();
	unfreezeNow();
	unfreezeAtBar();
	cancelPending();
	previewFrozen();
	unfrozenUnchanged();
	waitOffReleases();
	if (failures) {
		std::printf("test_freeze: %d failures\n", failures);
		return 1;
	}
	std::printf("test_freeze: all passed\n");
	return 0;
}
