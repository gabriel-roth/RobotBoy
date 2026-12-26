#include "Tape.hpp"
#include "ShapeGenerator.hpp"
#include "loooop/ExpanderChain.hpp"

Tape::Tape() {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configButton<LitButtonQuantity<>>(PLAY_PARAM, "Play")->text = [this]() {
		return std::string("Play: ") + (transport.playing() ? "Playing" : "Paused");
	};
	configButton(REVERSE_PARAM, "Reverse");
	static const char* const names[loooop::kTapeSpeeds] = {"-2x", "-1x", "-1/2x", "1/2x", "1x", "2x"};
	for (int i = 0; i < loooop::kTapeSpeeds; i++)
		configButton(SPEED_PARAM + i, names[i]);
	configParam(WOW_PARAM, 0.f, 1.f, 0.f, "Wow", "%", 0.f, 10.f);
	configParam(INERTIA_PARAM, 0.1f, 2.f, 0.5f, "Inertia", " s");
	configInput(PLAY_INPUT, "Play trigger");
	configInput(REVERSE_INPUT, "Reverse trigger");
	configInput(WOW_INPUT, "Wow CV");
	configInput(INERTIA_INPUT, "Inertia CV");
	configInput(HOLD_INPUT, "Hold");
	configInput(PREV_INPUT, "Previous trigger");
	configInput(NEXT_INPUT, "Next trigger");
	configInput(RANDOM_INPUT, "Random trigger");
	configInput(SELECT_INPUT, "Select CV");
	configInput(SPEED_INPUT, "Speed CV");
	configOutput(SPEED_OUTPUT, "Speed");
	configOutput(PLAYING_OUTPUT, "Playing");
	configOutput(CLICK_OUTPUT, "Click");
}

void Tape::clunk(float sampleRate) {
	click.fire(sampleRate);
	clicks.fetch_add(1, std::memory_order_relaxed);
}

void Tape::process(const ProcessArgs& args) {
	const bool settling = settleTime > 0.f;
	if (settling)
		settleTime -= args.sampleTime;

	// HOLD decides between play and pause while it's patched
	const bool held = inputs[HOLD_INPUT].isConnected() && !settling;
	bool changed = false;
	if (playTrigger.process(inputs[PLAY_INPUT].getVoltage(), 0.1f, 1.f) && !settling && !held)
		changed |= transport.play(!transport.playing());
	if (reverseTrigger.process(inputs[REVERSE_INPUT].getVoltage(), 0.1f, 1.f) && !settling) {
		transport.reverse();
		changed = true;
	}
	if (prevTrigger.process(inputs[PREV_INPUT].getVoltage(), 0.1f, 1.f) && !settling)
		changed |= transport.step(-1);
	if (nextTrigger.process(inputs[NEXT_INPUT].getVoltage(), 0.1f, 1.f) && !settling)
		changed |= transport.step(1);
	if (randomTrigger.process(inputs[RANDOM_INPUT].getVoltage(), 0.1f, 1.f) && !settling)
		changed |= transport.random(random::u32());
	holdGate.process(inputs[HOLD_INPUT].getVoltage(), 0.1f, 1.f);
	if (held)
		changed |= transport.play(holdGate.isHigh());
	if (changed)
		clunk(args.sampleRate);

	if (--countdown <= 0) {
		countdown = kControlInterval;
		control(args, settling);
	}
	speedOut += speedOutStep;
	outputs[SPEED_OUTPUT].setVoltage(speedOut);
	outputs[PLAYING_OUTPUT].setVoltage(transport.playing() ? 10.f : 0.f);
	outputs[CLICK_OUTPUT].setVoltage(click.next() * 5.f);
}

// Bypassed, it leaves the looper at its own speed
void Tape::processBypass(const ProcessArgs& args) {
	Module::processBypass(args);
	TapeLink::speed.store(1.f, std::memory_order_relaxed);
	gain.store(1.f, std::memory_order_relaxed);
}

void Tape::control(const ProcessArgs& args, bool settling) {
	const float dt = kControlInterval * args.sampleTime;
	const bool fast = superfast.load(std::memory_order_relaxed);

	host.store(loooop::findLooper(this), std::memory_order_relaxed);
	// The looper answers every control block of its own; allow it a few
	unserved = served.exchange(false, std::memory_order_relaxed) ? 0 : std::min(unserved + 1, 8);
	attached.store(unserved < 8, std::memory_order_relaxed);

	bool changed = false;
	if (playButton.process(params[PLAY_PARAM].getValue() > 0.5f) && !inputs[HOLD_INPUT].isConnected())
		changed |= transport.play(!transport.playing());
	if (reverseButton.process(params[REVERSE_PARAM].getValue() > 0.5f)) {
		transport.reverse();
		changed = true;
	}
	for (int i = 0; i < loooop::kTapeSpeeds; i++)
		if (speedButtons[i].process(params[SPEED_PARAM + i].getValue() > 0.5f))
			changed |= transport.choose(i);

	// SELECT counts when its voltage moves on, or a cable goes in
	const bool patched = inputs[SELECT_INPUT].isConnected();
	const float select = inputs[SELECT_INPUT].getVoltage();
	if (settling)
		selector.prime(0.f, select);
	else {
		if (patched && !selectPatched)
			selector.forget();
		if (patched && selector.process(0.f, select))
			changed |= transport.choose(selector.number());
	}
	selectPatched = patched;
	if (changed)
		clunk(args.sampleRate);

	// The tape follows a hand on the reel within a twentieth of a second
	const bool hand = handOn.load(std::memory_order_relaxed);
	if (hand) {
		if (!handWasOn)
			handFollowed = handTape.load(std::memory_order_relaxed);
		const float s = clamp((handTape.load(std::memory_order_relaxed) - handFollowed) * 20.f, -8.f, 8.f);
		handFollowed += s * dt;
		transport.hold(s);
	}
	else {
		const float inertia = params[INERTIA_PARAM].getValue() + inputs[INERTIA_INPUT].getVoltage() * 0.4f;
		transport.advance(dt, clamp(inertia, 0.1f, 4.f), fast);
	}
	handWasOn = hand;

	float speed = transport.speed();
	const float wow = clamp(params[WOW_PARAM].getValue() + inputs[WOW_INPUT].getVoltage() * 0.2f, 0.f, 2.f);
	wowPhase += kWowRates[wowRate.load(std::memory_order_relaxed)] * dt;
	if (wowPhase >= 1.f)
		wowPhase -= 1.f;
	if (wow > 0.f)
		speed *= 1.f + 0.1f * wow * std::sin(2.f * float(M_PI) * wowPhase);
	speed = clamp(speed + inputs[SPEED_INPUT].getVoltage() * 0.2f, -kMaxSpeed, kMaxSpeed);

	// `speed` is this module's half of the link; the local one shadows it
	TapeLink::speed.store(speed, std::memory_order_relaxed);
	gain.store(loooop::tapeGain(speed), std::memory_order_relaxed);
	speedOutStep = (clamp(speed * 5.f, -10.f, 10.f) - speedOut) * (1.f / kControlInterval);

	shownSpeed.store(speed, std::memory_order_relaxed);
	float turn = reelTurn.load(std::memory_order_relaxed) + speed * kReelTurns * dt;
	turn -= std::floor(turn);
	reelTurn.store(turn, std::memory_order_relaxed);

	// The chosen speed is lit, dimly while paused
	lights[PLAY_LIGHT].setBrightness(transport.playing() ? 1.f : 0.f);
	for (int i = 0; i < loooop::kTapeSpeeds; i++)
		lights[SPEED_LIGHT + i].setBrightness(i != transport.choice() ? 0.f : transport.playing() ? 1.f : 0.25f);
}

void Tape::onReset(const ResetEvent& e) {
	Module::onReset(e);
	superfast = false;
	clicksToMix = false;
	wowRate = 1;
	transport.play(true);
	transport.choose(loooop::kTapeNormal);
	transport.settle(false);
}

json_t* Tape::dataToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "playing", json_boolean(transport.playing()));
	json_object_set_new(rootJ, "speed", json_integer(transport.choice()));
	json_object_set_new(rootJ, "superfast", json_boolean(superfast));
	json_object_set_new(rootJ, "wowRate", json_integer(wowRate));
	json_object_set_new(rootJ, "clicksToMix", json_boolean(clicksToMix));
	return rootJ;
}

void Tape::dataFromJson(json_t* rootJ) {
	if (json_t* j = json_object_get(rootJ, "playing"))
		transport.play(json_is_true(j));
	if (json_t* j = json_object_get(rootJ, "speed"))
		transport.choose((int) json_integer_value(j));
	if (json_t* j = json_object_get(rootJ, "superfast"))
		superfast = json_is_true(j);
	if (json_t* j = json_object_get(rootJ, "wowRate"))
		wowRate = clamp((int) json_integer_value(j), 0, 2);
	if (json_t* j = json_object_get(rootJ, "clicksToMix"))
		clicksToMix = json_is_true(j);
	// A saved tape is already up to speed
	transport.settle(superfast);
}

// Two reels turning with the tape, its speed, and whether it's playing. In
// Rack the reels can be dragged to move the tape by hand.
struct ReelDisplay : shapeui::Screen {
	Tape* module = nullptr;
	static constexpr float kReel = 0.27f;   // radius, of the height

	Vec reel(int i) const {
		return Vec(box.size.x * (i ? 0.74f : 0.26f), box.size.y * 0.33f);
	}

	void circle(NVGcontext* vg, Vec c, float r, NVGcolor color) {
		nvgBeginPath(vg);
		nvgCircle(vg, c.x, c.y, r);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgFill(vg);
	}

	void text(NVGcontext* vg, float x, float y, int align, NVGcolor color, const std::string& s) {
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgText(vg, x, y, s.c_str(), nullptr);
	}

	void drawScreen(NVGcontext* vg) override {
		const float w = box.size.x, h = box.size.y, r = h * kReel, pad = w * 0.06f;
		const float turn = module ? module->reelTurn.load(std::memory_order_relaxed) : 0.1f;
		const float speed = module ? module->shownSpeed.load(std::memory_order_relaxed) : 1.f;

		// The tape, along the bottom from reel to reel
		nvgBeginPath(vg);
		nvgRect(vg, reel(0).x, reel(0).y + r - h * 0.012f, reel(1).x - reel(0).x, h * 0.024f);
		nvgFillColor(vg, shapeui::screenColor(shapeui::mutedColor()));
		nvgFill(vg);
		for (int i = 0; i < 2; i++) {
			const Vec c = reel(i);
			circle(vg, c, r, shapeui::mutedColor());
			for (int k = 0; k < 3; k++) {
				const float a = 2.f * float(M_PI) * (turn + k / 3.f);
				circle(vg, c.plus(Vec(std::cos(a), std::sin(a)).mult(r * 0.58f)), r * 0.27f, shapeui::backgroundColor());
			}
			circle(vg, c, r * 0.12f, shapeui::backgroundColor());
		}

		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		shapeui::fontSize(vg, w * 0.1f);
		const bool playing = !module || module->transport.playing();
		text(vg, pad, h * 0.88f, NVG_ALIGN_LEFT, shapeui::inkColor(), playing ? "play" : "pause");
		if (module && !module->attached)
			text(vg, w * 0.5f, h * 0.7f, NVG_ALIGN_CENTER, shapeui::mutedColor(), "no looper");
		text(vg, w - pad, h * 0.88f, NVG_ALIGN_RIGHT, shapeui::inkColor(), string::f("%.2fx", std::fabs(speed) < 0.005f ? 0.f : speed));
	}

#ifndef METAMODULE
	int dragged = -1;   // the reel under the hand
	Vec dragPos;

	void onButton(const ButtonEvent& e) override {
		if (module && e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			dragged = -1;
			for (int i = 0; i < 2; i++)
				if (e.pos.minus(reel(i)).norm() <= box.size.y * kReel)
					dragged = i;
			if (dragged >= 0) {
				dragPos = e.pos;
				e.consume(this);
				return;
			}
		}
		Screen::onButton(e);
	}
	void onDragStart(const DragStartEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && dragged >= 0)
			module->handOn = true;
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (!module || dragged < 0)
			return;
		const Vec from = dragPos.minus(reel(dragged));
		dragPos = dragPos.plus(e.mouseDelta.div(getAbsoluteZoom()));
		const Vec to = dragPos.minus(reel(dragged));
		if (from.norm() < 1.f || to.norm() < 1.f)
			return;   // too near the hub to say which way
		const float turns = std::atan2(from.x * to.y - from.y * to.x, from.x * to.x + from.y * to.y) / (2.f * float(M_PI));
		module->handTape = module->handTape + turns / Tape::kReelTurns;
	}
	void onDragEnd(const DragEndEvent& e) override {
		dragged = -1;
		if (module)
			module->handOn = false;
	}
#endif
};

struct TapeWidget : ModuleWidget {
	TapeWidget(Tape* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Tape.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/tape.yaml. The display is 4:3, to fill
		// MetaModule's screen
		ReelDisplay* display = createWidget<ReelDisplay>(mm2px(Vec(1.5, 13.0)));
		display->box.size = mm2px(Vec(47.8, 35.85));
		display->module = module;
		addChild(display);

		using T = Tape;
		static constexpr float x4[4] = {7.9f, 19.57f, 31.23f, 42.9f};
		static constexpr float x5[5] = {5.9f, 15.65f, 25.4f, 35.15f, 44.9f};
		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<GreenLight>>>(mm2px(Vec(x4[0], 74.0)), module, T::PLAY_PARAM, T::PLAY_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x4[1], 74.0)), module, T::REVERSE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x4[2], 74.0)), module, T::WOW_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x4[3], 74.0)), module, T::INERTIA_PARAM));
		for (int i = 0; i < 4; i++)
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x4[i], 85.0)), module, T::PLAY_INPUT + i));
		for (int i = 0; i < loooop::kTapeSpeeds; i++)
			addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<WhiteLight>>>(
				mm2px(Vec(5.9f + 7.8f * i, 58.5)), module, T::SPEED_PARAM + i, T::SPEED_LIGHT + i));
		for (int i = 0; i < 5; i++)
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x5[i], 101.0)), module, T::HOLD_INPUT + i));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x5[0], 116.0)), module, T::SPEED_INPUT));
		for (int i = 0; i < 3; i++)
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x5[2 + i], 116.0)), module, T::SPEED_OUTPUT + i));
	}

	void appendContextMenu(Menu* menu) override {
		Tape* module = getModule<Tape>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Wow rate", {"0.5 Hz", "1 Hz", "2 Hz"},
			[=]() { return module->wowRate.load(); },
			[=](int i) {
				withMenuUndo(module, "change wow rate", [=]() { module->wowRate = i; });
			}));
		menu->addChild(createBoolMenuItem("Double speeds run at 4x", "",
			[=]() { return module->superfast.load(); },
			[=](bool on) {
				withMenuUndo(module, "change double speeds", [=]() { module->superfast = on; });
			}));
		menu->addChild(createBoolMenuItem("Button clicks in the looper's mix", "",
			[=]() { return module->clicksToMix.load(); },
			[=](bool on) {
				withMenuUndo(module, "change button clicks", [=]() { module->clicksToMix = on; });
			}));
	}
};

Model* modelTape = createModel<Tape, TapeWidget>("Tape");
