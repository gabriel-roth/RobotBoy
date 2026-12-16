// Descartes (Robot Boy): clock (external or internal), swing, run, reset,
// resolution, output-mode and fill handling around the engine, Rack-free so it
// can be tested on its own. The module detects the edges and converts the knobs;
// this decides when the engine steps and what the outputs do.
#pragma once

#include "DescartesEngine.hpp"
#include "Fills.hpp"

namespace descartes {

struct TransportOut {
	uint8_t triggers;  // bits 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER
	uint8_t accents;   // bits 0-2 = K, S, H accent
	bool bar = false;  // step 0
	bool fill = false;  // a fill is playing; falls on the downbeat
};

// The fill controls. A fill replaces the end of a bar.
struct FillSettings {
	int every = 0;   // bars, counted from reset; 0 = only when queued
	int beats = 2;   // 1-4
	int type = 0;    // 0 = random, else FillKind + 1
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

	// 0/1/2 = 4/8/24 PPQN, for the external clock. At 4 the 32nds between
	// clocks play halfway, once the clock's period is known. A change resets the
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
	const Engine& engine() const { return engine_; }

	// Fills. The engine runs on underneath, so a fill changes nothing after
	// it. Frozen during a fill, the bar repeats with that fill: the main
	// FREEZE holds all of it, a channel's FREEZE that channel's hits. Frozen
	// otherwise, a channel plays on through fills, and under the main FREEZE
	// none starts: a queued one waits.
	void setFill(const FillSettings& f) { fill_ = f; }
	// Bit k: random never picks FillKind k. With every kind skipped it picks
	// from all of them.
	void setRandomSkips(uint32_t skips) {
		skips &= kAllKinds;
		if (skips == kAllKinds)
			skips = 0;
		if (skips == randomSkips_)
			return;
		randomSkips_ = skips;
		// The next one is already drawn: draw again if it's now skipped, or
		// repeats the last one because nothing else was left
		if ((skips >> randomKind_ & 1) || randomKind_ == playingKind_)
			drawKind();
	}
	// Queued: plays at the end of this bar, or of the next if it is too late
	void queueFill() { fillQueued_ = true; }
	void cancelFill() { fillQueued_ = false; }
	bool fillQueued() const { return fillQueued_; }
	bool fillPlaying() const { return fillPlaying_; }
	// The fill playing, else the next one's FillKind
	int fillKind() const { return fillPlaying_ || frozen_.start >= 0 ? playingKind_ : nextKind(); }
	// Is one playing or on its way, in any bar?
	bool fillComing() const { return fillPlaying_ || frozen_.start >= 0 || fillQueued_ || fill_.every > 0; }
	void seedFills(uint32_t seed) {
		rng_ = seed ? seed : 1;
		drawKind();
	}

	const FrozenFills& frozenFills() const { return frozen_; }
	// Changes whenever frozenFills() does
	uint32_t frozenFillsVersion() const { return frozenVersion_; }
	// A patch reloading, after the engine's own freezes. Bad values are dropped.
	void restoreFills(const FrozenFills& f) {
		auto valid = [](int start) {
			return start >= 0 && start < kUnitsPerBar && start % kUnitsPerBeat == 0;
		};
		frozen_ = f;
		wasFrozen_ = engine_.frozen();
		wasHeld_ = engine_.heldChannels();
		if (!wasFrozen_ || !valid(f.start) || f.kind < 0 || f.kind >= kNumFillKinds)
			frozen_.start = -1;
		for (int c = 0; c < kNumChannels; c++)
			if (!(wasHeld_ >> c & 1) || !valid(f.channelStart[c]))
				frozen_.channelStart[c] = -1;
		fillPlaying_ = false;
		if (frozen_.start >= 0)
			playingKind_ = frozen_.kind;
		frozenVersion_++;
	}

	// This bar with its fill, playing or on its way, given the engine's
	// preview of the bar with the same settings
	void fillView(const Settings& s, const Preview& bar, FillView& v) const {
		v.start = v.fillStart = v.kind = -1;
		const uint8_t held = engine_.heldChannels();
		const int at = engine_.ticks() * 2;
		// Between the last step and the bar line the engine is at 0 already
		const bool ended = at == 0 && engine_.lastStep() > 0;
		if (fillPlaying_ || frozen_.start >= 0) {
			v.fillStart = fillPlaying_ ? playingStart_ : frozen_.start;
			v.kind = playingKind_;
		}
		else if (fillDue() && !engine_.frozen() && at <= fillStart() && !ended) {
			v.fillStart = fillStart();
			v.kind = nextKind();
		}
		v.start = v.fillStart;
		for (int c = 0; c < kNumChannels; c++)
			if (frozen_.channelStart[c] >= 0 && (v.start < 0 || frozen_.channelStart[c] < v.start))
				v.start = frozen_.channelStart[c];
		if (v.start < 0)
			return;
		fillSource(bar, v.bar);
		FillPattern fill;
		if (v.fillStart >= 0 && !fillPlaying_ && frozen_.start < 0)
			makeFill(s, bar, fill);
		const FillPattern& f = fillPlaying_ ? playing_ : frozen_.start >= 0 ? frozen_.fill : fill;
		for (int u = v.start; u < kUnitsPerBar; u++) {
			const uint8_t own = frozenPart(u);
			const uint8_t filled = v.fillStart >= 0 && u >= v.fillStart ? ~held : 0;
			v.bar.triggers[u] = mix(u, own, filled, frozen_.channels.triggers, f.triggers, v.bar.triggers[u]);
			v.bar.accents[u] = mix(u, own, filled, frozen_.channels.accents, f.accents, v.bar.accents[u]);
		}
	}

	// One sample. Edges are processed reset first, so a clock arriving with
	// Reset plays step 0. Reset itself fires nothing on an external clock; the
	// internal one restarts with it, playing step 0 at once. `settings()` is
	// called only when the engine is about to tick. Returns the outputs for
	// this sample.
	template <typename F>
	TransportOut process(const TransportIn& in, F&& settings) {
		if (in.clockPatched != external_)
			setExternal(in.clockPatched);
		followFreeze();
		if (in.resetRise)
			reset();
		if (in.run != running_) {
			running_ = in.run;
			// Stopped: gates fall, and a step still waiting for its swing is
			// the first to play on starting again
			if (!running_) {
				events_ = 0;
				// On an external clock, what was left of this one is skipped
				if (external_)
					nextUnit_ = endUnit_;
				midGate_ = 0;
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
		out.fill = fillPlaying_ && running_ && fillGap_ == 0;
		if (fillGap_ > 0)
			--fillGap_;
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
	static constexpr int kMidTicks = 3;    // a 32nd
	static constexpr int kMaxEvents = 16;
	static constexpr int kMaxPeriod = 1 << 30;

	// A clock edge waiting for its swing
	struct Event {
		int wait;  // samples
		bool rise;
	};

	void reset() {
		engine_.reset();
		nextUnit_ = endUnit_;
		dropMidGate();
		if (fine_ && gateMode_)
			held_ = {0, 0};
		fillPlaying_ = fine_ = false;
		bar_ = 0;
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
		midGate_ = 0;
		nextUnit_ = endUnit_;
		if (external) {
			engine_.reset();
			fillPlaying_ = fine_ = false;
			bar_ = 0;
		}
	}

	// `interval`: samples to the next clock edge, 0 if that isn't known
	// (unused on the internal clock)
	void play(const Settings& s, uint8_t ticks, float interval) {
		// The clock came before the 32nd halfway to it: that one is lost
		if (midWaiting())
			engine_.skip(kMidTicks);
		dropMidGate();
		const int at = engine_.ticks();
		const bool wasPlaying = fillPlaying_, wasFine = fine_;
		if (at == 0) {
			if (engine_.lastStep() >= 0)
				bar_ = (bar_ + 1) % kBarCycle;
			fillPlaying_ = false;
		}
		const StepOutput o = engine_.tick(s, halves() ? kMidTicks : ticks);
		followFreeze();   // the tick can release one
		if (!fillPlaying_) {
			if (frozen_.start >= 0) {
				if (at * 2 == frozen_.start) {
					playing_ = frozen_.fill;
					playingStart_ = frozen_.start;
					fillPlaying_ = true;
				}
			}
			else if (!engine_.frozen() && at * 2 == fillStart() && fillDue())
				startFill(s);
			// Straight after another, its gate still has an edge
			if (fillPlaying_)
				fillGap_ = wasPlaying ? pulseSamples_ : 0;
		}
		fine_ = fillPlaying_ || frozenPart(at * 2);
		if (fine_ != wasFine || (fine_ && at == 0)) {
			held_ = {0, 0};
			for (uint8_t& g : gate_)
				g = 0;
		}
		// A clock that came early: what is left of the last one's units is
		// skipped, but gates still count them
		if (fine_ && wasFine && at != 0)
			for (; nextUnit_ < endUnit_; nextUnit_++)
				fallGates();
		// Half a clock, or half a step on the internal one, as without a fill
		stepGate_ = uint8_t(external_ ? ticks : kGateUnits);
		tickUnit_ = at * 2;
		nextUnit_ = tickUnit_ + 1;
		endUnit_ = tickUnit_ + ticks * 2;
		sinceTick_ = 0;
		interval_ = interval;
		rehit_ = 0;
		if (gateMode_ && halves()) {
			const StepOutput mid = engine_.peek(s);
			rehit_ = (o.triggers | o.accents) & (mid.triggers | mid.accents);
		}
		if (fine_)
			playUnit(tickUnit_, &o);
		else if (o.evaluated) {
			held_ = {o.triggers, o.accents, engine_.lastStep() == 0};
			pulseLeft_ = pulseSamples_;
		}
	}

	// A 4 PPQN clock reaches only the sixteenths; the 32nd after each plays
	// halfway to where the next clock is expected
	bool halves() const { return external_ && ticksPerClock(resolution_) == 2 * kMidTicks; }
	bool midWaiting() const { return halves() && engine_.ticks() % (2 * kMidTicks) == kMidTicks; }

	void playMid(const Settings& s) {
		const StepOutput o = engine_.tick(s, kMidTicks);
		followFreeze();   // the tick can release one
		if (fine_) {
			stepGate_ = kGateUnits;
			playUnit(tickUnit_ + 2 * kMidTicks, &o);
			return;
		}
		if (!(o.triggers | o.accents))
			return;
		if (!gateMode_) {
			held_ = {o.triggers, o.accents};
			pulseLeft_ = pulseSamples_;
			return;
		}
		held_.triggers |= o.triggers;
		held_.accents |= o.accents;
		mid_ = {o.triggers, o.accents};
		midGate_ = int(interval_ * 0.25f) + 1;
	}

	// The 32nd's gates fall
	void dropMidGate() {
		if (!midGate_)
			return;
		held_.triggers &= ~mid_.triggers;
		held_.accents &= ~mid_.accents;
		midGate_ = 0;
	}

	// The engine's freezes since last time: one that came during a fill takes
	// the fill, or the channel's part of it, along
	void followFreeze() {
		const bool frozen = engine_.frozen();
		const uint8_t held = engine_.heldChannels();
		if (frozen == wasFrozen_ && held == wasHeld_)
			return;
		const bool filled = fillPlaying_ || frozen_.start >= 0;
		for (int c = 0; c < kNumChannels; c++) {
			const uint8_t bit = 1 << c;
			if (!((held ^ wasHeld_) & bit))
				continue;
			frozen_.channelStart[c] = -1;
			if (!(held & bit) || !filled)
				continue;
			const FillPattern& f = fillPlaying_ ? playing_ : frozen_.fill;
			frozen_.channelStart[c] = fillPlaying_ ? playingStart_ : frozen_.start;
			for (int u = 0; u < kUnitsPerBar; u++) {
				frozen_.channels.triggers[u] = (frozen_.channels.triggers[u] & ~bit) | (f.triggers[u] & bit);
				frozen_.channels.accents[u] = (frozen_.channels.accents[u] & ~bit) | (f.accents[u] & bit);
			}
		}
		if (frozen && !wasFrozen_ && fillPlaying_) {
			frozen_.start = playingStart_;
			frozen_.kind = playingKind_;
			frozen_.fill = playing_;
		}
		if (!frozen && wasFrozen_) {
			// Unfrozen mid-bar: live at once
			if (frozen_.start >= 0)
				fillPlaying_ = false;
			frozen_.start = -1;
		}
		wasFrozen_ = frozen;
		wasHeld_ = held;
		frozenVersion_++;
	}

	// The channels playing their frozen part of a fill at unit `u`
	uint8_t frozenPart(int u) const {
		uint8_t m = 0;
		for (int c = 0; c < kNumChannels; c++)
			m |= (frozen_.channelStart[c] >= 0 && u >= frozen_.channelStart[c]) << c;
		return m;
	}
	// Unit `u` from the frozen parts, the fill, and the plain pattern
	static uint8_t mix(int u, uint8_t own, uint8_t filled, const uint8_t* parts, const uint8_t* fill, uint8_t plain) {
		return (parts[u] & own) | (fill[u] & filled) | (plain & ~own & ~filled);
	}

	int fillStart() const { return kUnitsPerBar - fill_.beats * kUnitsPerBeat; }
	bool fillDue() const { return fillQueued_ || (fill_.every > 0 && (bar_ + 1) % fill_.every == 0); }
	int nextKind() const { return fill_.type > 0 ? fill_.type - 1 : randomKind_; }
	// Another random kind, never `playingKind_` again unless it's the only one
	// not skipped
	void drawKind() {
		rng_ ^= rng_ << 13;
		rng_ ^= rng_ >> 17;
		rng_ ^= rng_ << 5;
		uint8_t kinds[kNumFillKinds];
		int n = 0;
		for (int k = 0; k < kNumFillKinds; k++)
			if (k != playingKind_ && !(randomSkips_ >> k & 1))
				kinds[n++] = uint8_t(k);
		randomKind_ = n ? kinds[rng_ % n] : playingKind_;
	}

	void makeFill(const Settings& s, const Preview& bar, FillPattern& out) const {
		fillSource(bar, out);
		buildFill(nextKind(), fill_.beats, out);
		// A channel turned all the way down stays silent
		const Tuning& t = engine_.tuning();
		uint8_t off = 0;
		for (int i = 0; i < 3; i++)
			off |= (s.fill[i] == 0) << i;
		for (int i = 0; i < kNumPercOutputs; i++)
			off |= (t.densityScale[i] == 0) << (3 + i);
		for (int u = fillStart(); off && u < kUnitsPerBar; u++) {
			out.triggers[u] &= ~off;
			out.accents[u] &= ~off;
		}
	}

	void startFill(const Settings& s) {
		Preview bar;
		engine_.preview(s, bar);
		makeFill(s, bar, playing_);
		playingStart_ = fillStart();
		playingKind_ = nextKind();
		drawKind();
		fillPlaying_ = true;
		fillQueued_ = false;
	}

	// One unit of a bar with a fill in it. `o`: the engine's step, when one
	// starts on it; the bar, and the channels the fill leaves alone, play it.
	void playUnit(int u, const StepOutput* o) {
		fallGates();
		const uint8_t own = frozenPart(u);
		const uint8_t filled = fillPlaying_ ? ~engine_.heldChannels() : 0;
		const bool step = o && o->evaluated;
		const uint8_t triggers =
			mix(u, own, filled, frozen_.channels.triggers, playing_.triggers, step ? o->triggers : 0);
		const uint8_t accents = mix(u, own, filled, frozen_.channels.accents, playing_.accents, step ? o->accents : 0);
		const bool bar = u == 0;
		if (!triggers && !accents && !bar)
			return;
		for (int c = 0; c < kNumChannels; c++) {
			if (!((triggers | accents) >> c & 1))
				continue;
			if (!((own | filled) >> c & 1)) {
				gate_[c] = stepGate_;
				continue;
			}
			// Half a step, or until just before the next hit
			const FillPattern& f = own >> c & 1 ? frozen_.channels : playing_;
			gate_[c] = kGateUnits;
			for (int d = 1; d <= kGateUnits && u + d < kUnitsPerBar; d++)
				if (f.triggers[u + d] >> c & 1) {
					gate_[c] = uint8_t(d > 1 ? d - 1 : 1);
					break;
				}
		}
		if (bar)
			gate_[kNumChannels] = stepGate_;
		if (gateMode_)
			held_ = {uint8_t(held_.triggers | triggers), uint8_t(held_.accents | accents), held_.bar || bar};
		else
			held_ = {triggers, accents, bar};
		pulseLeft_ = pulseSamples_;
	}

	// A unit has passed: the fill's gates that end now fall
	void fallGates() {
		for (int c = 0; c <= kNumChannels; c++) {
			if (!gate_[c] || --gate_[c])
				continue;
			if (c == kNumChannels)
				held_.bar = false;
			held_.triggers &= ~(1 << c);  // BAR's bit 7 is never set in these
			held_.accents &= ~(1 << c);
		}
	}

	int period() const {
		// The shorter of the last two: a clock starting again after a pause
		// isn't taken for a very slow one
		return lastPeriod_ && lastPeriod_ < period_ ? lastPeriod_ : period_;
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
				int position = engine_.ticks() + (midWaiting() ? kMidTicks : 0);
				for (int i = 0; i < events_; i++)
					if (queue_[i].rise)
						position += ticks;
				riseDelay_ = int(swingDelay(position % kPairTicks, in.swing) * float(period()) / float(ticks) + 0.5f);
				push(riseDelay_, true);
			}
		}
		// The edges now due, at most one step a sample
		int done = 0;
		bool stepped = false;
		while (done < events_ && queue_[done].wait <= 0 && !(stepped && queue_[done].rise)) {
			if (queue_[done].rise) {
				// A new rise clears first, so a clock that never fell can't
				// leave a gate up. (A fill's gates fall by themselves.)
				if (!fine_) {
					held_ = {0, 0};
					pulseLeft_ = 0;
				}
				const int at = engine_.ticks() % kPairTicks;
				const float swung = swingDelay((at + ticks) % kPairTicks, in.swing) - swingDelay(at, in.swing);
				play(settings(), uint8_t(ticks), float(period()) * (1.f + swung / float(ticks)));
				stepped = true;
			}
			else if (gateMode_ && !(fine_ && interval_ > 0.f))
				held_ = midGate_ ? mid_ : TransportOut{0, 0};
			done++;
		}
		events_ -= done;
		for (int i = 0; i < events_; i++) {
			queue_[i] = queue_[i + done];
			--queue_[i].wait;
		}
		if (midGate_ == 1)
			dropMidGate();
		else if (midGate_)
			--midGate_;
		// The hits between this clock edge and the next: the 32nd at 4 PPQN,
		// and a fill's
		if (!running_ || interval_ <= 0.f || stepped)
			return;
		++sinceTick_;
		// A gate that plays again on the 32nd falls first, so it has an edge
		if (rehit_ && sinceTick_ >= interval_ * 0.5f - float(pulseSamples_)) {
			held_.triggers &= ~rehit_;
			held_.accents &= ~rehit_;
			rehit_ = 0;
		}
		while (nextUnit_ < endUnit_ && sinceTick_ >= (nextUnit_ - tickUnit_) * interval_ / float(ticks * 2)) {
			const int u = nextUnit_++;
			if (u == tickUnit_ + 2 * kMidTicks && midWaiting())
				playMid(settings());
			else if (fine_)
				playUnit(u, nullptr);
		}
		// The clock has stopped: no gate stays up
		if (fine_ && gateMode_ && sinceTick_ > 1.5f * interval_)
			held_ = {0, 0};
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
				if (!fine_)
					held_ = {0, 0};
				gateLeft_ = 1.5;
			}
			play(settings(), 1, 0.f);
		}
		else if (fine_ && nextUnit_ < endUnit_ && phase_ >= 0.5)
			playUnit(nextUnit_++, nullptr);
		const double step = rate / double(stretch_);
		phase_ += step;
		if (gateMode_ && !fine_) {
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
	TransportOut mid_ = {0, 0};  // the 32nd between 4 PPQN clocks, while its
	int midGate_ = 0;            // gates are up: samples left
	uint8_t rehit_ = 0;          // channels playing both this clock and that 32nd
	// Internal clock
	double phase_ = 1.0;     // in ticks; the next tick is due at 1
	float stretch_ = 1.f;    // this tick's length, by swing
	double gateLeft_ = 0.0;  // ticks
	// Fills
	static constexpr int kBarCycle = 32;  // the longest EVERY; the others divide it
	static constexpr int kGateUnits = 3;
	static constexpr uint32_t kAllKinds = (1u << kNumFillKinds) - 1;
	FillSettings fill_;
	FillPattern playing_;
	int playingStart_ = 0;   // units
	int playingKind_ = -1;   // the last one; -1 none yet
	int randomKind_ = 0;     // the next one, when TYPE is random
	uint32_t randomSkips_ = 0;
	uint32_t rng_ = 1;
	bool fillQueued_ = false;
	bool fillPlaying_ = false;
	// Playing by units, not steps: a fill, or a frozen channel's part of one
	bool fine_ = false;
	FrozenFills frozen_;
	uint32_t frozenVersion_ = 0;
	bool wasFrozen_ = false;   // the engine's freezes, as followFreeze() left them
	uint8_t wasHeld_ = 0;
	uint8_t stepGate_ = kGateUnits;   // units a plain step's gate stays up
	int bar_ = 0;            // since reset, modulo kBarCycle
	int fillGap_ = 0;        // samples the fill output still waits
	uint8_t gate_[kNumChannels + 1] = {};  // units each gate stays up; the last is BAR's
	// This clock tick's units: the ones up to endUnit_ are still to come
	int tickUnit_ = 0, nextUnit_ = 0, endUnit_ = 0;
	int sinceTick_ = 0;      // external clock, samples
	float interval_ = 0.f;   // external clock, samples to the next edge
};

}  // namespace descartes
