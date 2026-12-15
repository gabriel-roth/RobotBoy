// FREEZE per channel (Engine::setChannelFreeze): a held channel repeats what
// it played, the rest stay live and still hear it.
#include "descartes/DescartesEngine.hpp"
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

static Settings randomSettings(std::mt19937& rng, bool euclidean) {
	Settings s;
	s.x = rng(); s.y = rng(); s.chaos = rng();
	for (uint8_t& f : s.fill)
		f = 60 + rng() % 150;
	s.ratio = 100 + rng() % 156;
	s.interplay = rng() % 201;
	s.jitter = rng() % (kJitterMax + 1);
	s.euclidean = euclidean;
	return s;
}

static const int kTicks[2] = {6, 3};   // 4 and 8 PPQN

// Freezing changes nothing by itself: the twin that never froze plays the
// same until the next bar's draws.
static void pressIsSilent() {
	std::mt19937 rng(1);
	for (int n = 0; n < 2000; n++) {
		Settings s = randomSettings(rng, n & 1);
		const int tpc = kTicks[n >> 1 & 1], perBar = 96 / tpc;
		Engine e;
		e.seed(n + 1, n + 9);
		int at = 2 * perBar + 1 + rng() % (perBar - 2);
		for (int t = 0; t < at; t++)
			e.tick(s, tpc);
		Engine twin = e;
		uint8_t mask = rng() & 0x7F;
		for (int c = 0; c < kNumChannels; c++)
			if (mask >> c & 1)
				e.setChannelFreeze(c, true, s);
		check(e.heldChannels() == mask, "held mask", n);
		Preview p, q;
		e.preview(s, p);
		twin.preview(s, q);
		for (int k = 0; k < 32; k++)
			check(p.triggers[k] == q.triggers[k] && p.accents[k] == q.accents[k], "preview unchanged", n, k);
		for (int t = at; t < 3 * perBar; t++) {
			StepOutput a = e.tick(s, tpc), b = twin.tick(s, tpc);
			check(a.triggers == b.triggers && a.accents == b.accents, "press changes nothing", n, t);
		}
	}
}

// With nothing else changing, every Euclidean channel held plays on exactly
// as if it weren't, INTERPLAY's dropped hits included (JITTER 0: no draws).
static void heldLoopsRunOn() {
	std::mt19937 rng(8);
	int yields = 0;
	for (int n = 0; n < 300; n++) {
		Settings s = randomSettings(rng, true), other = randomSettings(rng, n & 1);
		s.jitter = 0;
		s.interplay = 200;
		Engine e;
		for (int t = 0; t < int(rng() % 90); t++)
			e.tick(s, 3);
		Engine twin = e;
		for (int c = 0; c < kNumChannels; c++) {
			e.setChannelFreeze(c, true, s);
			yields += e.heldChannel(c).yield != 0;
		}
		for (int t = 0; t < 400; t++) {
			StepOutput a = e.tick(other, 3), b = twin.tick(s, 3);
			check(a.triggers == b.triggers && a.accents == b.accents, "held loops run on", n, t);
		}
	}
	check(yields > 0, "some hits give way", yields);
}

// Held, a channel repeats whatever the settings, mode, Chaos and JITTER do.
static void heldRepeats() {
	std::mt19937 rng(2);
	for (int n = 0; n < 300; n++) {
		const bool euclidean = n & 1;
		Settings s = randomSettings(rng, euclidean);
		Engine e;
		for (int t = 0; t < 40; t++)
			e.tick(s, 6);
		Engine ref = e;   // all channels held, settings still
		const int c = rng() % kNumChannels;
		e.setChannelFreeze(c, true, s);
		ref.setChannelFreeze(c, true, s);
		for (int t = 0; t < 200; t++) {
			if (t % 13 == 0)
				s = randomSettings(rng, rng() & 1);
			StepOutput a = e.tick(s, 6), b = ref.tick(Settings(), 6);
			check(((a.triggers ^ b.triggers) >> c & 1) == 0 && ((a.accents ^ b.accents) >> c & 1) == 0, "held repeats", n, t);
			Preview p;
			e.preview(s, p);
			Engine f = e;
			StepOutput next = f.tick(s, 6);
			if (f.lastStep() != 0)   // a new bar draws anew
				check(p.triggers[f.lastStep()] == next.triggers && p.accents[f.lastStep()] == next.accents,
				      "preview = playback", n, t);
		}
	}
}

// Live percussion hears a held kick: the same as if the kick played live.
static void othersHear() {
	Settings a, b;
	a.ratio = b.ratio = 200;
	a.fill[0] = 200;
	b.fill[0] = 200;
	b.x = 20;
	Engine held, live;
	held.setChannelFreeze(0, true, a);
	int differs = 0;
	for (int t = 0; t < 64; t++) {
		StepOutput h = held.tick(b, 6), l = live.tick(b, 6);
		differs += (h.triggers & 0x78) != (l.triggers & 0x78);
	}
	check(differs > 0, "percussion reacts to the held kick");

	// Euclidean: percussion stays in a held kick's rests, and out of a held BELL
	std::mt19937 rng(4);
	for (int n = 0; n < 200; n++) {
		Settings s = randomSettings(rng, true);
		s.interplay = 100;
		Engine e;
		for (int t = 0; t < 21; t++)
			e.tick(s, 6);
		e.setChannelFreeze(n & 1 ? 0 : 3 + kBell, true, s);
		uint8_t x = s.x;
		for (int t = 0; t < 100; t++) {
			Settings r = randomSettings(rng, true);
			r.interplay = 100;
			if (!(n & 1))
				r.x = x;   // BELL is held at the kick's length
			uint8_t o = e.tick(r, 6).triggers;
			if (n & 1)
				check(!((o & 1) && (o & 0x30)), "rests of the held kick", n, t);
			else
				check((o & 0x30) != 0x30, "HAND LO leaves the held BELL room", n, t);
		}
	}
}

// Release: at the bar with wait on, at once with it off; freezing again while
// pending cancels; reset releases. Then exactly an engine that never froze.
static void release() {
	std::mt19937 rng(5);
	for (int n = 0; n < 200; n++) {
		Settings s = randomSettings(rng, n & 1);
		Engine e;
		Engine never;
		const bool wait = n & 2;
		e.setWaitForBar(wait);
		auto both = [&](int count, bool same) {
			for (int t = 0; t < count; t++) {
				StepOutput a = e.tick(s, 6), b = never.tick(s, 6);
				if (same)
					check(a.triggers == b.triggers && a.accents == b.accents, "released = never froze", n, t);
			}
		};
		both(20, true);
		e.setChannelFreeze(1, true, s);
		e.setChannelFreeze(5, true, s);
		both(16, false);
		e.setChannelFreeze(1, false, s);
		e.setChannelFreeze(5, false, s);
		if (wait) {
			check(e.releasingChannels() == 0x22, "pending", e.releasingChannels());
			e.setChannelFreeze(5, true, s);
			check(e.releasingChannels() == 0x02, "cancelled", e.releasingChannels());
			both(12, false);
			check(e.heldChannels() == 0x22, "held to the bar's end");
			both(1, false);
			check(e.heldChannels() == 0x20, "released at the bar");
			e.setChannelFreeze(5, false, s);
			e.reset();
			never.reset();
		}
		check(e.heldChannels() == 0, "released", e.heldChannels());
		both(40, true);
	}
}

// Under the main FREEZE nothing changes: a release waits for it.
static void underMainFreeze() {
	std::mt19937 rng(6);
	for (bool wait : {false, true}) {
		Settings s = randomSettings(rng, false);
		Engine e;
		e.setWaitForBar(wait);
		for (int t = 0; t < 16; t++)
			e.tick(s, 6);
		e.setChannelFreeze(0, true, s);
		Settings b = randomSettings(rng, false);
		e.tick(b, 6);
		e.pressFreeze(b);
		for (int t = 1; t < 16; t++)
			e.tick(b, 6);
		uint8_t bar[16];
		for (int k = 0; k < 16; k++)
			bar[k] = e.tick(s, 6).triggers;
		e.setChannelFreeze(0, false, s);
		e.setChannelFreeze(4, true, s);
		for (int t = 0; t < 48; t++)
			check(e.tick(s, 6).triggers == bar[t % 16], "main freeze holds", wait, t);
		check(e.heldChannels() == 0x11, "release waits");
		e.pressFreeze(s);
		e.tick(s, 6);
		check(!e.frozen() && e.heldChannels() == 0x10, "both released", wait, e.heldChannels());
	}
}

// Saved and restored, a channel plays its pattern from the first step; bad
// values are dropped.
static void restore() {
	std::mt19937 rng(7);
	for (int n = 0; n < 200; n++) {
		Settings s = randomSettings(rng, n & 1);
		Engine e;
		for (int t = 0; t < 23; t++)
			e.tick(s, 6);
		for (int c = 0; c < kNumChannels; c++)
			e.setChannelFreeze(c, true, s);
		Engine r;
		for (int c = 0; c < kNumChannels; c++)
			r.restoreChannel(c, e.heldChannel(c));
		e.reset();
		for (int t = 0; t < 100; t++) {
			StepOutput a = e.tick(s, 3), b = r.tick(Settings(), 3);
			check(a.triggers == b.triggers && a.accents == b.accents, "restored", n, t);
		}
	}
	HeldChannel bad;
	bad.held = bad.euclidean = true;
	for (int v : {0, 33}) {
		bad.length = v;
		Engine e;
		e.restoreChannel(2, bad);
		check(e.heldChannels() == 0, "bad length dropped", v);
	}
}

int main() {
	pressIsSilent();
	heldLoopsRunOn();
	heldRepeats();
	othersHear();
	release();
	underMainFreeze();
	restore();
	std::printf(failures ? "test_channel_freeze: %d failures\n" : "test_channel_freeze: all passed\n", failures);
	return failures != 0;
}
