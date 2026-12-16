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

int addressStep(double volts, int length, int prev) {
	if (length <= 1)
		return 0;
	double v = std::isfinite(volts) ? std::clamp(volts / 5.0, 0.0, 1.0) : 0.0;
	double pos = v * length;
	if (prev >= 0 && prev < length && pos >= prev - 0.1 && pos < prev + 1.1)
		return prev;
	return std::min((int) std::floor(pos), length - 1);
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
	resetPending = !shotOn;
	shotStopped = shotOn;
}

void StepPlayer::restart() {
	moveTo(0);
	elapsed = 0.0;
	bounceDir = 1;
	resetPending = false;
	shotStopped = false;
	shotPlayed = 1;
	randomPlayed = 1;
}

void StepPlayer::moveTo(int s) {
	if (s != cur)
		elapsed = 0.0;
	cur = s;
}

int StepPlayer::next(int count, const PlayerInput& in) {
	// count is the play length. A playhead past it (the length shrank) finishes its step, then re-enters.
	if (count <= 1)
		return 0;
	if (cur >= count) {
		switch (in.direction) {
			case Direction::Reverse:
				return count - 1;
			case Direction::PingPong:
				bounceDir = -1;
				return count - 1;
			default:
				return 0;
		}
	}
	switch (in.direction) {
		case Direction::Random: {
			// Uniform over the other steps
			int r = std::min((int) (rng.next() * (count - 1)), count - 2);
			return r >= cur ? r + 1 : r;
		}
		case Direction::PingPong: {
			int dir = bounceDir;
			int n = cur + dir;
			if (n < 0 || n >= count) {
				dir = -dir;
				n = cur + dir;
			}
			bounceDir = dir;
			return n;
		}
		case Direction::Reverse:
			return (cur + count - 1) % count;
		case Direction::Forward:
		default:
			return (cur + 1) % count;
	}
}

StepPlayer::Out StepPlayer::process(const StepSequence& seq, const PlayerInput& in) {
	int count = std::clamp(seq.count, 0, kMaxSteps);
	clampTo(count);
	bool edge = in.triggerHigh && !prevHigh;
	prevHigh = in.triggerHigh;
	if (in.clock != ClockMode::Trigger)
		resetPending = false;
	// STEP CV unpatched with one-shot on: stopped until a reset
	bool addressed = in.address >= 0;
	bool entered = addressed && !wasAddressed;
	if (!addressed && wasAddressed && in.oneShot && shotOn)
		shotStopped = true;
	wasAddressed = addressed;
	// One-shot turned on: step 1, stopped until a reset. Turned off: a reset.
	bool resetEvent = in.resetEvent;
	if (in.oneShot && !shotOn) {
		moveTo(0);
		elapsed = 0.0;
		bounceDir = 1;
		resetPending = false;
		shotStopped = true;
	}
	else if (!in.oneShot && shotOn) {
		shotStopped = false;
		resetEvent = true;
	}
	shotOn = in.oneShot;
	// Addressed: resets are dropped, not saved for later
	if (addressed) {
		resetEvent = false;
		resetPending = false;
	}
	if (count == 0) {
		cur = 0;
		elapsed = 0.0;
		return {0, false, shotOn && shotStopped};
	}

	if (resetEvent) {
		if (in.clock == ClockMode::Trigger)
			resetPending = true;
		else {
			moveTo(0);
			elapsed = 0.0;
			bounceDir = 1;
			shotStopped = false;
			shotPlayed = 1;
			randomPlayed = 1;
			return {cur, true};
		}
	}

	// STEP CV not waiting for the clock: the addressed step begins when it changes
	if (addressed && !in.addressWaits) {
		int len = in.length > 0 ? std::min(in.length, count) : count;
		int n = std::min(in.address, len - 1);
		bool begin = entered || n != cur;
		moveTo(n);
		elapsed = 0.0;
		return {cur, begin};
	}

	// Recorded timing starts afresh on entry: time from an earlier stretch
	// in Recorded mode would otherwise fire steps back to back
	bool recorded = in.clock == ClockMode::Recorded;
	if (recorded && !wasRecorded)
		elapsed = 0.0;
	wasRecorded = recorded;

	bool advance = false;
	switch (in.clock) {
		case ClockMode::Trigger:
			advance = in.triggerConnected && edge;
			if (advance && resetPending) {
				resetPending = false;
				moveTo(0);
				bounceDir = 1;
				shotStopped = false;
				shotPlayed = 1;
				randomPlayed = 1;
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
			double scale = std::isfinite(in.durationScale) && in.durationScale > 0.0 ? in.durationScale : 1.0;
			d = std::isfinite(d) ? std::max((double) d * scale, dt) : dt;
			elapsed += dt;
			// Carry the remainder so rounding doesn't drift, but never more than a
			// sample: a duration that shrank mid-step (TEMPO jumped) advances once,
			// not once per sample until the backlog is used up
			if (elapsed >= d - 1e-12) {
				elapsed = std::min(std::max(elapsed - d, 0.0), dt);
				advance = true;
			}
			break;
		}
	}
	if (shotOn && shotStopped && !addressed) {
		elapsed = 0.0;
		return {cur, false, true};
	}
	if (!advance)
		return {cur, false};
	int len = in.length > 0 ? std::min(in.length, count) : count;
	if (addressed) {
		cur = std::min(in.address, len - 1);
		if (!recorded)
			elapsed = 0.0;
		return {cur, true};
	}
	if (shotOn) {
		int pass = in.direction == Direction::PingPong && len > 1 ? 2 * len - 1 : len;
		if (shotPlayed >= pass) {
			shotStopped = true;
			return {cur, false, true, true};
		}
		shotPlayed++;
	}
	int prev = cur;
	int n = next(len, in);
	cur = n;
	if (!recorded)
		elapsed = 0.0;
	bool eoc = false;
	if (!shotOn) {
		switch (in.direction) {
			case Direction::Random:
				eoc = randomPlayed >= len;
				randomPlayed = eoc ? 1 : randomPlayed + 1;
				break;
			case Direction::Reverse:
				eoc = n == len - 1 && (prev == 0 || prev >= len || len == 1);
				break;
			default:
				// Forward wraps to step 1; Ping-pong comes back to it
				eoc = n == 0 && (prev != 0 || len == 1);
				break;
		}
	}
	return {cur, true, false, eoc};
}

}  // namespace shapes
