#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "OutputStage.hpp"

namespace shapes {

struct TimebaseInput {
	double bpm = 120.0;
	bool clockConnected = false;
	float clockVoltage = 0.f;
	float resetVoltage = 0.f;
	bool resetButton = false;
	// A reset from the module itself, taken like one at the jack
	bool resetNow = false;
	int pulsesPerCycle = 4;
	// With a clock, a reset waits for the next pulse; off, it acts at once
	// and the cycle keeps that offset from the clock's
	bool resetOnPulse = true;
};

// Phase ramp for the shape modulators. One cycle is four beats. Runs from a
// BPM setting, or from an external clock whose pulses measure the tempo and
// then gently pull the phase into line.
class Timebase {
public:
	struct Step {
		double pos;  // 0..1 within the cycle
		int64_t cycle;  // whole cycles since reset
		bool wrapped;  // crossed a cycle boundary this sample (never on reset)
		bool reset;
	};

	void setSampleRate(double sr) {
		sampleRate = sr > 1.0 ? sr : 1.0;
	}

	Step process(const TimebaseInput& in) {
		Step s{pos, cycle, false, false};
		int ppc = std::max(in.pulsesPerCycle, 1);

		// Both triggers must see every sample, so no short-circuit
		bool jackEdge = resetGate.process(in.resetVoltage);
		bool buttonEdge = resetBtn.process(in.resetButton ? 10.f : 0.f);
		bool resetEdge = jackEdge || buttonEdge || in.resetNow;
		bool cue = in.clockConnected && in.resetOnPulse;
		if (resetEdge && !cue) {
			if (in.clockConnected && havePrev) {
				// The lock carries on, aimed at a grid shifted by how far
				// past the last pulse the reset came
				double sincePulse = (double) (sampleCount - lastPulseSample) / sampleRate;
				double grid = (double) pulseIndex / ppc + std::min(sincePulse * tempo, 1.0 / ppc);
				phaseOffset = wrap01(-grid);
			}
			else {
				phaseOffset = 0.0;
				pulseIndex = 0;
				havePrev = false;  // the next pulse aligns hard
			}
			pos = 0.0;
			cycle = 0;
			s = {0.0, 0, false, true};
		}
		// With a clock, a reset waits for the next pulse, so it lands on the
		// beat rather than starting and then jumping back when the pulse comes
		else if (resetEdge)
			resetCued = true;

		if (!in.clockConnected && wasConnected) {
			locked = false;
			havePrev = false;
			measured = false;
			phaseOffset = 0.0;
		}
		// The BPM setting runs the ramp until a clock has given a tempo
		if (!measured) {
			// Clamped so pos can never advance by a whole cycle per sample
			tempo = std::clamp(shapes::sanitize(in.bpm, 120.0), 20.0, 300.0) / 240.0;
			rate = tempo;
		}
		wasConnected = in.clockConnected;

		sampleCount++;
		bool pulse = clockGate.process(in.clockConnected ? in.clockVoltage : 0.f);
		bool alignWrap = false;
		if (pulse && in.clockConnected)
			alignWrap = onPulse(ppc);

		if (resetCued) {
			// A sequencer may send its reset just after the clock pulse it goes
			// with; that pulse was the downbeat, so restart from it now
			double sincePulse = (double) (sampleCount - lastPulseSample) / sampleRate;
			bool justPulsed = in.clockConnected && havePrev && sincePulse <= kResetWindow;
			if (pulse || justPulsed || !cue) {
				resetCued = false;
				phaseOffset = 0.0;
				// The pulse's lock nudge was measured against the old phase
				rate = tempo;
				pos = cue ? std::min(sincePulse * rate, 0.5) : 0.0;
				cycle = 0;
				pulseIndex = 0;
				// The pulse that placed the reset counts as the cycle's first
				havePrev = cue;
				return {pos, 0, false, true};
			}
		}
		if (resetEdge && !cue)
			return s;

		rate = shapes::sanitize(rate, 0.5);
		pos += rate / sampleRate;
		// Tolerance so a cycle of exactly N samples wraps on its last sample
		if (pos >= 1.0 - 1e-9) {
			pos -= std::floor(pos + 1e-9);
			pos = std::max(pos, 0.0);
			cycle++;
			s.wrapped = true;
		}
		// A hard align can cross the boundary too; still one wrap per boundary
		s.wrapped = s.wrapped || alignWrap;
		s.pos = pos;
		s.cycle = cycle;
		return s;
	}

	double tempoBpm() const {
		return tempo * 240.0;
	}

	// Cycles since reset
	double position() const {
		return (double) cycle + pos;
	}

	void reset() {
		pos = 0.0;
		cycle = 0;
		pulseIndex = 0;
		havePrev = false;
		resetCued = false;
		phaseOffset = 0.0;
	}

	// Where the cycle starts relative to the clock's, in cycles (0..1), after
	// an immediate reset; saved with the patch so a reload keeps it
	double clockOffset() const {
		return phaseOffset;
	}
	void setClockOffset(double offset) {
		phaseOffset = std::isfinite(offset) ? wrap01(offset) : 0.0;
	}

private:
	struct Schmitt {
		bool high = false;
		bool process(float v) {
			if (high) {
				if (v <= 0.1f)
					high = false;
			}
			else if (v >= 1.f) {
				high = true;
				return true;
			}
			return false;
		}
	};

	static double wrap01(double x) {
		x -= std::floor(x);
		return x >= 1.0 ? 0.0 : x;
	}

	// Pulse k's place in the cycle
	double pulseTarget(int k, int ppc) const {
		return wrap01((double) k / ppc + phaseOffset);
	}

	// Hard align. A forward jump onto the cycle start counts as the wrap;
	// a backward jump doesn't, so one boundary never reports twice. With an
	// offset the target is anywhere, so a jump of more than half a cycle
	// back is the forward one.
	bool alignTo(double target) {
		bool w = phaseOffset == 0.0 ? target == 0.0 && pos > 0.5 : pos - target > 0.5;
		if (w)
			cycle++;
		pos = target;
		return w;
	}

	// Returns true when a hard align wrapped the cycle.
	bool onPulse(int ppc) {
		double interval = (double) (sampleCount - lastPulseSample) / sampleRate;
		lastPulseSample = sampleCount;
		// A gap much longer than the current pulse spacing means the clock
		// stopped; don't read a tempo from it
		bool gap = locked && interval * tempo * ppc > 2.0;
		if (!havePrev || gap) {
			pulseIndex = 0;
			havePrev = true;
			locked = false;
			intervalCount = 0;
			return alignTo(pulseTarget(0, ppc));
		}
		// The tempo is the average of the last ppc intervals (one cycle's
		// worth), so a swung clock doesn't wobble the shape or the display
		intervals[intervalWrite] = interval;
		intervalWrite = (intervalWrite + 1) % kMaxIntervals;
		intervalCount = std::min(intervalCount + 1, kMaxIntervals);
		int n = std::min(intervalCount, std::min(ppc, kMaxIntervals));
		double sum = 0.0;
		for (int k = 1; k <= n; k++)
			sum += intervals[(intervalWrite - k + kMaxIntervals) % kMaxIntervals];
		double cycleLen = std::clamp(sum / n * ppc, 0.05, 60.0);
		pulseIndex = (pulseIndex + 1) % ppc;
		double expected = pulseTarget(pulseIndex, ppc);
		if (!locked) {
			// Second pulse: take the tempo and align hard
			tempo = 1.0 / cycleLen;
			rate = tempo;
			locked = true;
			measured = true;
			return alignTo(expected);
		}
		double err = expected - pos;
		err -= std::round(err);  // wrapped to -0.5..0.5
		// Error is in cycles; ppc * err is in pulses
		double nudge = std::clamp(1.0 + kLockGain * err * ppc, 0.5, 1.5);
		tempo = 1.0 / cycleLen;
		rate = std::clamp(nudge * tempo, 1.0 / 60.0, 20.0);
		return false;
	}

	static constexpr double kLockGain = 0.1;
	// How long after a pulse a reset still counts as arriving with it
	static constexpr double kResetWindow = 0.01;
	// The largest pulses-per-cycle choice
	static constexpr int kMaxIntervals = 96;

	double sampleRate = 48000.0;
	double pos = 0.0;
	double rate = 0.5;  // cycles per second, including the lock nudge
	double tempo = 0.5;  // measured cycles per second, for display
	int64_t cycle = 0;
	int64_t sampleCount = 0;
	int64_t lastPulseSample = 0;
	int pulseIndex = 0;
	double intervals[kMaxIntervals] = {};
	int intervalWrite = 0;
	int intervalCount = 0;
	bool havePrev = false;
	bool locked = false;
	bool measured = false;  // a clock tempo has been read since connecting
	bool wasConnected = false;
	bool resetCued = false;  // a reset is waiting for the next clock pulse
	double phaseOffset = 0.0;  // the clock grid's shift after an immediate reset
	Schmitt clockGate, resetGate, resetBtn;
};

}  // namespace shapes
