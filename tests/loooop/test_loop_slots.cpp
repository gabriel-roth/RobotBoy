// LoopEngine playing loops from outside: Reels' slots
#include "../../src/loooop/dsp/LoopEngine.hpp"
#include <cmath>
#include <cstdio>
#include <vector>

using loooop::LoopSlot;
using loooop::LoopTake;
using Arrive = LoopEngine::Arrive;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}
static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

constexpr size_t kLimit = 100000000;

// Holds `level` throughout, so a glance at the output tells which loop plays
static LoopSlot* flat(size_t n, float level, int channels = 2) {
	LoopSlot* s = LoopSlot::make(n, channels, kLimit);
	s->scale = level / 32767.f;
	for (size_t i = 0; i < n * channels; i++)
		s->samples[i] = 32767;
	return s;
}
// Rises from 0 by 1 a sample on the left, falls on the right
static LoopSlot* ramp(size_t n) {
	LoopSlot* s = LoopSlot::make(n, 2, kLimit);
	s->scale = 1.f;
	for (size_t i = 0; i < n; i++) {
		s->samples[2 * i] = int16_t(i);
		s->samples[2 * i + 1] = int16_t(-int(i));
	}
	return s;
}

struct Rig {
	LoopEngine e{1};
	std::array<LoopEngine::HeadOut, 4> out;
	explicit Rig(float rate = 10.f, float seconds = 1000.f) {
		e.reset(rate, seconds);
		e.setSmoothJumps(true);
	}
	LoopEngine::HeadOut step(float in = 0.f) {
		e.process(in, in, out);
		return out[0];
	}
	void run(int n, float in = 0.f) {
		while (n--)
			step(in);
	}
	void record(int n, float level) {
		e.toggleRecord();
		run(n, level);
		e.toggleRecord();
	}
};

static void playing() {
	Rig r;
	r.record(50, 0.5f);
	r.e.playSlot(ramp(40), Arrive::Restart);
	bool right = true;
	for (int lap = 0; lap < 2; lap++)
		for (int i = 0; i < 40; i++) {
			const auto o = r.step();
			right &= near(o.l, float(i)) && near(o.r, float(-i));
		}
	check(right, "a slot plays from its start, sample for sample, and loops");
	check(r.e.loopLength() == 40 && r.e.takeLength() == 50, "its length is the loop's, the recording keeps its own");
	check(r.e.displaySnapshot().outlined && r.e.displaySnapshot().loopLen == 40, "the display draws the outline");
	r.e.playLive(Arrive::Restart);
	check(near(r.step().l, 0.5f), "the recording is back untouched");
	check(!r.e.displaySnapshot().outlined, "and drawn from its samples");

	Rig m;
	LoopSlot* mono = flat(20, 0.25f, 1);
	m.e.playSlot(mono, Arrive::Restart);
	const auto o = m.step();
	check(near(o.l, 0.25f) && near(o.r, 0.25f), "a mono slot plays on both sides, with no recording either");
	m.e.playLive(Arrive::Restart);
	check(m.step().l == 0.f && !m.e.hasLoop(), "an empty recording is silent");
}

static void arriving() {
	Rig r;
	r.e.playSlot(ramp(100), Arrive::Restart);
	r.run(30);
	r.e.playSlot(ramp(200), Arrive::Keep);
	check(near(r.step().l, 60.f), "Keep: the same place in proportion");
	r.e.playSlot(flat(100, 0.5f), Arrive::Wait);
	bool waited = true;
	for (int i = 61; i < 200; i++)
		waited &= near(r.step().l, float(i));
	check(waited && r.e.waitingSlot() != LoopEngine::kNoSlot, "Wait: plays to the end first");
	check(near(r.step().l, 0.5f) && r.e.waitingSlot() == LoopEngine::kNoSlot, "then switches on the beat");
	r.e.setSpeed(0, 0.f);
	r.e.playSlot(flat(100, 0.9f), Arrive::Wait);
	check(near(r.step().l, 0.9f), "Wait: at once when playhead 1 stands still");
	r.e.setSpeed(0, -1.f);
	r.e.playSlot(ramp(50), Arrive::Restart);
	check(near(r.step().l, 49.f), "backward, it starts at the end");
	r.e.playSlot(flat(50, 0.3f), Arrive::Wait);
	r.run(48);
	check(near(r.step().l, 0.f) && near(r.step().l, 0.3f), "and waits for the start");

	// At a real rate, with the seam crossfade: no click, and the new loop's
	// first sample falls where the old one's next pass would have begun
	Rig s(48000.f, 2.f);
	s.e.playSlot(flat(4800, 0.8f), Arrive::Restart);
	s.run(1000);
	s.e.playSlot(flat(4800, -0.8f), Arrive::Wait);
	int at = -1;
	float last = s.step().l, step = 0.f;
	for (int i = 1002; i <= 6000; i++) {
		const float v = s.step().l;
		if (at < 0 && s.e.waitingSlot() == LoopEngine::kNoSlot)
			at = i;
		step = std::max(step, std::fabs(v - last));
		last = v;
	}
	check(at > 4800 - 245 && at < 4800 - 235, "Wait: the switch takes the place of the seam's crossfade");
	check(near(last, -0.8f) && step < 0.02f, "and fades over 5 ms");
	s.e.playLive(Arrive::Restart);
	step = 0.f;
	for (int i = 0; i < 500; i++) {
		const float v = s.step().l;
		step = std::max(step, std::fabs(v - last));
		last = v;
	}
	check(last == 0.f && step < 0.02f, "so does going to silence");
}

static void recording() {
	Rig r;
	r.e.toggleRecord();
	r.run(5, 1.f);
	r.e.playSlot(flat(30, 0.5f), Arrive::Restart);
	r.run(5, 1.f);
	check(r.e.isRecording() && r.e.playingSlot() == 0, "a switch waits for the recording to end");
	r.e.toggleRecord();
	check(near(r.step().l, 0.5f) && r.e.takeLength() == 10, "then happens, with the recording kept");

	// Overdub on a slot longer than one copy step, 48 kHz for the write ramp
	Rig o(48000.f, 2.f);
	o.e.setWriteMode(LoopEngine::WriteMode::Add);
	o.record(1000, 0.9f);
	LoopSlot* slot = flat(20000, 0.25f);
	slot->hold();
	o.e.playSlot(slot, Arrive::Restart);
	o.run(5000);
	const uint32_t version = o.e.takeVersion();
	o.e.toggleRecord();
	check(o.e.isRecording() && o.e.playingSlot() == 0, "Record on a slot starts at once, in the recording");
	bool steady = true;
	for (int i = 0; i < 1000; i++)
		steady &= near(o.step(0.5f).l, 0.25f);
	check(steady, "with no change in the sound while it's being copied");
	o.run(19000 - 1, 0.5f);
	o.e.toggleRecord();
	o.run(300, 0.f);
	check(!o.e.isRecording() && o.e.takeLength() == 20000 && o.e.takeVersion() != version, "it replaces the old recording");
	bool added = true, clean = true;
	for (int i = 300; i < 19000; i++)
		added &= near(o.e.sampleData(0)[i], 0.75f);
	for (int i = 0; i < 40000; i++)
		clean &= slot->samples[i] == 32767;
	check(added, "the overdub is on top of the slot's audio");
	check(clean, "the slot isn't touched");
	slot->release();

	// Stopped, and off to another slot, before the copy is done
	Rig q(48000.f, 2.f);
	q.e.playSlot(ramp(30000), Arrive::Restart);
	q.step();
	q.e.toggleRecord();
	q.run(20);
	q.e.toggleRecord();
	q.run(300);
	q.e.playSlot(flat(100, 0.5f), Arrive::Restart);
	q.run(300);
	check(near(q.step().l, 0.5f), "a short overdub, then another slot while the copy goes on");
	q.run(3000);
	q.e.playLive(Arrive::Restart);
	q.run(300);
	bool whole = true;
	for (int i = 1000; i < 30000; i++)
		whole &= near(q.e.sampleData(0)[i], float(i));
	check(whole && q.e.takeLength() == 30000, "and the copy is whole");

	Rig t(10.f, 5.f);   // room for 50
	t.e.playSlot(flat(60, 0.5f), Arrive::Restart);
	t.step();
	t.e.toggleRecord();
	check(!t.e.isRecording() && t.e.recordRefusals() == 1 && near(t.step().l, 0.5f), "too long to overdub: refused");
	t.e.setOverdub(false);
	t.e.toggleRecord();
	check(!t.e.isRecording() && t.e.recordRefusals() == 1, "Lock is Lock on a slot too");

	Rig c;
	c.record(50, 0.5f);
	c.e.playSlot(flat(30, 0.25f), Arrive::Restart);
	c.step();
	c.e.playSlot(flat(30, 0.35f), Arrive::Wait);
	c.e.clear();
	c.run(100);
	check(!c.e.hasLoop() && c.e.playingSlot() == 0 && c.e.takeLength() == 0, "Clear goes to the recording and empties it");
}

static void saving() {
	Rig r(48000.f, 2.f);
	r.record(3000, 0.5f);
	r.run(700);
	LoopTake* t = LoopTake::make(3000);
	t->hold();
	r.e.copyTake(t);
	r.run(50);
	r.e.toggleRecord();   // an overdub starts partway
	r.run(3000, 0.25f);
	r.e.toggleRecord();
	r.run(200);
	check(t->state == LoopTake::WAITING, "an overdub puts the copy off");
	r.run(600);
	bool same = t->state == LoopTake::DONE && t->length == 3000 && t->version == r.e.takeVersion();
	for (int i = 0; i < 3000 && same; i++)
		same = t->samples[2 * i] == r.e.sampleData(0)[i] && t->samples[2 * i + 1] == r.e.sampleData(1)[i];
	check(same, "then it's copied exactly");
	t->release();

	// Adopting: the sound carries on
	auto slotOf = [&](uint32_t version) {
		LoopSlot* s = LoopSlot::make(3000, 2, kLimit);
		s->scale = 1.f / 32767.f;
		for (int i = 0; i < 6000; i++)
			s->samples[i] = int16_t(std::lround(r.e.sampleData(i & 1)[i / 2] * 32767.f));
		s->takeVersion = version;
		return s;
	};
	check(!r.e.adoptSlot(slotOf(r.e.takeVersion() - 1)) && r.e.takeLength() == 3000, "a copy of an older recording isn't adopted");
	LoopSlot* s = slotOf(r.e.takeVersion());
	const float before = r.e.displaySnapshot().headPos01[0];
	const float v0 = r.step().l;
	check(r.e.adoptSlot(s) && r.e.playingSlot() == s->id && r.e.takeLength() == 0, "the current one is");
	check(near(r.step().l, v0, 0.01f) && std::fabs(r.e.displaySnapshot().headPos01[0] - before) < 0.05f, "and nothing is heard of it");

	LoopTake* small = LoopTake::make(10);
	small->hold();
	r.e.copyTake(small);
	r.step();
	check(small->state == LoopTake::FAILED, "nothing to copy fails");
	small->release();
}

// A recording kept by the patch
static void restoring() {
	Rig r;
	std::vector<float> got;
	r.e.readTake(got);
	check(got.empty(), "no recording to keep");
	LoopSlot* a = ramp(100);
	const uint32_t id = a->id, before = r.e.takeVersion();
	check(r.e.restoreTake(a, 0) && r.e.takeLength() == 100 && r.e.playingSlot() == 0, "a kept recording comes back as the recording");
	check(r.e.takeOrigin() == id && r.e.takeVersion() != before && r.e.framesToCopy() > 0, "and says which it is");
	r.e.readTake(got);
	bool right = got.size() == 200;
	for (int i = 0; right && i < 100; i++) right = near(got[2 * i], float(i)) && near(got[2 * i + 1], float(-i));
	check(right, "it can be read whole while it's still being copied");
	right = true;
	for (int i = 0; i < 250; i++) right &= near(r.step().l, float(i % 100));
	check(right && r.e.framesToCopy() == 0, "it plays from its start all the while");
	check(!r.e.restoreTake(ramp(30), 0) && r.e.takeLength() == 100, "never in place of a recording");
	check(r.e.restoreTake(ramp(50), id) && r.e.takeLength() == 50, "except the same one again, at a new rate");
	const uint32_t second = r.e.takeOrigin();
	r.run(20);
	r.e.toggleRecord(); r.run(5, 0.1f); r.e.toggleRecord(); r.run(2);
	check(r.e.takeOrigin() == 0 && !r.e.restoreTake(ramp(30), second), "and not once it's been recorded on");
	r.e.clear();
	check(!r.e.restoreTake(ramp(30), second) && r.e.takeLength() == 0, "or cleared");
	r.e.playSlot(ramp(40), Arrive::Restart); r.step();
	check(r.e.restoreTake(ramp(60), 0) && r.e.playingSlot() != 0 && r.e.loopLength() == 40 && r.e.takeLength() == 60, "a slot plays on while it comes back");
	r.run(60); r.e.playLive(Arrive::Restart);
	right = true;
	for (int i = 0; i < 60; i++) right &= near(r.step().l, float(i));
	check(right, "and then it's there");
	r.e.clear();
	r.e.toggleRecord(); r.run(7, 0.25f);
	r.e.readTake(got);
	check(got.size() == 14 && got[13] == 0.25f && !r.e.restoreTake(ramp(5), 0), "a first pass can be read as far as it's got");
}

static void owning() {
	loooop::SharedBlock::sweep();
	check(LoopSlot::bytesUsed() == 0, "every slot was freed");
	LoopSlot* a = LoopSlot::make(100, 2, 1000);
	check(a && !LoopSlot::make(200, 2, 1000), "the limit covers all slots together");
	check(!LoopSlot::make(0, 2, 1000) && !LoopSlot::make(SIZE_MAX / 8, 2, 1000), "none for nothing, or for too much");
	{
		LoopEngine e;
		e.reset(48000.f, 1.f);
		a->hold();
		e.playSlot(a, Arrive::Restart);
		a->hold();
		e.setSampleRate(96000.f);
		e.process(0.f);
		check(e.playingSlot() == a->id, "a new sample rate doesn't lose a switch");
		e.playSlot(a, Arrive::Wait);
		a->release();
		loooop::SharedBlock::sweep();
		check(LoopSlot::bytesUsed() == 400, "it lives while the looper plays it");
	}
	check(LoopSlot::bytesUsed() == 0, "and goes with it");
}

int main() {
	playing();
	arriving();
	recording();
	saving();
	restoring();
	owning();
	std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures != 0;
}
