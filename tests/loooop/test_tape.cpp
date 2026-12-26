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
static void run(TapeTransport& t, float seconds, float inertia = 1.f) {
	for (int i = int(seconds * 1000.f + 0.5f); i > 0; --i)
		t.advance(0.001f, inertia);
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
	t.choose(6);
	run(t, 1.f);
	check(t.speed() == 0.f, "a speed chosen while paused waits");
	t.reverse();
	run(t, 1.f);
	check(t.speed() == 0.f && !t.playing() && t.choice() == 1, "reversing a paused tape doesn't start it");
	t.play(true);
	run(t, 0.5f);
	check(near(t.speed(), -1.f), "and plays backward from play");
	t.reverse();
	check(near(t.speed(), 1.f), "reverse is immediate");
	run(t, 0.6f);
	check(t.speed() == 2.f, "and carries on to its speed");
	t.choose(7);
	run(t, 1.1f);
	check(t.speed() == 4.f, "superfast");
	t.reverse();
	run(t, 0.1f);
	check(t.speed() == -4.f, "reverse keeps superfast");
	t.play(false);
	t.hold(3.f);
	t.advance(0.001f, 1.f);
	run(t, 1.1f);
	check(t.speed() == 0.f, "a paused tape stops again after the hand lets go");
	t.choose(5), t.play(true), t.settle();
	check(t.speed() == 1.f, "a saved tape opens up to speed");
}

static void testSelect() {
	auto at = [](int range, float v, bool fast) { return tapeSelectPosition(range, v, fast); };
	check(near(at(kSelectSemitones, 0.f, false), 1.f) && near(at(kSelectSemitones, 5.f / 12.f, false), 6.f), "semitones: -2x at 0 V, 2x five up");
	check(near(at(kSelectSemitones, 0.f, true), 0.f) && near(at(kSelectSemitones, 7.f / 12.f, true), 7.f), "semitones, superfast: -4x at 0 V, 4x seven up");
	const struct { int range; float lo, hi; } ranges[] = {
		{kSelectBipolar5, -5.f, 5.f}, {kSelectBipolar10, -10.f, 10.f}, {kSelectUnipolar5, 0.f, 5.f}, {kSelectUnipolar10, 0.f, 10.f}};
	bool ends = true, inside = true;
	for (auto& r : ranges)
		for (bool fast : {false, true}) {
			ends &= near(at(r.range, r.lo, fast), tapeFirst(fast)) && near(at(r.range, r.hi, fast), tapeLast(fast));
			inside &= at(r.range, r.lo - 9.f, fast) == tapeFirst(fast) && at(r.range, r.hi + 9.f, fast) == tapeLast(fast);
		}
	check(ends, "each range covers every speed");
	check(inside, "and stops at its ends");
	NumberSelector s(kTapeSpeeds);
	s.prime(1.f, 0.f);
	check(!s.process(1.f, 0.f), "a voltage already there does nothing");
	s.forget();
	check(!s.process(1.f, 0.f) && s.process(1.f, 0.f) && s.number() == 1, "patching in 0 V picks the first speed");
	check(!s.process(1.f, 0.f), "and then leaves it alone");
}

// Turns the knob by `by` over `seconds`, then waits; how far the tape moved
static float pull(TapeScrub& s, float& knob, float by, float seconds, float& top, bool& held) {
	const float dt = 32.f / 48000.f, start = knob;
	const int n = std::max(1, int(seconds / dt));
	float moved = 0.f;
	top = 0.f;
	for (int i = 1; i <= n + 750; ++i) {   // then half a second
		knob = start + by * std::min(1.f, float(i) / n);
		held = s.process(knob, dt);
		if (held) {
			moved += s.speed() * dt;
			top = std::max(top, std::fabs(s.speed()));
		}
	}
	return moved;
}

static void testScrub() {
	const float dt = 32.f / 48000.f;
	TapeScrub s;
	float knob = 0.3f, top;
	bool held;
	s.prime(knob);
	check(!s.process(knob, dt), "a knob at rest leaves the tape alone");
	bool any = false;
	for (int i = 0; i < 5000; ++i)
		any |= s.process(knob + (i % 3 - 1) * 0.0015f, dt);
	check(!any, "and so does noise");
	check(std::fabs(pull(s, knob, 0.5f, 1.f, top, held) - 1.f) < 0.03f && std::fabs(top - 1.f) < 0.15f && !held, "half a turn in a second: a second of tape at normal speed, then lets go");
	check(std::fabs(pull(s, knob, -0.5f, 0.5f, top, held) + 1.f) < 0.03f && std::fabs(top - 2.f) < 0.3f && !held, "back twice as fast");
	check(std::fabs(pull(s, knob, 0.7f, 0.f, top, held) - 1.4f) < 0.03f && top <= TapeScrub::kMaxSpeed && !held, "a jump stays within the top speed");
	TapeTransport t;
	t.play(false);
	t.settle();
	t.hold(1.5f);
	for (int i = 0; i < 1000; ++i)
		t.advance(dt, 0.5f);
	check(t.speed() == 0.f, "a paused tape comes to rest again");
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
	testSelect();
	testScrub();
	testClick();
	return failures ? 1 : 0;
}
