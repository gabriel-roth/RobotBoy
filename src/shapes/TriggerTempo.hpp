#pragma once

// The step rate of incoming triggers (Mockingbird's TRIGGER, Descartes'
// CLOCK). The mean of the last few intervals between rising edges, so swung
// triggers read steady; none until two edges have arrived, and none once the
// triggers stop (no edge for twice the mean interval). Triggers that resume,
// or slow to under half the rate, start the reading over.
namespace shapes {

template <int kMaxIntervals>
struct TriggerTempoOf {
	// Edges closer than this are contact bounce; further apart, a new start
	static constexpr double kMinInterval = 0.001;
	static constexpr double kMaxInterval = 4.0;

	double intervals[kMaxIntervals] = {};
	int window = kMaxIntervals;  // how many to average
	int count = 0, next = 0;
	double sinceEdge = 0.0;
	bool seenEdge = false, prev = false;

	void reset() {
		const int w = window;
		*this = TriggerTempoOf();
		window = w;
	}

	// How many intervals to average, up to kMaxIntervals; a change starts over
	void setWindow(int w) {
		if (w == window)
			return;
		window = w;
		reset();
	}

	// Once per sample: the trigger's level and the sample time
	void process(bool high, double dt) {
		sinceEdge += dt;
		if (high && !prev) {
			// After a pause (the rate had stopped showing) or a very long gap, start over
			if (seenEdge && (sinceEdge > kMaxInterval || (count > 0 && period() == 0.0)))
				count = next = 0;
			else if (seenEdge && sinceEdge >= kMinInterval) {
				intervals[next] = sinceEdge;
				next = (next + 1) % window;
				if (count < window)
					count++;
			}
			if (!seenEdge || sinceEdge >= kMinInterval) {
				seenEdge = true;
				sinceEdge = 0.0;
			}
		}
		prev = high;
	}

	// Seconds per step, 0 when there's no steady rate to show
	double period() const {
		if (count == 0)
			return 0.0;
		double sum = 0.0;
		for (int i = 0; i < count; i++)
			sum += intervals[i];
		double mean = sum / count;
		return sinceEdge > 2.0 * mean ? 0.0 : mean;
	}

	// The tempo, counting stepsPerBar steps to a 4-beat bar; 0 when none
	double bpm(int stepsPerBar) const {
		double p = period();
		return p > 0.0 && stepsPerBar > 0 ? 240.0 / (p * stepsPerBar) : 0.0;
	}
};

using TriggerTempo = TriggerTempoOf<4>;

}  // namespace shapes
