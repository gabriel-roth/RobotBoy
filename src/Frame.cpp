#include "Frame.hpp"
#include "ShapeGenerator.hpp"
#include "loooop/ExpanderChain.hpp"
#include "loooop/LooperModuleDSP.hpp"
#include "loooop/HeadColors.hpp"

using loooop::Keyframe;
using loooop::KeyframeBank;

Frame::Frame() {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configButton(FIRST_PARAM, "First");
	configButton(PREV_PARAM, "Previous");
	configButton(NEXT_PARAM, "Next");
	configButton(RANDOM_PARAM, "Random");
	configButton(SAVE_PARAM, "Save");
	configButton(UPDATE_PARAM, "Update");
	configButton(RESET_PARAM, "Reset");
	configButton(DELETE_PARAM, "Delete");
	ParamQuantity* select = configParam(SELECT_PARAM, 1.f, KeyframeBank::kMax, 1.f, "Select");
	select->snapEnabled = true;
	select->randomizeEnabled = false;
	configParam<GlideQuantity>(GLIDE_PARAM, 0.f, 1.f, 0.f, "Glide", " s")->randomizeEnabled = false;
	configInput(FIRST_INPUT, "First trigger");
	configInput(PREV_INPUT, "Previous trigger");
	configInput(NEXT_INPUT, "Next trigger");
	configInput(RANDOM_INPUT, "Random trigger");
	configInput(SAVE_INPUT, "Save trigger");
	configInput(UPDATE_INPUT, "Update trigger");
	configInput(RESET_INPUT, "Reset trigger");
	configInput(SELECT_INPUT, "Select CV");
	configInput(GLIDE_INPUT, "Glide CV");
}

void Frame::findHost() {
	const loooop::LooperHost* found = loooop::findLooper(this);
	if (found == host.load(std::memory_order_relaxed))
		return;
	nowHeads.store(0, std::memory_order_relaxed);   // until the new one sends its knobs
	gliding.store(false, std::memory_order_relaxed);
	host.store(found, std::memory_order_relaxed);
}

void Frame::recallCurrent() {
	const int i = bank.current();
	if (i >= 0)   // the menu can empty the bank from the other thread
		recall(bank.frame(i));
}

void Frame::press(int button) {
	bool changed = false;
	switch (button) {
		case FIRST_PARAM: changed = bank.select(0); break;
		case PREV_PARAM: changed = bank.step(-1); break;
		case NEXT_PARAM: changed = bank.step(1); break;
		case RANDOM_PARAM: changed = bank.random(random::u32()); break;
		case SAVE_PARAM: bank.save(knobs()); break;
		case UPDATE_PARAM: bank.update(knobs()); break;
		case RESET_PARAM: changed = bank.current() >= 0; break;
		// The keyframe that takes the deleted one's place is recalled
		case DELETE_PARAM: changed = bank.remove() && bank.count() > 0; break;
	}
	if (changed)
		recallCurrent();
}

void Frame::process(const ProcessArgs& args) {
	const bool settling = settleTime > 0.f;
	if (settling)
		settleTime -= args.sampleTime;

	// The triggers and buttons are followed all the time, but only count
	// while there's a looper
	const bool live = attached() && !settling;
	for (int i = 0; i < kTriggers; i++)
		if (triggers[i].process(inputs[i].getVoltage(), 0.1f, 1.f) && live)
			press(i);

	if (--countdown > 0)
		return;
	countdown = kControlInterval;
	findHost();
	const float glide = clamp(params[GLIDE_PARAM].getValue() + inputs[GLIDE_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
	glideSeconds.store(glide < 0.01f ? 0.f : glideAt(glide), std::memory_order_relaxed);
	for (int i = 0; i < kButtons; i++)
		if (buttons[i].process(params[i].getValue() > 0.5f) && live)
			press(i);
	const float knob = params[SELECT_PARAM].getValue() - 1.f, cv = inputs[SELECT_INPUT].getVoltage();
	if (!live)
		selector.prime(knob, cv);
	else if (selector.process(knob, cv) && bank.select(selector.number()))
		recallCurrent();
}

void Frame::onReset(const ResetEvent& e) {
	Module::onReset(e);
	bank.clear();
	recallKnobs = loooop::kAllKnobs;
	restart = true;
}

// A keyframe is a list of its values: 4 for Löp, 24 for Loooop.
json_t* Frame::dataToJson() {
	json_t* rootJ = json_object();
	json_t* framesJ = json_array();
	for (int i = 0; i < bank.count(); i++) {
		const Keyframe& f = bank.frame(i);
		json_t* frameJ = json_array();
		for (int h = 0; h < loooop::kKeyframeHeads; h++)
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				if (f.has(h, k))   // six decimals, to keep the patch small
					json_array_append_new(frameJ, json_real(std::round(f.values[f.index(h, k)] * 1e6) / 1e6));
		json_array_append_new(framesJ, frameJ);
	}
	json_object_set_new(rootJ, "keyframes", framesJ);
	json_object_set_new(rootJ, "current", json_integer(bank.current()));
	json_object_set_new(rootJ, "recallKnobs", json_integer(recallKnobs));
	json_object_set_new(rootJ, "restart", json_boolean(restart));
	return rootJ;
}

void Frame::dataFromJson(json_t* rootJ) {
	json_t* framesJ = json_object_get(rootJ, "keyframes");
	bank.clear();
	for (size_t i = 0; i < json_array_size(framesJ); i++) {
		json_t* frameJ = json_array_get(framesJ, i);
		Keyframe f;
		f.heads = json_array_size(frameJ) > loooop::KF_KNOBS ? loooop::kKeyframeHeads : 1;
		size_t n = 0;
		for (int h = 0; h < loooop::kKeyframeHeads; h++)
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				if (f.has(h, k))
					f.values[f.index(h, k)] = loooop::keyframeClamp(k, (float) json_number_value(json_array_get(frameJ, n++)));
		bank.save(f);
	}
	if (json_t* j = json_object_get(rootJ, "current"))
		bank.select((int) json_integer_value(j));
	if (json_t* j = json_object_get(rootJ, "recallKnobs"))
		recallKnobs = (int) json_integer_value(j) & loooop::kAllKnobs;
	if (json_t* j = json_object_get(rootJ, "restart"))
		restart = json_is_true(j);
}

// The current keyframe's number, how many there are, whether the knobs have
// moved off it, and each playhead's window in it (without Grid and jitter).
struct FrameDisplay : shapeui::Screen {
	Frame* module = nullptr;

	void text(NVGcontext* vg, float x, float y, float px, int align, NVGcolor color, const std::string& s) {
		shapeui::fontSize(vg, px);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgText(vg, x, y, s.c_str(), nullptr);
	}

	void rect(NVGcontext* vg, float x, float y, float w, float h, NVGcolor color) {
		nvgBeginPath(vg);
		nvgRect(vg, x, y, w, h);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgFill(vg);
	}

	// A playhead's window as a bar pointed the way it plays, its color fuller
	// the faster. One that stands still has no point. left and right are the
	// track's ends.
	void playhead(NVGcontext* vg, float x, float y, float w, float h, float left, float right,
	              float speed, const loooop::HeadColor& c) {
		const float gray = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b;
		const float fullness = 0.1f + 0.9f * std::min(std::fabs(speed) * 0.5f, 1.f);   // full at 2x
		auto mix = [&](float v) { return (unsigned char) (gray + (v - gray) * fullness); };
		const NVGcolor color = nvgRGB(mix(c.r), mix(c.g), mix(c.b));
		if (speed == 0.f) {
			rect(vg, x, y, w, h, color);
			return;
		}
		// A window shorter than the point shows as just the point
		const float point = h * 0.7f;
		if (w < point) {
			x = clamp(x + (w - point) / 2.f, left, right - point);
			w = point;
		}
		const bool forward = speed > 0.f;
		const float tip = forward ? x + w : x, tail = forward ? x : x + w;
		const float shoulder = forward ? tip - point : tip + point;
		nvgBeginPath(vg);
		nvgMoveTo(vg, tail, y);
		nvgLineTo(vg, shoulder, y);
		nvgLineTo(vg, tip, y + h / 2.f);
		nvgLineTo(vg, shoulder, y + h);
		nvgLineTo(vg, tail, y + h);
		nvgClosePath(vg);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgFill(vg);
	}

	void drawScreen(NVGcontext* vg) override {
		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		const float w = box.size.x, h = box.size.y, pad = w * 0.06f;

		// In the module browser, an example
		Keyframe f;
		f.heads = 4;
		f.values = {0.5f, 0.25f, 1, 0, 0, 0, 0.2f, 0.7f, -2, 0, 0, 0, 0.35f, 0.5f, 0.5f, 0, 0, 0, 0.12f, 0.12f, -1};
		int current = 2, count = 8;
		const char* message = nullptr;
		const char* status = "";
		if (module) {
			count = module->bank.count();
			current = std::min(module->bank.current(), count - 1);
			if (!module->attached())
#ifdef METAMODULE
				message = "Add from the\nExpanders menu\nof Loooop or Lop";
#else
				message = "Place beside\nLoooop or Lop";
#endif
			else if (current < 0)
				message = "Save adds\na keyframe";
			else {
				f = module->bank.frame(current);
				if (module->gliding)
					status = "gliding";
				else if (!f.matches(module->knobs(), module->recallKnobs))
					status = "edited";
			}
		}
		if (message) {
			// A line at a time: MetaModule doesn't wrap text
			const float px = w * 0.1f;
			std::vector<std::string> lines = string::split(message, "\n");
			for (size_t i = 0; i < lines.size(); i++)
				text(vg, w / 2.f, h / 2.f + (i - (lines.size() - 1) / 2.f) * px * 1.3f, px,
				     NVG_ALIGN_CENTER, shapeui::mutedColor(), lines[i]);
			return;
		}

		const float big = h * 0.36f, small = w * 0.1f, y = h * 0.25f;
		const std::string number = std::to_string(current + 1);
		text(vg, pad, y, big, NVG_ALIGN_LEFT, shapeui::inkColor(), number);
		text(vg, pad + shapeui::textWidth(big, number.size()) + small * 0.3f, y + big * 0.18f, small,
		     NVG_ALIGN_LEFT, shapeui::mutedColor(), "/" + std::to_string(count));
		text(vg, w - pad, y + big * 0.18f, small, NVG_ALIGN_RIGHT, shapeui::mutedColor(), status);

		const float top = h * 0.5f, lane = (h - pad - top) / f.heads, track = w - 2.f * pad;
		const float bar = std::min(lane * 0.6f, h * 0.12f);
		for (int i = 0; i < f.heads; i++) {
			const float ly = top + lane * i + (lane - bar) / 2.f;
			rect(vg, pad, ly, track, bar, shapeui::gridColor());
			const float size = std::max(f.values[f.index(i, loooop::KF_SIZE)], 0.01f);
			const float start = clamp(f.values[f.index(i, loooop::KF_POSITION)] - size / 2.f, 0.f, 1.f - size);
			const loooop::HeadColor& c = loooop::kHeadColors[i];
			playhead(vg, pad + start * track, ly, size * track, bar, pad, pad + track,
			         loooop::applySpeedNotch(f.values[f.index(i, loooop::KF_SPEED)]), c);
		}
	}
};

struct FrameWidget : ModuleWidget {
	FrameWidget(Frame* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Frame.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/frame.yaml. The display is 4:3, to
		// fill MetaModule's screen
		FrameDisplay* display = createWidget<FrameDisplay>(mm2px(Vec(1.5, 13.0)));
		display->box.size = mm2px(Vec(47.8, 35.85));
		display->module = module;
		addChild(display);

		using F = Frame;
		static constexpr float x[4] = {7.9f, 19.57f, 31.23f, 42.9f};
		static const int recallButtons[4] = {F::FIRST_PARAM, F::PREV_PARAM, F::NEXT_PARAM, F::RANDOM_PARAM};
		static const int recallInputs[4] = {F::FIRST_INPUT, F::PREV_INPUT, F::NEXT_INPUT, F::RANDOM_INPUT};
		static const int editButtons[4] = {F::SAVE_PARAM, F::UPDATE_PARAM, F::RESET_PARAM, F::DELETE_PARAM};
		for (int i = 0; i < 4; i++) {
			addParam(createParamCentered<VCVButton>(mm2px(Vec(x[i], 60.0)), module, recallButtons[i]));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[i], 70.0)), module, recallInputs[i]));
			addParam(createParamCentered<VCVButton>(mm2px(Vec(x[i], 85.5)), module, editButtons[i]));
		}
		for (int i = 0; i < 3; i++)   // DELETE has no jack
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[i], 95.5)), module, F::SAVE_INPUT + i));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(x[0], 114.0)), module, F::SELECT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[1], 114.0)), module, F::SELECT_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x[2], 114.0)), module, F::GLIDE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[3], 114.0)), module, F::GLIDE_INPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Frame* module = getModule<Frame>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Recall", "", [=](Menu* sub) {
			static const char* const names[loooop::KF_KNOBS] = {"Size", "Position", "Speed", "Jitter", "Pan", "Level"};
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				sub->addChild(createBoolMenuItem(names[k], "",
					[=]() { return module->recallKnobs.load() >> k & 1; },
					[=](bool on) {
						withMenuUndo(module, "change recalled knobs", [=]() {
							const int bit = 1 << k, all = module->recallKnobs;
							module->recallKnobs = on ? all | bit : all & ~bit;
						});
					}));
		}));
		menu->addChild(createBoolMenuItem("Restart playheads", "",
			[=]() { return module->restart.load(); },
			[=](bool on) {
				withMenuUndo(module, "change playhead restart", [=]() { module->restart = on; });
			}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Delete all keyframes", "",
			[=]() { withMenuUndo(module, "delete all keyframes", [=]() { module->bank.clear(); }); },
			module->bank.count() == 0));
	}
};

Model* modelFrame = createModel<Frame, FrameWidget>("Frame");
