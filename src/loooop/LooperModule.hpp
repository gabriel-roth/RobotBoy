#pragma once
#include "plugin.hpp"
#include "LooperModuleDSP.hpp"
#include "ExpanderChain.hpp"
#include "Keyframes.hpp"
#include "ReelsLink.hpp"
#include "TapeMachine.hpp"
#include "TapeSound.hpp"
#ifdef METAMODULE
#include "PixelLoopDisplay.hpp"
#include "gui/notification.hh"
#include <algorithm>
#include <charconv>
#include <string_view>
#endif
#include <string>

// What Loooop and Löp share: the record/clear transport, a
// playhead's controls, the dry/wet mix, the lights, their widgets and their
// common menu items. M is the module itself; its enums supply the ids, which
// differ between the two. The menu-only params come last in both.
template <class M>
struct LooperModule : Module, loooop::LooperHost {
	static constexpr float kSmoothingTau = 0.002f;   // pan and dry/wet smoothing, seconds
	// Trigger and gate thresholds. MetaModule's are a plain 1 V.
#ifdef METAMODULE
	static constexpr float kTriggerLow = 0.99f, kTriggerHigh = 1.f;
#else
	static constexpr float kTriggerLow = 0.1f, kTriggerHigh = 2.f;
#endif

	LoopEngine engine;
	dsp::SchmittTrigger recordButton, recordTrigger, clearButton, clearTrigger;
	dsp::SchmittTrigger headTrigger[LoopEngine::NUM_HEADS];
	loooop::RecordGateHelper recordGate;
	bool recordGateSynced = false;
	float lastJumpV[LoopEngine::NUM_HEADS] = {};
	loooop::VOctSpeedMemo vOctMemo[LoopEngine::NUM_HEADS];
	robotboy::OnePoleSmoother mixSmoother{1.f, 1.f};   // starts at the Dry/wet default
	float overdubPhase = 0.f;                          // Lock blink phase, [0,1)

	// Expanders
	static constexpr int kExpanderInterval = 32;   // samples between control blocks
	loooop::ExpanderChain chain;
	int expanderCountdown = 0;
	bool expandersOn = false;   // one is attached, or its effect is still easing off

	// Tape, when one is attached (TapeMachine.hpp). Its speed and gain ramp from
	// one control block's values to the next. They're in use from when it's
	// attached until they're back at 1 after it goes.
	loooop::TapeLink* tape = nullptr;
	bool tapeOn = false;
	float tapeSpeed = 1.f, tapeSpeedStep = 0.f;
	float tapeGain = 1.f, tapeGainStep = 0.f;
	uint32_t clicksSeen = 0;
	loooop::TapeClick tapeClick;
	float clickVolts = 0.f;   // the current click's peak
	loooop::TapeSound tapeSound;
	static_assert(loooop::TapeSound::kInterval == kExpanderInterval);

	// Reels, when one is attached (ReelsLink.hpp). Only control blocks deal with it.
	loooop::ReelsLink* reel = nullptr;
	loooop::ReelsServer reelServer;

	// Frame, when one is attached (Keyframes.hpp)
	loooop::KeyframeLink* keyframes = nullptr;
	uint32_t recallsSeen = 0;
	loooop::KeyframeGlide keyframeGlide;
	// What the playheads do once the setters have their new knobs, and how many
	enum KeyframeMove { MOVE_NONE, MOVE_WINDOW, MOVE_RECALL, MOVE_RESTART };
	KeyframeMove keyframeMove = MOVE_NONE;
	int keyframeMoveHeads = 0;

	// One playhead's param and input ids.
	struct HeadIds {
		int speed, speedVOct, position, size, jitter, oneShot;
		int speedCv, positionCv, sizeCv, jitterCv, trigger, jump;
	};

	explicit LooperModule(int numHeads) : engine(numHeads) {
		engine.reset(48000.f);
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		engine.setSampleRate(e.sampleRate);
		// The engine keeps its current buffer when it can't allocate a larger
		// one for the new rate: still usable, with a shorter maximum loop.
		// Rack has no user notification for this, so it goes to the log.
		if (engine.consumeBufferShortfall())
#ifdef METAMODULE
			notifyShortfall(e.sampleRate);
#else
			WARN("%s: record buffer allocation for %g Hz failed; max loop time is now %.1f s",
			     model->name.c_str(), e.sampleRate, engine.maxLoopSamples() / (double)e.sampleRate);
#endif
		mixSmoother.setAlpha(robotboy::smootherAlpha(e.sampleRate, kSmoothingTau));
		tapeSound.setSampleRate(e.sampleRate);
	}

	// configBypass's routes, and like the loop, a lone input goes to both
	// Mix outputs.
	void processBypass(const ProcessArgs& args) override {
		Module::processBypass(args);
		const bool left = inputs[M::AUDIO_L_INPUT].isConnected();
		if (left == inputs[M::AUDIO_R_INPUT].isConnected())
			return;
		Input& in = inputs[left ? M::AUDIO_L_INPUT : M::AUDIO_R_INPUT];
		Output& out = outputs[left ? M::MIX_R_OUTPUT : M::MIX_L_OUTPUT];
		out.setChannels(in.getChannels());
		out.writeVoltages(in.getVoltages());
	}

	// Resets the controls and sends the playheads back to the start, and
	// keeps the recording, which only Clear erases. The playheads move once
	// process() has given the engine the new controls.
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		keyframeGlide.stop();
		keyframeMove = MOVE_RESTART;
		keyframeMoveHeads = M::kHeads;
	}

	// MetaModule saves only the params that have a control on the faceplate,
	// so the menu-only ones go in the module's data there. Rack saves every
	// param itself, and reads these from a MetaModule patch.
#ifdef METAMODULE
	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_t* optionsJ = json_array();
		for (int id = M::REC_GATE_MODE_PARAM; id < M::PARAMS_LEN; id++)
			json_array_append_new(optionsJ, json_integer(params[id].getValue() > 0.5f));
		json_object_set_new(rootJ, "options", optionsJ);
		return rootJ;
	}
#endif

	void dataFromJson(json_t* rootJ) override {
		json_t* optionsJ = json_object_get(rootJ, "options");
		for (int id = M::REC_GATE_MODE_PARAM; id < M::PARAMS_LEN; id++) {
			json_t* j = json_array_get(optionsJ, id - M::REC_GATE_MODE_PARAM);
			if (j)
				params[id].setValue(json_integer_value(j) ? 1.f : 0.f);
		}
	}

#ifdef METAMODULE
	PixelLoopDisplay display;

	void show_graphic_display(int id, std::span<uint32_t> pixels, unsigned width, lv_obj_t*) override {
		display.show(id, pixels, width);
	}
	bool draw_graphic_display(int id) override {
		return display.draw(id, engine);
	}
	void hide_graphic_display(int id) override {
		display.hide(id);
	}

	// Called from the audio context, where notify_user is safe but building
	// a std::string isn't.
	void notifyShortfall(float sampleRate) {
		static constexpr std::string_view head = ": not enough memory at this sample rate. Max loop time now ";
		static constexpr std::string_view tail = " sec";
		static constexpr std::string_view name = M::kNotifyName;
		char buf[96];
		static_assert(name.size() + head.size() + tail.size() + 12 < sizeof buf);
		const unsigned tenths = sampleRate > 0.f
			? unsigned(double(engine.maxLoopSamples()) * 10.0 / double(sampleRate)) : 0u;
		char* p = std::copy(name.begin(), name.end(), buf);
		p = std::copy(head.begin(), head.end(), p);
		p = std::to_chars(p, buf + sizeof buf, tenths / 10u).ptr;
		*p++ = '.';
		*p++ = char('0' + tenths % 10u);
		p = std::copy(tail.begin(), tail.end(), p);
		MetaModule::Gui::notify_user({buf, std::size_t(p - buf)}, 3000);
	}
#endif

	// Overdub mode, crossfade, grid, record and clear. Returns the Overdub
	// index for updateLights().
	int processTransport() {
		int od = (int)(params[M::OVERDUB_PARAM].getValue() + 0.5f);
		loooop::applyOverdub(engine, od);
		engine.setCrossfade(params[M::CROSSFADE_PARAM].getValue() < 0.5f);   // 0 = On
		engine.setGrid(loooop::gridSegments((int)(params[M::GRID_PARAM].getValue() + 0.5f)));

		// RecordGateHelper does its own edge detection, so it reads the
		// triggers' levels rather than their edges.
		recordButton.process(params[M::RECORD_PARAM].getValue());
		recordTrigger.process(inputs[M::RECORD_TRIG_INPUT].getVoltage(), kTriggerLow, kTriggerHigh);
		if (!recordGateSynced) {
			recordGate.syncTo(recordTrigger.isHigh());   // no phantom edge on patch load
			recordGateSynced = true;
		}
		bool gateMode = params[M::REC_GATE_MODE_PARAM].getValue() > 0.5f;
		auto action = recordGate.step(gateMode, recordTrigger.isHigh(), recordButton.isHigh(),
		                              engine.isRecording());
		if (action != loooop::RecordGateHelper::Action::None)
			engine.toggleRecord(params[M::TRIG_WHEN_REC_PARAM].getValue() > 0.5f);

		bool clearPressed = clearButton.process(params[M::CLEAR_PARAM].getValue());
		bool clearTriggered = clearTrigger.process(inputs[M::CLEAR_TRIG_INPUT].getVoltage(), kTriggerLow, kTriggerHigh);
		if (clearPressed || clearTriggered)
			engine.clear();
		return od;
	}

	// The knobs a keyframe holds, as they are now
	loooop::Keyframe readKnobs() {
		loooop::Keyframe f;
		f.heads = M::kHeads;
		for (int h = 0; h < loooop::kKeyframeHeads; h++)
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				if (f.has(h, k))
					f.values[f.index(h, k)] = params[M::keyframeParam(h, k)].getValue();
		return f;
	}

	// The nearest of each expander that has chosen this looper. What they
	// counted before now doesn't matter.
	void linkExpanders() {
		loooop::KeyframeLink* foundKeyframes = nullptr;
		loooop::TapeLink* foundTape = nullptr;
		loooop::ReelsLink* foundReels = nullptr;
		chain.read(this, [&](loooop::LooperExpander* e) {
			if (e->host.load(std::memory_order_relaxed) != this)
				return;
			if (!foundKeyframes)
				foundKeyframes = dynamic_cast<loooop::KeyframeLink*>(e);
			if (!foundTape)
				foundTape = dynamic_cast<loooop::TapeLink*>(e);
			if (!foundReels)
				foundReels = dynamic_cast<loooop::ReelsLink*>(e);
		});
		if (foundKeyframes && foundKeyframes != keyframes)
			recallsSeen = foundKeyframes->recalls.load(std::memory_order_relaxed);
		keyframes = foundKeyframes;
		if (foundTape && foundTape != tape)
			clicksSeen = foundTape->clicks.load(std::memory_order_relaxed);
		tape = foundTape;
		reel = foundReels;
	}

	void publishKnobs() {
		loooop::KeyframeLink::write(keyframes->now, keyframes->nowHeads, readKnobs());
		keyframes->gliding.store(keyframeGlide.active(), std::memory_order_relaxed);
	}

	void recallKeyframe() {
		recallsSeen = keyframes->recalls.load(std::memory_order_acquire);
		const loooop::Keyframe f = loooop::KeyframeLink::read(keyframes->target, keyframes->targetHeads);
		const int knobs = keyframes->recallKnobs.load(std::memory_order_relaxed);
		const float seconds = keyframes->glideSeconds.load(std::memory_order_relaxed);
		if (seconds > 0.f)
			keyframeGlide.begin(readKnobs(), f, knobs, seconds);
		else {
			keyframeGlide.stop();
			keyframeMove = keyframes->restart.load(std::memory_order_relaxed) ? MOVE_RESTART : MOVE_RECALL;
			keyframeMoveHeads = std::min(M::kHeads, f.heads);
			for (int h = 0; h < keyframeMoveHeads; h++)
				for (int k = 0; k < loooop::KF_KNOBS; k++)
					if ((knobs >> k & 1) && f.has(h, k) && (M::kHeads > 1 || k <= loooop::KF_JITTER))
						params[M::keyframeParam(h, k)].setValue(f.values[f.index(h, k)]);
		}
		publishKnobs();
	}

	// The tape's speed, gain and sound for the next control block
	void updateTape(float sampleRate) {
		float speed = 1.f, gain = 1.f;
		loooop::TapeSoundSettings sound;
		if (tape) {
			speed = tape->speed.load(std::memory_order_relaxed);
			gain = tape->gain.load(std::memory_order_relaxed);
			sound = {tape->drive.load(std::memory_order_relaxed), tape->wear.load(std::memory_order_relaxed),
			         speed, gain, tape->hiss.load(std::memory_order_relaxed)};
			tape->served.store(true, std::memory_order_relaxed);
			const uint32_t clicks = tape->clicks.load(std::memory_order_relaxed);
			if (clicks != clicksSeen) {
				clicksSeen = clicks;
				clickVolts = 5.f * tape->clickLevel.load(std::memory_order_relaxed);
				if (clickVolts > 0.f)
					tapeClick.fire(sampleRate);
			}
			tapeOn = true;
		}
		else if (std::fabs(tapeSpeed - 1.f) < 1e-4f && std::fabs(tapeGain - 1.f) < 1e-4f && !tapeSound.active()) {
			tapeSpeed = tapeGain = 1.f;
			tapeOn = false;
		}
		tapeSound.control(sound);
		tapeSpeedStep = (speed - tapeSpeed) * (1.f / kExpanderInterval);
		tapeGainStep = (gain - tapeGain) * (1.f / kExpanderInterval);
	}

	// The expanders, before anything reads the knobs. With none attached
	// this only counts down to the next look for one.
	void processExpanders(const ProcessArgs& args) {
		if (--expanderCountdown <= 0) {
			expanderCountdown = kExpanderInterval;
			updateExpanders(args);
		}
		if (expandersOn)
			followExpanders();
	}

	// Each control block
	void updateExpanders(const ProcessArgs& args) {
		linkExpanders();
		reelServer.serve(engine, reel);
		engine.setSmoothJumps(keyframes || keyframeGlide.active() || reelServer.active());
		if (keyframeGlide.active()) {
			keyframeGlide.step(readKnobs(), kExpanderInterval * args.sampleTime, [this](int h, int k, float v) {
				params[M::keyframeParam(h, k)].setValue(v);
			});
			keyframeMove = MOVE_WINDOW;
			keyframeMoveHeads = M::kHeads;
		}
		if (keyframes)
			publishKnobs();
		if (tape || tapeOn)
			updateTape(args.sampleRate);
		expandersOn = keyframes || tapeOn;
	}

	// Every sample while one is in use: recalls and the tape
	void followExpanders() {
		if (!chain.intact(this))
			linkExpanders();   // one was added, removed or moved
		if (keyframes && keyframes->recalls.load(std::memory_order_relaxed) != recallsSeen)
			recallKeyframe();
		tapeSpeed += tapeSpeedStep;
		tapeGain += tapeGainStep;
	}

	// After the engine: the playheads fade out as the tape stops
	void applyTapeGain(std::array<LoopEngine::HeadOut, LoopEngine::NUM_HEADS>& heads) {
		if (!tapeOn)
			return;
		for (int h = 0; h < M::kHeads; h++) {
			heads[h].l *= tapeGain;
			heads[h].r *= tapeGain;
		}
	}

	// After the playheads' setters: moves them to a recalled keyframe
	void moveKeyframeHeads() {
		if (keyframeMove == MOVE_NONE)
			return;
		for (int h = 0; h < keyframeMoveHeads; h++) {
			if (keyframeMove == MOVE_WINDOW)
				engine.keepHeadInWindow(h);
			else
				engine.recallHead(h, keyframeMove == MOVE_RESTART);
		}
		keyframeMove = MOVE_NONE;
	}

	// One playhead's knobs, CVs and jacks. 10 V of CV spans a param's range.
	void processHead(int h, const HeadIds& id) {
		float speedKnob = loooop::applySpeedNotch(params[id.speed].getValue());
		float speedCv = inputs[id.speedCv].getVoltage();
		float speed = params[id.speedVOct].getValue() > 0.5f
			? vOctMemo[h].get(speedKnob, speedCv)
			: loooop::speedFromControls(speedKnob, speedCv);
		if (tapeOn)
			speed = loooop::clampSafe(speed * tapeSpeed, loooop::kVOctSpeedMin, loooop::kVOctSpeedMax);
		engine.setSpeed(h, speed);
		engine.setPosition(h, loooop::normalizedControl(
			params[id.position].getValue(), inputs[id.positionCv].getVoltage()));
		engine.setSize(h, loooop::normalizedControl(
			params[id.size].getValue(), inputs[id.sizeCv].getVoltage()));
		engine.setJitter(h, loooop::normalizedControl(
			params[id.jitter].getValue(), inputs[id.jitterCv].getVoltage()));

		bool oneShot = params[id.oneShot].getValue() > 0.5f;
		engine.setOneShot(h, oneShot);
		if (headTrigger[h].process(inputs[id.trigger].getVoltage(), kTriggerLow, kTriggerHigh)) {
			if (oneShot)
				engine.triggerOneShot(h);
			else
				engine.restartHead(h);
		}
		float jumpV = inputs[id.jump].getVoltage();
		if (std::fabs(jumpV - lastJumpV[h]) > 0.05f) {
			engine.jumpHead(h, clamp(jumpV / 10.f, 0.f, 1.f));
			lastJumpV[h] = jumpV;
		}
	}

	// The audio input, scaled to the engine's ±1 for ±5 V.
	loooop::StereoInput readInput() {
		loooop::StereoInput in = loooop::normalledStereo(
			inputs[M::AUDIO_L_INPUT].isConnected(), inputs[M::AUDIO_L_INPUT].getVoltage(),
			inputs[M::AUDIO_R_INPUT].isConnected(), inputs[M::AUDIO_R_INPUT].getVoltage());
		return {in.l * 0.2f, in.r * 0.2f};
	}

	// Dry/wet to the Mix outputs, the wet side through the tape. While the
	// first pass records there is nothing to play back yet, so the wet side
	// monitors the input. Overdubs in Add mode stack without bound and Loooop
	// sums four heads, so the output saturates toward the Eurorack ceiling.
	void writeMix(loooop::StereoInput in, float wetL, float wetR) {
		if (loooop::monitorDryWhileEmpty(engine.isRecording(), engine.hasLoop())) {
			wetL = in.l;
			wetR = in.r;
		}
		else if (tapeOn && tapeSound.active())
			tapeSound.process(wetL, wetR);
		float w = mixSmoother.process(loooop::normalizedControl(
			params[M::DRYWET_PARAM].getValue(), inputs[M::DRYWET_CV_INPUT].getVoltage()));
		const float click = tapeOn ? tapeClick.next() * clickVolts : 0.f;
		outputs[M::MIX_L_OUTPUT].setVoltage(robotboy::outputSaturate(loooop::dryWet(in.l, wetL, w) * 5.f + click));
		outputs[M::MIX_R_OUTPUT].setVoltage(robotboy::outputSaturate(loooop::dryWet(in.r, wetR, w) * 5.f + click));
	}

	// The Record light, and the Overdub LED's state color (Lock pulses). On
	// MetaModule the Overdub switch's own pictures show the color.
	void updateLights(int od, float sampleTime) {
		lights[M::RECORD_LIGHT].setBrightness(engine.isRecording() ? 1.f : 0.f);
#ifndef METAMODULE
		overdubPhase += sampleTime * 2.f;   // 2 Hz
		if (overdubPhase >= 1.f)
			overdubPhase -= 1.f;
		// A sine between ~0.1 (hue still readable) and 1.0.
		float gain = (od == 4) ? 0.55f + 0.45f * std::sin(2.f * float(M_PI) * overdubPhase) : 1.f;
		for (int i = 0; i < 3; i++)
			lights[M::OVERDUB_R_LIGHT + i].setBrightness(loooop::kOverdubColors[od][i] * gain);
#endif
	}
};

// Rack has no stock small snapping knob; the loopers use one for Grid.
struct RoundSmallBlackSnapKnob : RoundSmallBlackKnob {
	RoundSmallBlackSnapKnob() {
		snap = true;
	}
};

// Shows the Speed knob's notched value (loooop::applySpeedNotch). Display
// only: the stored value and the drag feel are unchanged.
struct SpeedParamQuantity : ParamQuantity {
	float getDisplayValue() override { return loooop::applySpeedNotch(getValue()); }
	void setDisplayValue(float v) override { setValue(v); }
};

// The Overdub button: an RGB LED bezel, latching, so a click steps the
// switch param through Layer/Decay/Add/Replace/Lock with wraparound. On
// MetaModule it is a switch with a picture per mode, which also shows the
// mode's name; asset::plugin() maps .svg to .png there
// (metamodule/assets/overdub_*.png), so the .svg files never exist.
#ifdef METAMODULE
struct OverdubButton : SvgSwitch {
	OverdubButton() {
		momentary = false;
		for (const char* mode : {"layer", "decay", "add", "replace", "lock"})
			addFrame(Svg::load(asset::plugin(pluginInstance, string::f("res/overdub_%s.svg", mode))));
	}
};
#else
struct OverdubButton : VCVLightBezel<RedGreenBlueLight> {
	OverdubButton() {
		momentary = false;
	}
};
#endif

template <class M>
ParamWidget* createOverdubParamCentered(math::Vec pos, M* module) {
#ifdef METAMODULE
	return createParamCentered<OverdubButton>(pos, module, M::OVERDUB_PARAM);
#else
	return createLightParamCentered<OverdubButton>(pos, module, M::OVERDUB_PARAM, M::OVERDUB_R_LIGHT);
#endif
}

// Submenu for a menu-only switch param, titled and labelled from its
// configSwitch, with undo.
inline MenuItem* createSwitchParamMenuItem(Module* module, int paramId) {
	SwitchQuantity* q = static_cast<SwitchQuantity*>(module->paramQuantities[paramId]);
	return createIndexSubmenuItem(q->name, q->labels,
		[=]() { return (int)std::round(q->getValue()); },
		[=](int i) {
			withMenuUndo(module, ("change " + string::lowercase(q->name)).c_str(),
				[=]() { q->setValue((float)i); });
		});
}

// Checkmark item for a menu-only on/off param, with undo.
inline MenuItem* createBoolParamMenuItem(const std::string& text, Module* module, int paramId) {
	ParamQuantity* q = module->paramQuantities[paramId];
	return createBoolMenuItem(text, "",
		[=]() { return q->getValue() > 0.5f; },
		[=](bool on) {
			withMenuUndo(module, ("change " + string::lowercase(q->name)).c_str(),
				[=]() { q->setValue(on ? 1.f : 0.f); });
		});
}

// The menu items both loopers start with.
template <class M>
void appendLooperMenu(Menu* menu, M* module) {
	menu->addChild(new MenuSeparator);
	menu->addChild(createSwitchParamMenuItem(module, M::REC_GATE_MODE_PARAM));
	menu->addChild(createSwitchParamMenuItem(module, M::TRIG_WHEN_REC_PARAM));
	// The stored value is inverted (0 = on), so that released
	// patches keep their meaning.
	ParamQuantity* crossfade = module->paramQuantities[M::CROSSFADE_PARAM];
	menu->addChild(createBoolMenuItem("Crossfade", "",
		[=]() { return crossfade->getValue() < 0.5f; },
		[=](bool on) {
			withMenuUndo(module, "change crossfade", [=]() { crossfade->setValue(on ? 0.f : 1.f); });
		}));
	menu->addChild(new MenuSeparator);
}
