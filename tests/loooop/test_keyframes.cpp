// Frames: the keyframe bank, SELECT, GLIDE, and the engine's recall fade.
#include "../../src/loooop/Keyframes.hpp"
#include <cstdio>
#include <cmath>
#include <numbers>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}

static Keyframe frame(float v, int heads = 4) {
	Keyframe f;
	f.heads = heads;
	f.values.fill(v);
	return f;
}

static void testBank() {
	KeyframeBank b;
	check(!b.select(0) && !b.step(1) && !b.remove(), "an empty bank does nothing");
	for (int i = 0; i < 4; ++i)
		b.save(frame(i));
	check(b.count() == 4 && b.current() == 3, "save adds at the end and makes it current");
	b.step(1);
	check(b.current() == 0, "next wraps");
	b.step(-1);
	check(b.current() == 3, "previous wraps");
	b.select(1);
	b.remove();
	check(b.count() == 3 && b.current() == 1 && b.frame(1).values[0] == 2, "after a delete the next one takes its number");
	b.select(2);
	b.remove();
	check(b.count() == 2 && b.current() == 1, "deleting the last one goes back one");
	b.select(50);
	check(b.current() == 1, "select stops at the last one");
	b.save(frame(5));
	b.remove(), b.remove(), b.remove();
	check(b.count() == 0 && b.current() == -1, "deleting them all leaves none current");
	while (b.save(frame(1))) {}
	check(b.count() == KeyframeBank::kMax, "a full bank refuses more");
}

static void testUndoDelete() {
	KeyframeBank b;
	for (int i = 0; i < 4; ++i)
		b.save(frame(i));
	auto holds = [&](std::initializer_list<float> want) {
		int i = 0;
		bool same = b.count() == int(want.size());
		for (float v : want)
			same = same && b.frame(i++).values[0] == v;
		return same;
	};
	b.select(1);
	b.remove();
	b.save(frame(9));
	check(b.insert(1, frame(1)) && holds({0, 1, 2, 3, 9}) && b.current() == 1,
	      "undoing a delete puts it back in its place, current, and keeps what was saved since");
	b.select(4);
	check(b.removeAt(1, frame(1)) && holds({0, 2, 3, 9}) && b.current() == 1, "redo deletes the same one");
	check(!b.removeAt(1, frame(1)) && !b.removeAt(7, frame(1)) && holds({0, 2, 3, 9}), "but not another in its place");
	b.clear();
	check(b.insert(0, frame(5)) && holds({5}) && b.current() == 0, "the only one comes back");
	check(b.insert(3, frame(6)) && holds({5, 6}) && b.current() == 1, "a place past the end is the end");
	while (b.save(frame(1))) {}
	check(!b.insert(0, frame(7)) && b.frame(0).values[0] == 5, "a full bank has no room for it");
}

static void testReplace() {
	KeyframeBank b;
	check(!b.replace(0, frame(0), frame(9)) && !b.replace(-1, frame(0), frame(9)) && b.count() == 0, "SAVE with no keyframes does nothing");
	for (int i = 0; i < 3; ++i)
		b.save(frame(i));
	check(b.replace(1, frame(1), frame(9)) && b.frame(0).values[0] == 0 && b.frame(1).values[0] == 9 && b.frame(2).values[0] == 2
	      && b.count() == 3 && b.current() == 2, "SAVE changes one keyframe and nothing else");
	check(b.replace(1, frame(9), frame(1)) && b.frame(1).values[0] == 1, "and undoing it puts the old one back");
	check(!b.replace(1, frame(9), frame(5)) && b.frame(1).values[0] == 1, "but not over another in its place");
}

static void testBanks() {
	KeyframeBanks b;
	check(b.serves(1) && !b.serves(0), "no module is no kind");
	b.serve(4);
	b.active().save(frame(1)), b.active().save(frame(2)), b.active().select(0);
	b.serve(kFromParticules);
	check(b.active().count() == 0 && b.active().current() == -1, "another kind of module starts with none");
	b.active().save(frame(3, kFromParticules));
	b.serve(0);
	check(b.active().count() == 1, "with nothing attached the list stays");
	b.serve(1);
	check(b.active().count() == 0, "Lop's are apart from Loooop's");
	b.serve(4);
	check(b.active().count() == 2 && b.active().current() == 0, "and back, its own return with the current one");
	b.active().clear();
	check(b.of(kFromParticules)->count() == 1 && !b.of(0), "clearing one leaves the others");
}

static void testMatches() {
	Keyframe a = frame(0.5f), b = a;
	b.values[Keyframe::index(2, KF_LEVEL)] = 0.7f;
	check(a.matches(a, kAllKnobs) && !a.matches(b, kAllKnobs), "an edited knob shows");
	check(a.matches(b, kAllKnobs & ~(1 << KF_LEVEL)), "an excluded knob doesn't");
	Keyframe lop = frame(0.5f, 1);
	check(lop.has(0, KF_JITTER) && !lop.has(0, KF_PAN) && !lop.has(1, KF_SIZE), "one head has four knobs");
	check(lop.matches(b, kAllKnobs), "only shared knobs are compared");
}

static void testSelector() {
	NumberSelector s(KeyframeBank::kMax);
	s.prime(6.f, 0.f);
	check(!s.process(6.f, 0.f) && s.number() == 6, "a patch's saved SELECT recalls nothing");
	check(!s.process(7.f, 0.f) && s.process(7.f, 0.f) && s.number() == 7, "a new number needs two readings");
	check(!s.process(7.f, 0.f), "and counts once");
	bool any = false;
	for (int i = 0; i < 100; ++i)
		any |= s.process(7.f, (0.5f + (i & 1 ? 0.05f : -0.05f)) / 12.f);
	check(!any, "noise halfway between two doesn't flicker");
	any = false;
	for (int i = 1; i < 8; ++i)
		any |= s.process(0.f, float(i) * 3.f / 12.f);
	check(!any, "a voltage on the move recalls nothing");
	check(s.process(0.f, 21.f / 12.f) && s.number() == 21, "until it settles");
	s.process(0.f, NAN);
	s.process(0.f, NAN);
	check(s.number() >= 0 && s.number() < KeyframeBank::kMax, "NaN stays in range");

	s.resize(4);
	s.prime(0.f, 0.f);
	s.process(0.f, 3.f / 12.f);
	check(s.process(0.f, 3.f / 12.f) && s.number() == 3, "with four frames, CV reaches the last");
	any = false;
	for (int i = 0; i < 4; ++i)
		any |= s.process(0.f, 10.f / 12.f);
	check(!any && s.number() == 3, "and a voltage past it changes nothing");
	s.process(0.f, 2.f / 12.f);
	check(s.process(0.f, 2.f / 12.f) && s.number() == 2, "coming back counts from the last");
	s.resize(0);
	s.prime(0.f, 1.f);
	check(s.number() == 0 && !s.process(0.f, 2.f) && !s.process(0.f, 2.f), "with no frames there's nothing to pick");

	KeyframeBank b;
	check(b.at(1.f) == 0.f, "an empty bank's knob stays at the first");
	for (int i = 0; i < 4; ++i)
		b.save(frame(i));
	check(b.at(0.f) == 0.f && b.at(1.f) == 3.f && b.at(1.f / 3.f) == 1.f, "a full turn covers the frames there are");
}

static void testGlide() {
	KeyframeGlide g;
	Keyframe now = frame(0.f);
	const Keyframe to = frame(1.f);
	auto set = [&](int h, int k, float v) { now.values[Keyframe::index(h, k)] = v; };
	g.begin(now, to, kAllKnobs & ~(1 << KF_SPEED), 1.f, true);
	for (int i = 0; i < 5; ++i)
		g.step(now, 0.1f, set);
	check(std::fabs(now.values[0] - 0.5f) < 1e-5f && now.values[KF_SPEED] == 0.f, "halfway at half time, excluded knob still");
	now.values[KF_POSITION] = 0.2f;
	for (int i = 0; i < 6; ++i)
		g.step(now, 0.1f, set);
	check(now.values[0] == 1.f && !g.active(), "lands exactly, then stops");
	check(now.values[KF_POSITION] == 0.2f, "a knob turned meanwhile stays put");
}

// Runs a glide in ten steps. Returns the knob's value after each.
static std::array<float, 10> glideKnob(int heads, int i, float from, float to, bool pastEnds, uint32_t* jumps = nullptr) {
	KeyframeGlide g;
	Keyframe now = frame(0.f, heads), target = frame(0.f, heads);
	now.values[i] = from, target.values[i] = to;
	auto set = [&](int h, int k, float v) { now.values[Keyframe::index(h, k)] = v; };
	if (jumps)
		*jumps = 0;
	g.begin(now, target, kFromParticules == heads || kFromRetours == heads ? kAllBeadsKnobs : kAllKnobs, 1.f, pastEnds);
	std::array<float, 10> path{};
	for (float& v : path) {
		g.step(now, 0.1f, set);
		if (jumps)
			*jumps |= g.jumped();
		v = now.values[i];
	}
	g.step(now, 0.1f, set);
	check(now.values[i] == to && !g.active(), "  lands exactly");
	return path;
}

static float closestTo(const std::array<float, 10>& path, float x) {
	float d = 1e9f;
	for (float v : path)
		d = std::min(d, std::fabs(v - x));
	return d;
}

static void testGlidePastEnds() {
	const int speed = Keyframe::index(2, KF_SPEED);
	auto p = glideKnob(4, speed, 1.5f, -1.5f, true);
	check(closestTo(p, 0.f) > 1.4f && std::fabs(p[3] - 1.9f) < 1e-4f && std::fabs(p[6] + 1.8f) < 1e-4f, "1.5x to -1.5x goes past 2x");
	p = glideKnob(4, speed, -1.5f, 1.5f, true);
	check(closestTo(p, 0.f) > 1.4f && std::fabs(p[3] + 1.9f) < 1e-4f, "and the same way back");
	p = glideKnob(4, speed, 1.5f, -1.5f, false);
	check(closestTo(p, 0.f) < 0.01f, "with the setting off, through the stop");
	p = glideKnob(4, speed, 0.5f, -0.5f, true);
	check(closestTo(p, 0.f) < 0.01f && closestTo(p, 2.f) > 1.4f, "0.5x to -0.5x goes through the stop");
	p = glideKnob(4, speed, 1.f, -1.f, true);
	check(closestTo(p, 0.f) < 0.01f, "1x to -1x goes through the stop");
	p = glideKnob(4, speed, 1.04f, -1.03f, true);
	check(closestTo(p, 0.f) < 0.01f, "also from anywhere in the notches");
	p = glideKnob(4, speed, 2.f, 1.f, true);
	check(closestTo(p, -2.f) > 2.9f, "2x to 1x stays on its side");

	p = glideKnob(4, speed, 2.f, -2.f, true);
	bool all = true;
	for (float v : p)
		all &= v == -2.f;
	check(all, "2x to -2x flips at once and stays");
	p = glideKnob(4, speed, 1.9f, -2.f, true);
	check(p[0] > 1.9f && p[8] > 1.9f && p[8] <= 2.f, "1.9x to -2x flips at the end");

	// Before any time has passed, so a restart knows the new direction
	KeyframeGlide g;
	Keyframe now = frame(0.f), to = frame(0.f);
	now.values[speed] = 2.f, to.values[speed] = -1.5f;
	auto set = [&](int h, int k, float v) { now.values[Keyframe::index(h, k)] = v; };
	g.begin(now, to, kAllKnobs, 1.f, true);
	g.step(now, 0.f, set);
	check(now.values[speed] == -2.f && g.active(), "from an end it sets off on the far side");
	g.step(now, 0.5f, set);
	check(std::fabs(now.values[speed] + 1.75f) < 1e-5f, "and carries on from there");

	uint32_t jumps;
	p = glideKnob(kFromParticules, BK_DENSITY, 0.9f, 0.1f, true, &jumps);
	check(closestTo(p, 0.5f) > 0.39f && jumps == 1u << BK_DENSITY, "dense random to dense regular stays dense");
	p = glideKnob(kFromParticules, BK_DENSITY, 0.6f, 0.4f, true, &jumps);
	check(closestTo(p, 0.5f) < 0.01f && jumps == 0, "sparse to sparse goes through none");
	p = glideKnob(kFromParticules, BK_SIZE, 0.9f, -0.9f, true, &jumps);
	check(closestTo(p, 0.f) > 0.89f && jumps == 1u << BK_SIZE, "long to long reversed grains stay long");
	p = glideKnob(kFromRetours, BK_INTERVAL, 0.05f, 0.95f, true, &jumps);
	check(closestTo(p, 0.5f) > 0.44f && jumps == 1u << BK_INTERVAL, "Retours' short intervals stay short");
	p = glideKnob(kFromRetours, BK_FILTER, 0.05f, 0.95f, true, &jumps);
	check(closestTo(p, 0.5f) < 0.06f && jumps == 0, "its filter goes through the middle");

	bool others = true;
	for (int heads : {4, kFromParticules, kFromRetours})
		for (int i = 0; i < (heads == 4 ? kKeyframeValues : int(BK_KNOBS)); ++i) {
			const bool joined = heads == 4 ? i % KF_KNOBS == KF_SPEED : i == BK_DENSITY || (i == BK_SIZE && heads == kFromParticules);
			others &= endsMeet(heads, i) == joined;
		}
	check(others, "only those knobs' ends meet");
}

// A loud sine loop; the largest step between samples around a recall
static float recallStep(bool restart, bool crossfade, float speed, bool glide = false) {
	LoopEngine e(1);
	e.reset(48000.f, 2.f);
	e.setCrossfade(crossfade);
	e.setSmoothJumps(true);
	const float w = 2.f * std::numbers::pi_v<float> * 110.f / 48000.f;
	e.toggleRecord();
	for (int i = 0; i < 48000; ++i)
		e.process(std::sin(w * i));
	e.toggleRecord();
	e.setSize(0, 0.25f);
	e.setPosition(0, 0.2f);
	e.setSpeed(0, speed);
	float last = 0.f, step = 0.f;
	for (int i = 0; i < 6100; ++i)
		last = e.process(0.f);
	for (int n = 0; n < 40; ++n) {
		e.setPosition(0, n & 1 ? 0.2f : 0.713f);
		if (glide)
			e.keepHeadInWindow(0);
		else
			e.recallHead(0, restart);
		for (int i = 0; i < 1237; ++i) {
			const float v = e.process(0.f);
			step = std::max(step, std::fabs(v - last));
			last = v;
		}
	}
	return step;
}

static void testFade() {
	const float smooth = 0.03f;   // the sine's own steepest step is 0.0144
	check(recallStep(true, false, 1.f) > 0.3f, "without crossfade a recall jumps");
	check(recallStep(true, true, 1.f) < smooth, "recall with restart is smooth");
	check(recallStep(false, true, 1.f) < smooth, "recall without restart is smooth");
	check(recallStep(true, true, -1.f) < smooth, "reversed, with restart");
	check(recallStep(false, true, -1.f) < smooth, "reversed, without restart");
	check(recallStep(false, true, 1.f, true) < smooth, "a window gliding off the playhead is smooth");
}

static void testOneShot() {
	LoopEngine e(1);
	e.reset(48000.f, 1.f);
	e.toggleRecord();
	for (int i = 0; i < 9600; ++i)
		e.process(0.5f);
	e.toggleRecord();
	e.process(0.f);
	e.setOneShot(0, true);
	e.recallHead(0, true);
	bool silent = true;
	for (int i = 0; i < 2000; ++i)
		silent &= e.process(0.f) == 0.f;
	check(silent, "a waiting one-shot stays silent");
	e.recallHead(3, true);
	e.keepHeadInWindow(-1);
	check(true, "heads it doesn't have are ignored");
}

int main() {
	testBank();
	testUndoDelete();
	testReplace();
	testBanks();
	testMatches();
	testSelector();
	testGlide();
	testGlidePastEnds();
	testFade();
	testOneShot();
	return failures ? 1 : 0;
}
