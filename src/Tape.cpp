#include "Tape.hpp"
#include "loooop/ExpanderChain.hpp"

static const std::vector<std::string> kSpeedNames = {"-4x", "-2x", "-1x", "-1/2x", "1/2x", "1x", "2x", "4x"};

Tape::Tape() {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configSwitch(SPEED_PARAM, 0.f, loooop::kTapeSpeeds - 1, loooop::kTapeNormal, "Speed", kSpeedNames);
	configButton<LitButtonQuantity<>>(PLAY_PARAM, "Play")->text = [this]() {
		return std::string("Play: ") + (transport.playing() ? "Playing" : "Paused");
	};
	configButton(REVERSE_PARAM, "Reverse");
	configParam(SCRUB_PARAM, 0.f, 1.f, 0.5f, "Scrub", "%", 0.f, 100.f)->randomizeEnabled = false;
	configParam(DRIVE_PARAM, 0.f, 1.f, 0.f, "Drive", "%", 0.f, 100.f);
	configParam(WEAR_PARAM, 0.f, 1.f, 0.f, "Wear", "%", 0.f, 100.f);
	configParam(WOW_PARAM, 0.f, 1.f, 0.f, "Wow", "%", 0.f, 10.f);
	configParam(INERTIA_PARAM, 0.1f, 2.f, 0.5f, "Inertia", " s");
	configParam(CLICK_PARAM, 0.f, 1.f, 0.25f, "Click level", "%", 0.f, 100.f);
	configInput(SCRUB_INPUT, "Scrub CV");
	configInput(SPEED_INPUT, "Speed CV");
	configInput(PLAY_INPUT, "Play");
	configInput(REVERSE_INPUT, "Reverse trigger");
	configInput(DRIVE_INPUT, "Drive CV");
	configInput(WEAR_INPUT, "Wear CV");
	configInput(WOW_INPUT, "Wow CV");
	configInput(INERTIA_INPUT, "Inertia CV");
	setSuperfast(false);
}

// SPEED's ends come and go with the option. MetaModule reads a knob's range
// and names only once, so there the ends stay and run at 2x while it's off.
void Tape::setSuperfast(bool on) {
	superfast = on;
#ifndef METAMODULE
	const int first = loooop::tapeFirst(on), last = loooop::tapeLast(on);
	SwitchQuantity* pq = static_cast<SwitchQuantity*>(paramQuantities[SPEED_PARAM]);
	pq->minValue = first;
	pq->maxValue = last;
	pq->labels.assign(kSpeedNames.begin() + first, kSpeedNames.begin() + last + 1);
	params[SPEED_PARAM].setValue(clamp(params[SPEED_PARAM].getValue(), float(first), float(last)));
#endif
}

void Tape::clunk() {
	clicks.fetch_add(1, std::memory_order_relaxed);
}

// Turns the knob to the same speed the other way
void Tape::reverse() {
	transport.reverse();
	params[SPEED_PARAM].setValue(float(transport.choice()));
}

void Tape::process(const ProcessArgs& args) {
	const bool settling = settleTime > 0.f;
	if (settling)
		settleTime -= args.sampleTime;

	bool changed = false;
	const bool played = playTrigger.process(inputs[PLAY_INPUT].getVoltage(), 0.1f, 1.f);
	if (!settling && inputs[PLAY_INPUT].isConnected()) {
		if (playGate.load(std::memory_order_relaxed))
			changed |= transport.play(playTrigger.isHigh());
		else if (played)
			changed |= transport.play(!transport.playing());
	}
	if (reverseTrigger.process(inputs[REVERSE_INPUT].getVoltage(), 0.1f, 1.f) && !settling) {
		reverse();
		changed = true;
	}
	if (changed)
		clunk();

	if (--countdown <= 0) {
		countdown = kControlInterval;
		control(args, settling);
	}
}

// Bypassed, it leaves the looper at its own speed
void Tape::processBypass(const ProcessArgs& args) {
	Module::processBypass(args);
	TapeLink::speed.store(1.f, std::memory_order_relaxed);
	gain.store(1.f, std::memory_order_relaxed);
	drive.store(0.f, std::memory_order_relaxed);
	wear.store(0.f, std::memory_order_relaxed);
}

void Tape::control(const ProcessArgs& args, bool settling) {
	const float dt = kControlInterval * args.sampleTime;
	const bool fast = superfast.load(std::memory_order_relaxed);

	host.store(loooop::findLooper(this), std::memory_order_relaxed);
	// The looper answers every control block of its own; allow it a few
	unserved = served.exchange(false, std::memory_order_relaxed) ? 0 : std::min(unserved + 1, 8);
	attached = unserved < 8;
	clickLevel.store(params[CLICK_PARAM].getValue(), std::memory_order_relaxed);

	bool changed = false;
	const bool gated = playGate.load(std::memory_order_relaxed) && inputs[PLAY_INPUT].isConnected();
	if (playButton.process(params[PLAY_PARAM].getValue() > 0.5f) && !gated)
		changed |= transport.play(!transport.playing());
	if (reverseButton.process(params[REVERSE_PARAM].getValue() > 0.5f)) {
		reverse();
		changed = true;
	}

	// SPEED's CV turns the knob when its voltage moves on, or a cable goes in
	const bool patched = inputs[SPEED_INPUT].isConnected();
	const float wanted = loooop::tapeSpeedPosition(speedRange.load(std::memory_order_relaxed),
		inputs[SPEED_INPUT].getVoltage(), fast);
	if (settling)
		selector.prime(wanted, 0.f);
	else {
		if (patched && !speedPatched)
			selector.forget();
		if (patched && selector.process(wanted, 0.f))
			params[SPEED_PARAM].setValue(float(selector.number()));
	}
	speedPatched = patched;
	changed |= transport.choose(clamp(int(params[SPEED_PARAM].getValue() + 0.5f),
		loooop::tapeFirst(fast), loooop::tapeLast(fast)));

	if (settling)
		transport.settle();   // a saved tape is already up to speed
	else if (changed)
		clunk();

	// 5 V is a full turn of SCRUB. Only movement counts, so the sum needs no
	// limits, and a cable going in or out isn't movement.
	const float pull = params[SCRUB_PARAM].getValue() + inputs[SCRUB_INPUT].getVoltage() * 0.2f;
	const bool scrubCv = inputs[SCRUB_INPUT].isConnected();
	if (settling || scrubCv != scrubPatched)
		scrub.prime(pull);
	scrubPatched = scrubCv;
	if (scrub.process(pull, dt))
		transport.hold(scrub.speed());
	else {
		const float inertia = params[INERTIA_PARAM].getValue() + inputs[INERTIA_INPUT].getVoltage() * 0.4f;
		transport.advance(dt, clamp(inertia, 0.1f, 4.f));
	}

	float speed = transport.speed();
	const float wow = clamp(params[WOW_PARAM].getValue() + inputs[WOW_INPUT].getVoltage() * 0.2f, 0.f, 2.f);
	wowPhase += kWowRates[wowRate.load(std::memory_order_relaxed)] * dt;
	if (wowPhase >= 1.f)
		wowPhase -= 1.f;
	if (wow > 0.f)
		speed *= 1.f + 0.1f * wow * std::sin(2.f * float(M_PI) * wowPhase);
	speed = clamp(speed, -kMaxSpeed, kMaxSpeed);

	// `speed` is this module's half of the link; the local one shadows it
	TapeLink::speed.store(speed, std::memory_order_relaxed);
	gain.store(loooop::tapeGain(speed), std::memory_order_relaxed);

	// 5 V adds a full turn of either, as on WOW
	drive.store(clamp(params[DRIVE_PARAM].getValue() + inputs[DRIVE_INPUT].getVoltage() * 0.2f, 0.f, 1.f), std::memory_order_relaxed);
	wear.store(clamp(params[WEAR_PARAM].getValue() + inputs[WEAR_INPUT].getVoltage() * 0.2f, 0.f, 1.f), std::memory_order_relaxed);
	hiss.store(tapeHiss.load(std::memory_order_relaxed), std::memory_order_relaxed);

	// Dark without a looper: there's nothing to play
	lights[PLAY_LIGHT].setBrightness(attached && transport.playing() ? 1.f : 0.f);
}

void Tape::onReset(const ResetEvent& e) {
	Module::onReset(e);
	setSuperfast(false);
	playGate = false;
	speedRange = loooop::kSpeedSemitones;
	wowRate = 1;
	tapeHiss = true;
	transport.play(true);
	transport.choose(loooop::kTapeNormal);
	transport.settle();
	scrub.prime(params[SCRUB_PARAM].getValue() + inputs[SCRUB_INPUT].getVoltage() * 0.2f);
}

json_t* Tape::dataToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "playing", json_boolean(transport.playing()));
	json_object_set_new(rootJ, "superfast", json_boolean(superfast));
	json_object_set_new(rootJ, "speed", json_real(params[SPEED_PARAM].getValue()));
	json_object_set_new(rootJ, "playGate", json_boolean(playGate));
	json_object_set_new(rootJ, "speedRange", json_integer(speedRange));
	json_object_set_new(rootJ, "wowRate", json_integer(wowRate));
	json_object_set_new(rootJ, "tapeHiss", json_boolean(tapeHiss));
	return rootJ;
}

void Tape::dataFromJson(json_t* rootJ) {
	if (json_t* j = json_object_get(rootJ, "playing"))
		transport.play(json_is_true(j));
	if (json_t* j = json_object_get(rootJ, "superfast"))
		setSuperfast(json_is_true(j));
#ifndef METAMODULE
	// Rack loads the knobs first, limited to the range they had before
	if (json_t* j = json_object_get(rootJ, "speed"))
		paramQuantities[SPEED_PARAM]->setImmediateValue(json_number_value(j));
#endif
	if (json_t* j = json_object_get(rootJ, "playGate"))
		playGate = json_is_true(j);
	if (json_t* j = json_object_get(rootJ, "speedRange"))
		speedRange = clamp((int) json_integer_value(j), 0, loooop::kSpeedRanges - 1);
	if (json_t* j = json_object_get(rootJ, "wowRate"))
		wowRate = clamp((int) json_integer_value(j), 0, 2);
	if (json_t* j = json_object_get(rootJ, "tapeHiss"))
		tapeHiss = json_is_true(j);
}

struct TapeWidget : ModuleWidget {
	TapeWidget(Tape* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Tape.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/tape.yaml
		using T = Tape;
		addParam(createParamCentered<RoundHugeBlackKnob>(mm2px(Vec(25.4f, 28.f)), module, T::SCRUB_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(25.4f, 42.1f)), module, T::SCRUB_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(9.5f, 48.4f)), module, T::SPEED_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(41.3f, 48.4f)), module, T::INERTIA_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.5f, 58.2f)), module, T::SPEED_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(41.3f, 58.2f)), module, T::INERTIA_INPUT));

		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(9.5f, 76.8f)), module, T::WOW_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(25.4f, 76.8f)), module, T::DRIVE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(41.3f, 76.8f)), module, T::WEAR_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.5f, 86.6f)), module, T::WOW_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(25.4f, 86.6f)), module, T::DRIVE_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(41.3f, 86.6f)), module, T::WEAR_INPUT));

		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<GreenLight>>>(mm2px(Vec(9.5f, 105.5f)), module, T::PLAY_PARAM, T::PLAY_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(25.4f, 105.5f)), module, T::REVERSE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(41.3f, 105.5f)), module, T::CLICK_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.5f, 115.3f)), module, T::PLAY_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(25.4f, 115.3f)), module, T::REVERSE_INPUT));
	}

#ifndef METAMODULE
	// A knob turns only when its value changes, so when its range does, tell it
	bool shownSuperfast = false;
	void step() override {
		Tape* module = getModule<Tape>();
		if (module && module->superfast != shownSuperfast) {
			shownSuperfast = module->superfast;
			if (ParamWidget* knob = getParam(Tape::SPEED_PARAM)) {
				widget::Widget::ChangeEvent e;
				knob->onChange(e);
			}
		}
		ModuleWidget::step();
	}
#endif

	void appendContextMenu(Menu* menu) override {
		Tape* module = getModule<Tape>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("PLAY input takes", {"Trigger", "Gate"},
			[=]() { return module->playGate ? 1 : 0; },
			[=](int i) {
				withMenuUndo(module, "change PLAY input", [=]() { module->playGate = i == 1; });
			}));
		menu->addChild(createIndexSubmenuItem("SPEED CV range", {"1 semitone per speed", "+-5 V", "+-10 V", "0-5 V", "0-10 V"},
			[=]() { return module->speedRange.load(); },
			[=](int i) {
				withMenuUndo(module, "change SPEED CV range", [=]() { module->speedRange = i; });
			}));
		menu->addChild(createIndexSubmenuItem("Wow rate", {"0.5 Hz", "1 Hz", "2 Hz"},
			[=]() { return module->wowRate.load(); },
			[=](int i) {
				withMenuUndo(module, "change wow rate", [=]() { module->wowRate = i; });
			}));
		menu->addChild(createBoolMenuItem("Tape hiss", "",
			[=]() { return module->tapeHiss.load(); },
			[=](bool on) {
				withMenuUndo(module, "change tape hiss", [=]() { module->tapeHiss = on; });
			}));
		menu->addChild(createBoolMenuItem("Superfast", "",
			[=]() { return module->superfast.load(); },
			[=](bool on) {
				withMenuUndo(module, "change superfast", [=]() { module->setSuperfast(on); });
			}));
	}
};

Model* modelTape = createModel<Tape, TapeWidget>("Tape");
