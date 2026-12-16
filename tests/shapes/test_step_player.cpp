// Mockingbird step player: clocks, reset, directions, length, duration scale
#include "shapes/StepPlayer.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

using namespace shapes;

static const double kSr = 48000.0;

static StepSequence makeSeq(int n) {
	StepSequence s;
	s.count = n;
	for (int i = 0; i < n; i++) {
		s.values[i] = (float) i;
		s.durations[i] = 0.1f;
	}
	return s;
}

static PlayerInput base(ClockMode m) {
	PlayerInput in;
	in.clock = m;
	in.sampleTime = 1.0 / kSr;
	return in;
}

// One trigger pulse: a high sample then a low one; returns the step after the edge
static int pulse(StepPlayer& p, const StepSequence& s, PlayerInput in) {
	in.triggerHigh = true;
	int r = p.process(s, in).step;
	in.triggerHigh = false;
	p.process(s, in);
	return r;
}

static void triggerAdvances() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	assert(p.step() == 0);
	int want[] = {1, 2, 3, 0, 1, 2};
	for (int w : want)
		assert(pulse(p, s, in) == w);
	// A held-high gate is one edge
	in.triggerHigh = true;
	p.process(s, in);
	int before = p.step();
	for (int i = 0; i < 100; i++)
		assert(!p.process(s, in).advanced);
	assert(p.step() == before);
}

static void noCableNoAdvance() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = false;
	for (int i = 0; i < 5; i++)
		assert(pulse(p, s, in) == 0);
}

static void triggerResetWaits() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	pulse(p, s, in);
	pulse(p, s, in);
	assert(p.step() == 2);
	in.resetEvent = true;
	PlayerInput lo = in;
	auto o = p.process(s, lo);
	assert(o.step == 2 && !o.advanced);  // waits for a trigger
	in.resetEvent = false;
	in.triggerHigh = true;
	o = p.process(s, in);
	assert(o.step == 0 && o.advanced);
	in.triggerHigh = false;
	p.process(s, in);
	assert(pulse(p, s, in) == 1);
	// Reset and a simultaneous trigger edge: lands on step 0
	in.resetEvent = true;
	in.triggerHigh = true;
	o = p.process(s, in);
	assert(o.step == 0 && o.advanced);
}

static void rewindMovesAtOnce() {
	// A new sequence in TRIG mode: OUT shows step 0 at once without a step beginning,
	// and the first trigger plays step 0 rather than advancing past it
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	pulse(p, s, in);
	pulse(p, s, in);
	assert(p.step() == 2);
	p.rewind();
	auto o = p.process(s, in);
	assert(o.step == 0 && !o.advanced);
	in.triggerHigh = true;
	o = p.process(s, in);
	assert(o.step == 0 && o.advanced);
	in.triggerHigh = false;
	p.process(s, in);
	assert(pulse(p, s, in) == 1);
}

static StepPlayer::Out pulseOut(StepPlayer& p, const StepSequence& s, PlayerInput in) {
	in.triggerHigh = true;
	auto o = p.process(s, in);
	in.triggerHigh = false;
	p.process(s, in);
	return o;
}

// The steps begun by n clocks, with the clocks that ended a cycle marked by '|' before the step
static std::string eocRun(Direction d, int n, int length = 0, bool oneShot = false) {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = d;
	in.length = length;
	in.oneShot = oneShot;
	std::string r;
	if (oneShot) {
		p.process(s, in);
		in.resetEvent = true;
		p.process(s, in);
		in.resetEvent = false;
	}
	for (int i = 0; i < n; i++) {
		auto o = pulseOut(p, s, in);
		if (o.endOfCycle)
			r += '|';
		r += o.stopped ? '.' : (char) ('1' + o.step);
	}
	return r;
}

static void endOfCycle() {
	// A fresh player starts on step 1, so the first trigger plays step 2; each pass ends as step 1 comes round
	assert(eocRun(Direction::Forward, 9) == "234|1234|12");
	assert(eocRun(Direction::Forward, 5, 3) == "23|123");
	assert(eocRun(Direction::Reverse, 6) == "|4321|43");
	assert(eocRun(Direction::PingPong, 8) == "23432|123");
	assert(eocRun(Direction::Forward, 3, 1) == "|1|1|1");
	// One-shot: the clock that ends the pass, once
	assert(eocRun(Direction::Forward, 6, 0, true) == "1234|..");
	// Random: every LENGTH steps
	std::string r = eocRun(Direction::Random, 13);
	int bars = 0;
	for (char c : r)
		bars += c == '|';
	assert(bars == 3);
}

static void restartBeginsStepZero() {
	// A load that came in on a clock: step 0 begins at once, with no trigger
	// waiting, and one-shot plays a fresh pass
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	pulse(p, s, in);
	pulse(p, s, in);
	p.restart();
	assert(p.step() == 0);
	assert(pulse(p, s, in) == 1);
	in.oneShot = true;
	p.process(s, in);  // one-shot on: stopped on step 0
	p.restart();
	auto o = p.process(s, in);
	assert(!o.stopped);
	assert(pulse(p, s, in) == 1);
}

static void internalTicks() {
	for (int spb : {4, 16}) {
		StepPlayer p;
		ClockTicker t;
		Timebase tb;
		StepSequence s = makeSeq(64);
		PlayerInput in = base(ClockMode::Internal);
		t.reset();
		std::vector<long> at;
		long n = (long) (kSr * 4);
		for (long i = 0; i < n; i++) {
			in.internalTick = t.process(tb, 120.0, spb, 1.0 / kSr);
			if (p.process(s, in).advanced)
				at.push_back(i);
		}
		double stepLen = kSr * 2.0 / spb;  // a bar is 2 s at 120 BPM
		assert(at.size() >= 8);
		assert(at[0] == 0);
		for (size_t k = 0; k < at.size(); k++)
			assert(std::fabs((double) at[k] - k * stepLen) <= 1.0);
	}
}

static void tickerResetWaitsFullStep() {
	ClockTicker t;
	Timebase tb;
	t.reset();
	assert(t.process(tb, 120.0, 4, 1.0 / kSr));
	for (int i = 0; i < 1000; i++)
		t.process(tb, 120.0, 4, 1.0 / kSr);
	t.reset();
	assert(t.process(tb, 120.0, 4, 1.0 / kSr));
	long next = 0;
	for (long i = 1; i < 30000; i++)
		if (t.process(tb, 120.0, 4, 1.0 / kSr)) {
			next = i;
			break;
		}
	assert(std::labs(next - 24000) <= 1);
}

static void internalReset() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Internal);
	in.internalTick = true;
	p.process(s, in);
	p.process(s, in);
	assert(p.step() == 2);
	in.internalTick = false;
	in.resetEvent = true;
	auto o = p.process(s, in);
	assert(o.step == 0 && o.advanced);
	// Reset plus a tick on the same sample doesn't skip ahead
	in.internalTick = true;
	p.process(s, in);
	o = p.process(s, in);
	in.resetEvent = true;
	o = p.process(s, in);
	assert(o.step == 0 && o.advanced);
}

static void recordedDurations() {
	StepPlayer p;
	StepSequence s = makeSeq(32);
	for (int i = 0; i < 32; i++)
		s.durations[i] = i % 2 ? 0.095f : 0.155f;
	PlayerInput in = base(ClockMode::Recorded);
	std::vector<long> at;
	long n = (long) (kSr * 5);
	for (long i = 0; i < n; i++)
		if (p.process(s, in).advanced)
			at.push_back(i + 1);  // time at which the step began, in samples
	assert(at.size() >= 32);
	double t = 0;
	for (int k = 0; k < 32; k++) {
		t += (double) s.durations[k] * kSr;
		assert(std::fabs((double) at[k] - t) <= 1.0);
	}
}

static void recordedBadDurations() {
	StepPlayer p;
	StepSequence s = makeSeq(3);
	s.durations[0] = 0.f;
	s.durations[1] = NAN;
	s.durations[2] = -1.f;
	PlayerInput in = base(ClockMode::Recorded);
	int adv = 0;
	for (int i = 0; i < 30; i++) {
		auto o = p.process(s, in);
		adv += o.advanced;
		assert(o.step >= 0 && o.step < 3);
	}
	assert(adv >= 25);
}

static void recordedResetRestartsElapsed() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	for (int i = 0; i < 4; i++)
		s.durations[i] = 1.f;
	PlayerInput in = base(ClockMode::Recorded);
	for (int i = 0; i < 24000 * 3 / 2; i++)  // 0.75 s into step 0
		p.process(s, in);
	in.resetEvent = true;
	assert(p.process(s, in).advanced);
	in.resetEvent = false;
	// A full second from the reset, not 0.25 s
	long n = 0;
	while (!p.process(s, in).advanced)
		n++;
	assert(std::labs(n - 48000) <= 2);
}

static void reverseForward() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = Direction::Reverse;
	int want[] = {3, 2, 1, 0, 3};
	for (int w : want)
		assert(pulse(p, s, in) == w);
}

static void pingPongNoRepeat() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = Direction::PingPong;
	int want[] = {1, 2, 3, 2, 1, 0, 1};
	for (int w : want)
		assert(pulse(p, s, in) == w);
}

static void pingPongTwoSteps() {
	StepPlayer p;
	StepSequence s = makeSeq(2);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = Direction::PingPong;
	int want[] = {1, 0, 1, 0};
	for (int w : want)
		assert(pulse(p, s, in) == w);
}

static void randomNeverRepeats() {
	StepPlayer p;
	StepSequence s = makeSeq(5);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = Direction::Random;
	std::set<int> seen;
	int last = p.step();
	for (int i = 0; i < 1000; i++) {
		int n = pulse(p, s, in);
		assert(n != last && n >= 0 && n < 5);
		seen.insert(n);
		last = n;
	}
	assert(seen.size() == 5);
}

static void singleStep() {
	StepPlayer p;
	StepSequence s = makeSeq(1);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	for (Direction d : {Direction::Forward, Direction::PingPong, Direction::Random, Direction::Reverse}) {
		in.direction = d;
		in.triggerHigh = true;
		auto o = p.process(s, in);
		assert(o.step == 0 && o.advanced);
		in.triggerHigh = false;
		p.process(s, in);
	}
}

static void clampOnShrink() {
	StepPlayer p;
	StepSequence s = makeSeq(16);
	PlayerInput in = base(ClockMode::Internal);
	in.internalTick = true;
	for (int i = 0; i < 10; i++)
		p.process(s, in);
	assert(p.step() == 10);
	p.clampTo(4);
	assert(p.step() <= 3);
	// And a shrunk sequence passed to process
	for (int i = 0; i < 2; i++)
		p.process(s, in);
	StepSequence small = makeSeq(2);
	in.internalTick = false;
	assert(p.process(small, in).step <= 1);
}

// The module clamps the player on every sequence swap-in
static void stateSwapClampsSelection() {
	StepPlayer p;
	StepSequence big = makeSeq(256);
	PlayerInput in = base(ClockMode::Internal);
	in.internalTick = true;
	for (int i = 0; i < 200; i++)
		p.process(big, in);
	assert(p.step() == 200);
	p.clampTo(16);
	StepSequence s = makeSeq(16);
	auto o = p.process(s, in);
	assert(o.step < 16);
	in.internalTick = false;
	assert(p.process(s, in).step < 16);
}

static void zeroStepsIsSafe() {
	StepPlayer p;
	StepSequence s;
	for (ClockMode m : {ClockMode::Trigger, ClockMode::Internal, ClockMode::Recorded}) {
		PlayerInput in = base(m);
		in.triggerConnected = true;
		in.internalTick = true;
		in.resetEvent = true;
		in.length = 2;
		for (Direction d : {Direction::Forward, Direction::PingPong, Direction::Random, Direction::Reverse}) {
			in.direction = d;
			for (int i = 0; i < 4; i++) {
				in.triggerHigh = i & 1;
				auto o = p.process(s, in);
				assert(o.step == 0 && !o.advanced);
			}
		}
	}
	p.clampTo(0);
	assert(p.step() == 0);
}

static PlayerInput internalIn() {
	PlayerInput in = base(ClockMode::Internal);
	in.internalTick = true;
	return in;
}

static void lengthLimitsForward() {
	StepPlayer p;
	StepSequence s = makeSeq(8);
	PlayerInput in = internalIn();
	in.length = 3;
	int want[] = {1, 2, 0, 1};
	for (int w : want)
		assert(p.process(s, in).step == w);
}

static void lengthBelowPlayhead() {
	StepSequence s = makeSeq(8);
	for (Direction d : {Direction::Forward, Direction::Reverse, Direction::PingPong}) {
		StepPlayer p;
		PlayerInput in = internalIn();
		for (int i = 0; i < 5; i++)
			p.process(s, in);
		assert(p.step() == 5);
		in.length = 3;
		in.direction = d;
		int a = p.process(s, in).step;
		if (d == Direction::Forward) {
			assert(a == 0);
		} else if (d == Direction::Reverse) {
			assert(a == 2);
		} else {
			assert(a == 2);
			assert(p.process(s, in).step == 1);
		}
	}
}

static void lengthRecordedFinishesStep() {
	StepPlayer p;
	StepSequence s = makeSeq(8);
	for (int i = 0; i < 8; i++)
		s.durations[i] = 0.01f;
	PlayerInput in = base(ClockMode::Internal);
	in.internalTick = true;
	for (int i = 0; i < 5; i++)
		p.process(s, in);
	assert(p.step() == 5);
	in = base(ClockMode::Recorded);
	in.length = 3;
	long n = 0;
	StepPlayer::Out o;
	while (!(o = p.process(s, in)).advanced)
		n++;
	assert(std::labs(n + 1 - 480) <= 1);
	assert(o.step == 0);
}

static void durationScale() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	for (int i = 0; i < 4; i++)
		s.durations[i] = 0.01f;
	PlayerInput in = base(ClockMode::Recorded);
	in.durationScale = 2.0;
	long n = 0;
	while (!p.process(s, in).advanced)
		n++;
	assert(std::labs(n + 1 - 960) <= 1);
	in.durationScale = NAN;  // treated as 1
	n = 0;
	while (!p.process(s, in).advanced)
		n++;
	assert(std::labs(n + 1 - 480) <= 1);
}

// Samples until the next advance (capped so a stall fails rather than hangs)
static long samplesToAdvance(StepPlayer& p, const StepSequence& s, const PlayerInput& in) {
	long n = 1;
	while (!p.process(s, in).advanced) {
		n++;
		assert(n < 10 * (long) kSr);
	}
	return n;
}

// TEMPO jumping up mid-way through a long step advances once, then each
// following step lasts its whole (scaled) duration: no burst of steps
static void noBurstAfterScaleDrop() {
	StepPlayer p;
	StepSequence s = makeSeq(6);
	s.durations[0] = 2.0f;
	for (int i = 1; i < 6; i++)
		s.durations[i] = 0.125f;
	PlayerInput in = base(ClockMode::Recorded);
	for (long i = 0; i < (long) (1.5 * kSr); i++)
		assert(!p.process(s, in).advanced);
	in.durationScale = 0.1;  // step 0 is now 0.2 s, already past
	auto o = p.process(s, in);
	assert(o.advanced && o.step == 1);
	for (int k = 0; k < 4; k++) {
		long n = samplesToAdvance(p, s, in);
		assert(std::labs(n - 600) <= 1);  // 0.0125 s
	}
}

// Back from Trigger to Recorded: time from the earlier Recorded stretch is
// gone, so the playhead's step plays its whole duration
static void noBurstFromTriggerToRecorded() {
	StepPlayer p;
	StepSequence s = makeSeq(6);
	s.durations[0] = 2.0f;
	for (int i = 1; i < 6; i++)
		s.durations[i] = 0.01f;
	PlayerInput rec = base(ClockMode::Recorded);
	for (long i = 0; i < (long) (1.5 * kSr); i++)
		assert(!p.process(s, rec).advanced);
	PlayerInput trig = base(ClockMode::Trigger);
	trig.triggerConnected = true;
	assert(pulse(p, s, trig) == 1);
	assert(pulse(p, s, trig) == 2);
	for (int k = 0; k < 3; k++) {
		long n = samplesToAdvance(p, s, rec);
		assert(std::labs(n - 480) <= 1);
	}
	assert(p.step() == 5);
}

// One-shot: RESET plays one pass, then the player stops until the next RESET
static void oneShotForward() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.oneShot = true;
	// Turned on: back at step 1, stopped, triggers ignored
	in.triggerHigh = true;
	StepPlayer::Out o = p.process(s, in);
	assert(o.step == 0 && !o.advanced && o.stopped);
	in.triggerHigh = false;
	p.process(s, in);
	assert(pulse(p, s, in) == 0 && p.process(s, in).stopped);
	// RESET waits for the next trigger, which plays step 1
	in.resetEvent = true;
	p.process(s, in);
	in.resetEvent = false;
	int want[] = {0, 1, 2, 3};
	for (int w : want) {
		in.triggerHigh = true;
		o = p.process(s, in);
		assert(o.advanced && !o.stopped && o.step == w);
		in.triggerHigh = false;
		p.process(s, in);
	}
	// The trigger after the last step stops it there
	in.triggerHigh = true;
	o = p.process(s, in);
	assert(!o.advanced && o.stopped && o.step == 3);
	in.triggerHigh = false;
	p.process(s, in);
	assert(pulse(p, s, in) == 3 && p.process(s, in).stopped);
}

static int countPass(Direction d, int count, int length, std::vector<int>* steps = nullptr) {
	StepPlayer p;
	StepSequence s = makeSeq(count);
	PlayerInput in = base(ClockMode::Internal);
	in.direction = d;
	in.length = length;
	in.oneShot = true;
	p.process(s, in);  // turned on: stopped
	in.resetEvent = true;
	StepPlayer::Out o = p.process(s, in);
	in.resetEvent = false;
	assert(o.advanced && o.step == 0);
	if (steps)
		steps->push_back(o.step);
	int played = 1;
	for (int i = 0; i < 100; i++) {
		in.internalTick = true;
		o = p.process(s, in);
		in.internalTick = false;
		if (o.stopped) {
			assert(!o.advanced);
			break;
		}
		assert(o.advanced);
		if (steps)
			steps->push_back(o.step);
		played++;
	}
	return played;
}

static void oneShotPassLengths() {
	assert(countPass(Direction::Forward, 8, 0) == 8);
	assert(countPass(Direction::Forward, 8, 5) == 5);
	assert(countPass(Direction::Reverse, 6, 0) == 6);
	assert(countPass(Direction::Random, 6, 0) == 6);
	// Ping-pong: there and back, ending on step 1
	std::vector<int> pp;
	assert(countPass(Direction::PingPong, 4, 0, &pp) == 7);
	assert((pp == std::vector<int>{0, 1, 2, 3, 2, 1, 0}));
	assert(countPass(Direction::PingPong, 1, 0) == 1);
	assert(countPass(Direction::Forward, 1, 0) == 1);
}

static void oneShotOffRestarts() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Internal);
	in.oneShot = true;
	p.process(s, in);
	assert(p.process(s, in).stopped);
	in.oneShot = false;
	StepPlayer::Out o = p.process(s, in);
	assert(!o.stopped && o.advanced && o.step == 0);
	// and keeps running
	in.internalTick = true;
	for (int i = 0; i < 10; i++)
		assert(p.process(s, in).advanced);
}

// A new sequence while one-shot is on waits for RESET
static void oneShotRewindWaits() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Internal);
	in.oneShot = true;
	p.process(s, in);
	in.resetEvent = true;
	p.process(s, in);
	in.resetEvent = false;
	p.rewind();
	in.internalTick = true;
	StepPlayer::Out o = p.process(s, in);
	assert(o.stopped && !o.advanced && o.step == 0);
}

// STEP CV: 0-5 V in equal bins over the played steps, 0.1-bin hysteresis
static void addressMapping() {
	assert(addressStep(0.0, 4, -1) == 0);
	assert(addressStep(1.2, 4, -1) == 0);
	assert(addressStep(1.3, 4, -1) == 1);
	assert(addressStep(4.9, 4, -1) == 3);
	assert(addressStep(5.0, 4, -1) == 3);
	assert(addressStep(9.0, 4, -1) == 3);
	assert(addressStep(-3.0, 4, -1) == 0);
	assert(addressStep(std::nan(""), 4, -1) == 0);
	assert(addressStep(2.0, 1, -1) == 0);
	assert(addressStep(2.0, 0, -1) == 0);
	// Bin 2 starts at 2.5 V (bins 1.25 V wide; a tenth is 0.125 V)
	assert(addressStep(2.55, 4, 1) == 1);
	assert(addressStep(2.65, 4, 1) == 2);
	assert(addressStep(2.4, 4, 2) == 2);
	assert(addressStep(2.35, 4, 2) == 1);
	// A previous step past a shrunken length maps afresh
	assert(addressStep(5.0, 2, 7) == 1);
}

// Each clock plays the addressed step, the same one again included
static void addressedTriggerPlaysAddress() {
	StepPlayer p;
	StepSequence s = makeSeq(8);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.direction = Direction::Reverse;
	in.address = 5;
	assert(pulse(p, s, in) == 5);
	in.triggerHigh = true;
	StepPlayer::Out o = p.process(s, in);
	assert(o.advanced && o.step == 5);
	in.triggerHigh = false;
	// Between clocks a new address changes nothing
	in.address = 2;
	for (int i = 0; i < 100; i++) {
		o = p.process(s, in);
		assert(!o.advanced && o.step == 5);
	}
	assert(pulse(p, s, in) == 2);
	// Clamped to the played steps
	in.length = 3;
	in.address = 6;
	assert(pulse(p, s, in) == 2);
}

// RESET is dropped, not saved for later; a rewind's "next trigger plays step 1" too
static void addressedIgnoresReset() {
	StepPlayer p;
	StepSequence s = makeSeq(8);
	PlayerInput in = base(ClockMode::Internal);
	in.address = 4;
	in.internalTick = true;
	assert(p.process(s, in).step == 4);
	in.internalTick = false;
	in.resetEvent = true;
	StepPlayer::Out o = p.process(s, in);
	assert(!o.advanced && o.step == 4);
	in.resetEvent = false;
	in.internalTick = true;
	assert(p.process(s, in).step == 4);

	StepPlayer q;
	PlayerInput t = base(ClockMode::Trigger);
	t.triggerConnected = true;
	t.address = 3;
	t.resetEvent = true;
	q.process(s, t);
	t.resetEvent = false;
	assert(pulse(q, s, t) == 3);
	q.rewind();
	assert(q.step() == 0);
	assert(pulse(q, s, t) == 3);
	// Unpatched again: plays on in DIRECTION's mode from where it is
	t.address = -1;
	assert(pulse(q, s, t) == 4);
}

// One-shot never stops an addressed player; unpatching with one-shot on stops until RESET
static void addressedOneShot() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	PlayerInput in = base(ClockMode::Internal);
	in.oneShot = true;
	in.address = 1;
	in.internalTick = true;
	for (int i = 0; i < 20; i++) {
		StepPlayer::Out o = p.process(s, in);
		assert(o.advanced && !o.stopped && o.step == 1);
	}
	in.address = -1;
	StepPlayer::Out o = p.process(s, in);
	assert(o.stopped && !o.advanced && o.step == 1);
	in.internalTick = false;
	in.resetEvent = true;
	o = p.process(s, in);
	assert(o.advanced && !o.stopped && o.step == 0);
}

// Recorded durations: the addressed step's own duration sets when the next clock comes
static void addressedRecorded() {
	StepPlayer p;
	StepSequence s = makeSeq(4);
	s.durations[2] = 0.05f;
	PlayerInput in = base(ClockMode::Recorded);
	in.address = 2;
	std::vector<long> at;
	for (long i = 0; i < (long) (kSr * 0.5); i++)
		if (p.process(s, in).advanced) {
			assert(p.step() == 2);
			at.push_back(i);
		}
	assert(at.size() >= 5);
	for (size_t k = 2; k < at.size(); k++)
		assert(std::labs((at[k] - at[k - 1]) - (long) (kSr * 0.05)) <= 1);
}

// STEP CV not waiting for the clock: a step begins whenever the addressed step changes
static void addressFollows() {
	StepPlayer p;
	StepSequence s = makeSeq(8);
	PlayerInput in = base(ClockMode::Trigger);
	in.triggerConnected = true;
	in.addressWaits = false;
	in.address = 3;
	// Patching it begins the addressed step at once
	StepPlayer::Out o = p.process(s, in);
	assert(o.advanced && o.step == 3);
	// No change: nothing begins, clocks included
	for (int i = 0; i < 10; i++)
		assert(!p.process(s, in).advanced);
	in.triggerHigh = true;
	o = p.process(s, in);
	assert(!o.advanced && o.step == 3);
	in.triggerHigh = false;
	in.address = 6;
	o = p.process(s, in);
	assert(o.advanced && o.step == 6);
	assert(!p.process(s, in).advanced);
	// LENGTH shrinking below it moves it (clamped), once
	in.length = 4;
	o = p.process(s, in);
	assert(o.advanced && o.step == 3);
	assert(!p.process(s, in).advanced);
	// Resets do nothing
	in.resetEvent = true;
	o = p.process(s, in);
	assert(!o.advanced && o.step == 3);
	in.resetEvent = false;
	// Recorded durations don't move it either
	PlayerInput r = base(ClockMode::Recorded);
	r.addressWaits = false;
	r.address = 1;
	StepPlayer q;
	int begun = 0;
	for (long i = 0; i < (long) kSr; i++)
		begun += q.process(s, r).advanced;
	assert(begun == 1 && q.step() == 1);
}

int main() {
	endOfCycle();
	restartBeginsStepZero();
	addressMapping();
	addressedTriggerPlaysAddress();
	addressedIgnoresReset();
	addressedOneShot();
	addressedRecorded();
	addressFollows();
	oneShotForward();
	oneShotPassLengths();
	oneShotOffRestarts();
	oneShotRewindWaits();
	triggerAdvances();
	noCableNoAdvance();
	triggerResetWaits();
	rewindMovesAtOnce();
	internalTicks();
	tickerResetWaitsFullStep();
	internalReset();
	recordedDurations();
	recordedBadDurations();
	recordedResetRestartsElapsed();
	reverseForward();
	lengthLimitsForward();
	lengthBelowPlayhead();
	lengthRecordedFinishesStep();
	durationScale();
	noBurstAfterScaleDrop();
	noBurstFromTriggerToRecorded();
	pingPongNoRepeat();
	pingPongTwoSteps();
	randomNeverRepeats();
	singleStep();
	stateSwapClampsSelection();
	clampOnShrink();
	zeroStepsIsSafe();
	std::puts("test_step_player: ok");
	return 0;
}
