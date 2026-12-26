// Tape: the transport, SELECT, and the button click.
#include "../../src/loooop/TapeMachine.hpp"
#include <cstdio>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}
static bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
static void run(TapeTransport& t, float seconds, float inertia = 1.f, bool fast = false) {
	for (int i = int(seconds * 1000.f + 0.5f); i > 0; --i)
		t.advance(0.001f, inertia, fast);
}

static void testTransport() {
	TapeTransport t;
	run(t, 0.1f);
	check(t.playing() && t.speed() == 1.f, "starts playing at normal speed");
	check(t.play(false) && !t.play(false), "pausing twice counts once");
	run(t, 0.5f);
	check(near(t.speed(), 0.5f), "half stopped after half the inertia");
	run(t, 0.6f);
	check(t.speed() == 0.f, "then stops exactly");
	t.choose(5);
	run(t, 1.f);
	check(t.speed() == 0.f, "a speed chosen while paused waits");
	t.reverse();
	run(t, 1.f);
	check(t.speed() == 0.f && !t.playing() && t.choice() == 0, "reversing a paused tape doesn't start it");
	t.play(true);
	run(t, 0.5f);
	check(near(t.speed(), -1.f), "and plays backward from play");
	t.reverse();
	check(near(t.speed(), 1.f), "reverse is immediate");
	run(t, 0.6f);
	check(t.speed() == 2.f, "and carries on to its speed");
	run(t, 1.1f, 1.f, true);
	check(t.speed() == 4.f, "superfast");
	t.reverse();
	run(t, 0.1f, 1.f, true);
	check(t.speed() == -4.f, "reverse keeps superfast");
	t.play(false);
	t.hold(3.f);
	t.advance(0.001f, 1.f, false);
	run(t, 1.1f);
	check(t.speed() == 0.f, "a paused tape stops again after the hand lets go");
	t.choose(4), t.play(true), t.settle(false);
	check(t.speed() == 1.f, "a saved tape opens up to speed");
}

static void testSteps() {
	TapeTransport t;
	t.choose(5);
	t.step(1);
	check(t.choice() == 0, "next wraps");
	t.step(-1);
	check(t.choice() == 5, "previous wraps");
	t.choose(99);
	check(t.choice() == 5, "a choice stays in range");
	bool same = false, seen[kTapeSpeeds] = {};
	for (uint32_t r = 0; r < 64; ++r) {
		t.choose(2);
		same |= !t.random(r << 26);
		seen[t.choice()] = true;
	}
	check(!same && seen[0] && seen[1] && seen[3] && seen[4] && seen[5], "random reaches every other speed");
}

static void testSelect() {
	NumberSelector s(kTapeSpeeds);
	s.prime(0.f, 0.f);
	check(!s.process(0.f, 0.f), "a voltage already there does nothing");
	s.forget();
	check(!s.process(0.f, 0.f) && s.process(0.f, 0.f) && s.number() == 0, "patching in 0 V picks the first speed");
	check(!s.process(0.f, 0.f), "and then leaves it alone");
	s.process(0.f, 5.f / 12.f);
	check(s.process(0.f, 5.f / 12.f) && s.number() == 5, "a semitone per speed");
	check(!s.process(0.f, 3.f) && !s.process(0.f, 3.f), "above the last speed stays on it");
}

static void testClick() {
	TapeClick c;
	check(c.next() == 0.f, "silent until fired");
	c.fire(48000.f);
	float peak = 0.f, end = 0.f;
	for (int i = 0; i < 1900; ++i) {
		end = c.next();
		peak = std::max(peak, std::fabs(end));
	}
	check(peak > 0.4f && peak <= 1.f, "loud enough, never over");
	check(std::fabs(end) < 0.01f, "has died away before it's cut off");
	for (int i = 0; i < 100; ++i)
		end = c.next();
	check(end == 0.f, "then silent");
	check(tapeGain(0.f) == 0.f && tapeGain(-1.f) == 1.f && tapeGain(0.5f) == 1.f, "gain: silent at rest, full at speed either way");
}

int main() {
	testTransport();
	testSteps();
	testSelect();
	testClick();
	return failures ? 1 : 0;
}
