// Descartes (Robot Boy): clock (external or internal), swing, run, reset,
// resolution and output-mode handling around the engine, Rack-free so it can
// be tested on its own. The module detects the edges and converts the knobs;
// this decides when the engine steps and what the outputs do.
#pragma once

#include "DescartesEngine.hpp"

namespace descartes {

struct TransportOut {
	uint8_t triggers;  // bits 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER
	uint8_t accents;   // bits 0-2 = K, S, H accent
	bool bar = false;  // step 0
};

// One sample's inputs
struct TransportIn {
	bool clockRise = false, clockFall = false;
	bool resetRise = false;
	bool clockPatched = true;  // false: the internal clock runs
	bool run = true;           // false: no clock, internal or external, steps
	float bpm = 120.f;         // internal clock
	float swing = 0.f;         // 0-1
};

class Transport {
public:
	// Full swing lengthens the first sixteenth of each pair, and shortens the
	// second, by 42/128 (Grids' Clock::Wrap with swing_amount at its maximum).
	static constexpr float kMaxSwing = 42.f / 128.f;

	// Trigger-mode pulse length: 1 ms.
	void setSampleRate(float sampleRate) {
		sampleRate_ = sampleRate;
		int n = int(sampleRate * 0.001f + 0.5f);
		pulseSamples_ = n < 1 ? 1 : n;
	}

	// 0/1/2 = 4/8/24 PPQN, for the external clock. A change resets the
	// pattern, as the firmware's Reset() on a resolution change; the same
	// value again does nothing. Like any reset it releases a pending FREEZE
	// unfreeze (by design). On the internal clock it waits until a clock is
	// patched, which resets anyway.
	void setResolution(int resolution) {
		if (resolution < 0)
			resolution = 0;
		if (resolution > 2)
			resolution = 2;
		if (resolution == resolution_)
			return;
		resolution_ = resolution;
		if (external_)
			reset();
	}
	int resolution() const { return resolution_; }

	// Gates: high from the evaluating rising edge to the clock's falling edge
	// (internal clock: for half a step). Triggers: 1 ms pulses.
	void setGateMode(bool gateMode) { gateMode_ = gateMode; }
	bool gateMode() const { return gateMode_; }

	Engine& engine() { return engine_; }

	// One sample. Edges are processed reset first, so a clock arriving with
	// Reset plays step 0. Reset itself fires nothing on an external clock; the
	// internal one restarts with it, playing step 0 at once. `settings()` is
	// called only when the engine is about to tick. Returns the outputs for
	// this sample.
	template <typename F>
	TransportOut process(const TransportIn& in, F&& settings) {
		if (in.clockPatched != external_)
			setExternal(in.clockPatched);
		if (in.resetRise)
			reset();
		if (in.run != running_) {
			running_ = in.run;
			// Stopped: gates fall, and a step still waiting for its swing is
			// the first to play on starting again
			if (!running_) {
				events_ = 0;
				if (gateMode_)
					held_ = {0, 0};
			}
		}
		if (external_)
			processExternal(in, settings);
		else if (running_)
			processInternal(in, settings);

		TransportOut out = held_;
		if (!gateMode_) {
			if (pulseLeft_ > 0)
				--pulseLeft_;
			if (pulseLeft_ == 0)
				held_ = {0, 0};
		}
		return out;
	}

	// An external clock, running, with no swing
	TransportOut process(bool clockRise, bool clockFall, bool resetRise, const Settings& s) {
		TransportIn in;
		in.clockRise = clockRise;
		in.clockFall = clockFall;
		in.resetRise = resetRise;
		return process(in, [&s]() -> const Settings& { return s; });
	}

private:
	static constexpr int kPairTicks = 12;  // two sixteenths at 24 PPQN
	static constexpr int kMaxEvents = 16;
	static constexpr int kMaxPeriod = 1 << 30;

	// A clock edge waiting for its swing
	struct Event {
		int wait;  // samples
		bool rise;
	};

	void reset() {
		engine_.reset();
		// A gate whose fall was still waiting falls now
		for (int i = 0; i < events_; i++)
			if (!queue_[i].rise && gateMode_)
				held_ = {0, 0};
		events_ = 0;
		phase_ = 1.0;
	}

	// Patching a clock resets: the engine may be between the steps that
	// clock can reach. Unpatching it carries on from where it was.
	void setExternal(bool external) {
		external_ = external;
		events_ = 0;
		phase_ = 1.0;
		sinceClock_ = 0;
		period_ = lastPeriod_ = 0;
		clocked_ = false;
		gateLeft_ = 0.0;
		held_ = {0, 0};
		pulseLeft_ = 0;
		if (external)
			engine_.reset();
	}

	void play(const Settings& s, uint8_t ticks) {
		StepOutput o = engine_.tick(s, ticks);
		if (o.evaluated) {
			held_ = {o.triggers, o.accents, engine_.lastStep() == 0};
			pulseLeft_ = pulseSamples_;
		}
	}

	// How far swing delays the tick at `position` in its pair of sixteenths,
	// in ticks: most at the second sixteenth, none at the pair's start.
	static float swingDelay(int position, float swing) {
		int k = position < kPairTicks - position ? position : kPairTicks - position;
		return clampSwing(swing) * kMaxSwing * k;
	}
	static float clampSwing(float s) { return s < 0.f ? 0.f : s > 1.f ? 1.f : s; }

	void push(int wait, bool rise) {
		if (events_ == kMaxEvents)
			return;
		// Edges keep their order, whatever the swing or tempo does between them
		if (rise)
			for (int i = 0; i < events_; i++)
				queue_[i].wait = queue_[i].wait < wait ? queue_[i].wait : wait;
		else if (events_ && queue_[events_ - 1].wait > wait)
			wait = queue_[events_ - 1].wait;
		queue_[events_++] = {wait, rise};
	}

	template <typename F>
	void processExternal(const TransportIn& in, F&& settings) {
		if (sinceClock_ < kMaxPeriod)
			++sinceClock_;
		const int ticks = ticksPerClock(resolution_);
		if (in.clockFall)
			push(riseDelay_, false);
		if (in.clockRise) {
			if (clocked_) {
				lastPeriod_ = period_;
				period_ = sinceClock_;
			}
			clocked_ = true;
			sinceClock_ = 0;
			if (running_) {
				// The shorter of the last two periods: a clock starting again
				// after a pause isn't taken for a very slow one
				int period = lastPeriod_ && lastPeriod_ < period_ ? lastPeriod_ : period_;
				int position = engine_.ticks();
				for (int i = 0; i < events_; i++)
					if (queue_[i].rise)
						position += ticks;
				riseDelay_ = int(swingDelay(position % kPairTicks, in.swing) * float(period) / float(ticks) + 0.5f);
				push(riseDelay_, true);
			}
		}
		// The edges now due, at most one step a sample
		int done = 0;
		bool stepped = false;
		while (done < events_ && queue_[done].wait <= 0 && !(stepped && queue_[done].rise)) {
			if (queue_[done].rise) {
				// A new rise clears first, so a clock that never fell can't
				// leave a gate up.
				held_ = {0, 0};
				pulseLeft_ = 0;
				play(settings(), uint8_t(ticks));
				stepped = true;
			}
			else if (gateMode_)
				held_ = {0, 0};
			done++;
		}
		events_ -= done;
		for (int i = 0; i < events_; i++) {
			queue_[i] = queue_[i + done];
			--queue_[i].wait;
		}
	}

	template <typename F>
	void processInternal(const TransportIn& in, F&& settings) {
		// 24 PPQN ticks, so 32nds play, as on Grids' own clock
		const double rate = double(in.bpm) * 24.0 / 60.0 / double(sampleRate_);
		if (phase_ >= 1.0) {
			phase_ -= 1.0;
			const int before = engine_.ticks() % kPairTicks;
			stretch_ = 1.f + (before < kPairTicks / 2 ? kMaxSwing : -kMaxSwing) * clampSwing(in.swing);
			if (engine_.ticks() % 3 == 0) {
				held_ = {0, 0};
				gateLeft_ = 1.5;
			}
			play(settings(), 1);
		}
		const double step = rate / double(stretch_);
		phase_ += step;
		if (gateMode_) {
			if (gateLeft_ <= 0.0)
				held_ = {0, 0};
			gateLeft_ -= step;
		}
	}

	Engine engine_;
	TransportOut held_ = {0, 0};
	float sampleRate_ = 48000.f;
	int pulseSamples_ = 48;
	int pulseLeft_ = 0;
	int resolution_ = 0;
	bool gateMode_ = false;
	bool external_ = true;
	bool running_ = true;
	// External clock
	Event queue_[kMaxEvents];
	int events_ = 0;
	int riseDelay_ = 0;  // the last rise's, which its fall shares
	int sinceClock_ = 0;
	int period_ = 0, lastPeriod_ = 0;  // samples; 0 = not known yet
	bool clocked_ = false;
	// Internal clock
	double phase_ = 1.0;     // in ticks; the next tick is due at 1
	float stretch_ = 1.f;    // this tick's length, by swing
	double gateLeft_ = 0.0;  // ticks
};

}  // namespace descartes
