#include "shapes/StepPlayer.hpp"

#include <algorithm>
#include <cmath>

namespace shapes {

void ClockTicker::reset() {
	pendingReset = true;
	haveLast = false;
}

bool ClockTicker::process(Timebase& tb, double bpm, int stepsPerBar, double sampleTime) {
	stepsPerBar = std::max(stepsPerBar, 1);
	if (std::isfinite(sampleTime) && sampleTime > 0.0)
		tb.setSampleRate(1.0 / sampleTime);
	if (pendingReset) {
		tb.reset();
		pendingReset = false;
	}
	TimebaseInput ti;
	ti.bpm = bpm;
	Timebase::Step s = tb.process(ti);
	// Small bias so float rounding can't push a boundary a sample late
	int64_t index = s.cycle * stepsPerBar + (int64_t) std::floor(s.pos * stepsPerBar + 1e-9);
	bool tick = !haveLast;
	// A changed grid re-syncs without ticking
	if (haveLast && stepsPerBar == lastStepsPerBar && index != lastIndex)
		tick = true;
	haveLast = true;
	lastStepsPerBar = stepsPerBar;
	lastIndex = index;
	return tick;
}

void StepPlayer::clampTo(int count) {
	int top = std::max(count - 1, 0);
	if (cur > top)
		moveTo(top);
}

void StepPlayer::rewind() {
	moveTo(0);
	elapsed = 0.0;
	bounceDir = 1;
	resetPending = true;
}

void StepPlayer::moveTo(int s) {
	if (s != cur)
		elapsed = 0.0;
	cur = s;
}

int StepPlayer::next(int count, const PlayerInput& in) {
	if (count <= 1)
		return 0;
	switch (in.direction) {
		case Direction::Random: {
			// Uniform over the other steps
			int r = std::min((int) (rng.next() * (count - 1)), count - 2);
			return r >= cur ? r + 1 : r;
		}
		case Direction::PingPong: {
			int dir = in.reverse ? -bounceDir : bounceDir;
			int n = cur + dir;
			if (n < 0 || n >= count) {
				dir = -dir;
				n = cur + dir;
			}
			bounceDir = in.reverse ? -dir : dir;
			return n;
		}
		case Direction::Forward:
		default:
			return in.reverse ? (cur + count - 1) % count : (cur + 1) % count;
	}
}

StepPlayer::Out StepPlayer::process(const StepSequence& seq, const PlayerInput& in) {
	int count = std::clamp(seq.count, 0, kMaxSteps);
	clampTo(count);
	bool edge = in.triggerHigh && !prevHigh;
	prevHigh = in.triggerHigh;
	if (in.clock != ClockMode::Trigger)
		resetPending = false;
	if (count == 0) {
		cur = 0;
		elapsed = 0.0;
		return {0, false};
	}

	if (in.resetEvent) {
		if (in.clock == ClockMode::Trigger)
			resetPending = true;
		else {
			moveTo(0);
			elapsed = 0.0;
			bounceDir = 1;
			return {cur, true};
		}
	}

	bool advance = false;
	switch (in.clock) {
		case ClockMode::Trigger:
			advance = in.triggerConnected && edge;
			if (advance && resetPending) {
				resetPending = false;
				moveTo(0);
				bounceDir = 1;
				return {cur, true};
			}
			break;
		case ClockMode::Internal:
			advance = in.internalTick;
			break;
		case ClockMode::Recorded: {
			double dt = std::isfinite(in.sampleTime) && in.sampleTime > 0.0 ? in.sampleTime : 0.0;
			// A zero or bad duration counts as one sample, so time always moves on
			double d = seq.durations[cur];
			d = std::isfinite(d) ? std::max((double) d, dt) : dt;
			elapsed += dt;
			// Carry the remainder so rounding doesn't drift
			if (elapsed >= d - 1e-12) {
				elapsed = std::max(elapsed - d, 0.0);
				advance = true;
			}
			break;
		}
	}
	if (!advance)
		return {cur, false};
	int n = next(count, in);
	cur = n;
	return {cur, true};
}

}  // namespace shapes
