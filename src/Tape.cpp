#include "Tape.hpp"
#include "ShapeGenerator.hpp"
#include "loooop/ExpanderChain.hpp"

static const std::vector<std::string> kSpeedNames = {"-4x", "-2x", "-1x", "-1/2x", "1/2x", "1x", "2x", "4x"};

Tape::Tape() {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configSwitch(SPEED_PARAM, 0.f, loooop::kTapeSpeeds - 1, loooop::kTapeNormal, "Speed", kSpeedNames);
	configButton<LitButtonQuantity<>>(PLAY_PARAM, "Play")->text = [this]() {
		return std::string("Play: ") + (transport.playing() ? "Playing" : "Paused");
	};
	configButton(REVERSE_PARAM, "Reverse");
	configParam(WOW_PARAM, 0.f, 1.f, 0.f, "Wow", "%", 0.f, 10.f);
	configParam(INERTIA_PARAM, 0.1f, 2.f, 0.5f, "Inertia", " s");
	configParam(CLICK_PARAM, 0.f, 1.f, 0.25f, "Click level", "%", 0.f, 100.f);
	configInput(SELECT_INPUT, "Select CV");
	configInput(MOD_INPUT, "Speed mod");
	configInput(PLAY_INPUT, "Play");
	configInput(REVERSE_INPUT, "Reverse trigger");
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
}

void Tape::control(const ProcessArgs& args, bool settling) {
	const float dt = kControlInterval * args.sampleTime;
	const bool fast = superfast.load(std::memory_order_relaxed);

	host.store(loooop::findLooper(this), std::memory_order_relaxed);
	// The looper answers every control block of its own; allow it a few
	unserved = served.exchange(false, std::memory_order_relaxed) ? 0 : std::min(unserved + 1, 8);
	attached.store(unserved < 8, std::memory_order_relaxed);
	clickLevel.store(params[CLICK_PARAM].getValue(), std::memory_order_relaxed);

	bool changed = false;
	const bool gated = playGate.load(std::memory_order_relaxed) && inputs[PLAY_INPUT].isConnected();
	if (playButton.process(params[PLAY_PARAM].getValue() > 0.5f) && !gated)
		changed |= transport.play(!transport.playing());
	if (reverseButton.process(params[REVERSE_PARAM].getValue() > 0.5f)) {
		reverse();
		changed = true;
	}

	// SELECT turns the knob when its voltage moves on, or a cable goes in
	const bool patched = inputs[SELECT_INPUT].isConnected();
	const float select = loooop::tapeSelectPosition(selectRange.load(std::memory_order_relaxed),
		inputs[SELECT_INPUT].getVoltage(), fast);
	if (settling)
		selector.prime(select, 0.f);
	else {
		if (patched && !selectPatched)
			selector.forget();
		if (patched && selector.process(select, 0.f))
			params[SPEED_PARAM].setValue(float(selector.number()));
	}
	selectPatched = patched;
	changed |= transport.choose(clamp(int(params[SPEED_PARAM].getValue() + 0.5f),
		loooop::tapeFirst(fast), loooop::tapeLast(fast)));

	if (settling)
		transport.settle();   // a saved tape is already up to speed
	else if (changed)
		clunk();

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
		transport.advance(dt, clamp(inertia, 0.1f, 4.f));
	}
	handWasOn = hand;

	float speed = transport.speed();
	const float wow = clamp(params[WOW_PARAM].getValue() + inputs[WOW_INPUT].getVoltage() * 0.2f, 0.f, 2.f);
	wowPhase += kWowRates[wowRate.load(std::memory_order_relaxed)] * dt;
	if (wowPhase >= 1.f)
		wowPhase -= 1.f;
	if (wow > 0.f)
		speed *= 1.f + 0.1f * wow * std::sin(2.f * float(M_PI) * wowPhase);
	speed = clamp(speed + inputs[MOD_INPUT].getVoltage() * 0.2f, -kMaxSpeed, kMaxSpeed);

	// `speed` is this module's half of the link; the local one shadows it
	TapeLink::speed.store(speed, std::memory_order_relaxed);
	gain.store(loooop::tapeGain(speed), std::memory_order_relaxed);

	shownSpeed.store(speed, std::memory_order_relaxed);
	float turn = reelTurn.load(std::memory_order_relaxed) + speed * kReelTurns * dt;
	turn -= std::floor(turn);
	reelTurn.store(turn, std::memory_order_relaxed);
	lights[PLAY_LIGHT].setBrightness(transport.playing() ? 1.f : 0.f);
}

void Tape::onReset(const ResetEvent& e) {
	Module::onReset(e);
	setSuperfast(false);
	playGate = false;
	selectRange = loooop::kSelectSemitones;
	wowRate = 1;
	transport.play(true);
	transport.choose(loooop::kTapeNormal);
	transport.settle();
}

json_t* Tape::dataToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "playing", json_boolean(transport.playing()));
	json_object_set_new(rootJ, "superfast", json_boolean(superfast));
	json_object_set_new(rootJ, "speed", json_real(params[SPEED_PARAM].getValue()));
	json_object_set_new(rootJ, "playGate", json_boolean(playGate));
	json_object_set_new(rootJ, "selectRange", json_integer(selectRange));
	json_object_set_new(rootJ, "wowRate", json_integer(wowRate));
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
	if (json_t* j = json_object_get(rootJ, "selectRange"))
		selectRange = clamp((int) json_integer_value(j), 0, loooop::kSelectRanges - 1);
	if (json_t* j = json_object_get(rootJ, "wowRate"))
		wowRate = clamp((int) json_integer_value(j), 0, 2);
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
		static constexpr float x[4] = {7.9f, 19.57f, 31.23f, 42.9f};
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(x[0], 65.0)), module, T::SPEED_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[1], 65.0)), module, T::SELECT_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[2], 65.0)), module, T::MOD_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x[3], 65.0)), module, T::CLICK_PARAM));
		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<GreenLight>>>(mm2px(Vec(x[0], 92.0)), module, T::PLAY_PARAM, T::PLAY_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x[1], 92.0)), module, T::REVERSE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x[2], 92.0)), module, T::WOW_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x[3], 92.0)), module, T::INERTIA_PARAM));
		for (int i = 0; i < 4; i++)
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[i], 106.0)), module, T::PLAY_INPUT + i));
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
		menu->addChild(createIndexSubmenuItem("SELECT range", {"1 semitone per speed", "+-5 V", "+-10 V", "0-5 V", "0-10 V"},
			[=]() { return module->selectRange.load(); },
			[=](int i) {
				withMenuUndo(module, "change SELECT range", [=]() { module->selectRange = i; });
			}));
		menu->addChild(createIndexSubmenuItem("Wow rate", {"0.5 Hz", "1 Hz", "2 Hz"},
			[=]() { return module->wowRate.load(); },
			[=](int i) {
				withMenuUndo(module, "change wow rate", [=]() { module->wowRate = i; });
			}));
		menu->addChild(createBoolMenuItem("Superfast", "",
			[=]() { return module->superfast.load(); },
			[=](bool on) {
				withMenuUndo(module, "change superfast", [=]() { module->setSuperfast(on); });
			}));
	}
};

Model* modelTape = createModel<Tape, TapeWidget>("Tape");
