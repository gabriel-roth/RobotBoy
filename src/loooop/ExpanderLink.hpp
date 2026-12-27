#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>

class LoopEngine;

// What Frames and Tape share in talking to a looper, apart from Rack so
// the tests can reach it. Finding each other is in ExpanderChain.hpp.
namespace loooop {

// Marks a looper, so an expander can tell what it's beside.
struct LooperHost {
	virtual ~LooperHost() = default;
	virtual const LoopEngine* loop() const { return nullptr; }
};

// An expander's side of the link. The two modules can run on two threads (on
// MetaModule, two cores), so every value in a link is a single atomic word.
struct LooperExpander {
	virtual ~LooperExpander() = default;
	// The looper it has chosen: a looper serves it only if this is itself
	std::atomic<const LooperHost*> host{nullptr};
};

// A knob and CV as a choice from a numbered list, read at control rate. It
// reports a change only when the controls move, not when the choice is made
// some other way. Two guards keep it steady: it holds its number until the
// voltage is well past halfway to the next, and a new number has to last two
// readings, so a voltage on its way somewhere doesn't pick what it passes.
class NumberSelector {
public:
	explicit NumberSelector(int count) { resize(count); }

	// How many numbers there are to choose from. Prime it after a change.
	void resize(int count) { last_ = float(std::max(count - 1, 0)); }

	// knob: 0-based number. One semitone of CV per number. True when
	// number() has changed.
	bool process(float knob, float volts) {
		const float want = position(knob, volts);
		if (std::fabs(want - float(number_)) <= 0.6f) {
			pending_ = number_;
			return false;
		}
		const int n = int(want + 0.5f);
		if (n != pending_) {
			pending_ = n;
			return false;
		}
		number_ = n;
		return true;
	}
	// Takes on the controls as they are, for when a patch opens
	void prime(float knob, float volts) {
		number_ = pending_ = int(position(knob, volts) + 0.5f);
	}
	// Forgets its number, so the next steady reading counts as a change
	void forget() { number_ = pending_ = -1; }
	int number() const { return number_; }

private:
	float position(float knob, float volts) const {
		const float v = knob + volts * 12.f;
		return v < last_ ? (v > 0.f ? v : 0.f) : last_;
	}
	float last_ = 0.f;
	int number_ = 0, pending_ = 0;
};

} // namespace loooop
