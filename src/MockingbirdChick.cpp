#include "MockingbirdChick.hpp"
#include "ShapeGenerator.hpp"

#include <utility>

// The ON button's light. Rack's RedGreenBlueLight mixes a yellow-green and a
// cyan, not pure primaries, and adds the light over the button's grey cap:
// both wash colors out. This one mixes pure red, green and blue and, while
// lit, draws on a black disc, so it shows the display's colors.
struct ChickLight : ModuleLightWidget {
	int channel = 0;
	ChickLight() {
		addBaseColor(nvgRGB(0xff, 0, 0));
		addBaseColor(nvgRGB(0, 0xff, 0));
		addBaseColor(nvgRGB(0, 0, 0xff));
	}
	// In the module browser (no module) Rack lights every color, which mixes
	// to white: show the channel's color instead
	void step() override {
		ModuleLightWidget::step();
		if (!module)
			color = chick::color(channel);
	}
	void drawBackground(const DrawArgs& args) override {
		// Off is alpha 0: Rack leaves a base color in rgb
		if (color.a <= 0.f)
			return;
		float r = std::min(box.size.x, box.size.y) / 2.f;
		nvgBeginPath(args.vg);
		nvgCircle(args.vg, r, r, r);
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgFill(args.vg);
	}
};

// A channel's readout: the step its Select picks, in the channel's color.
// Dimmed while it edits nothing: the channel off, the step past the end of
// the sequence, or the Chick not attached to a Mockingbird. Inverted (a
// block of the color, the number in the screen's own) while Mockingbird
// plays the step.
struct ChickReadout : shapeui::Screen {
	MockingbirdChick* module = nullptr;
	int channel = 0;

	ChickReadout() {
		// Square corners inside the plate
		radiusMm = 0.f;
	}

	void drawScreen(NVGcontext* vg) override {
		int step = channel + 1;
		bool live = false, playing = false;
		if (module) {
			step = module->selectedStep(channel);
			live = module->active && module->on(channel) && step <= module->hostCount.load(std::memory_order_relaxed);
			playing = module->active && step == module->playStep.load(std::memory_order_relaxed);
		}
		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		shapeui::fontSize(vg, mm2px(3.4f));
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		NVGcolor c = chick::color(channel);
		// The module browser shows them lit
		if (module && !live)
			c = nvgTransRGBAf(c, 0.35f);
		if (playing) {
			nvgBeginPath(vg);
			nvgRect(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgFillColor(vg, shapeui::screenColor(c));
			nvgFill(vg);
			c = shapeui::backgroundColor();
		}
		nvgFillColor(vg, shapeui::screenColor(c));
		std::string text = std::to_string(step);
		nvgText(vg, box.size.x / 2.f, box.size.y / 2.f, text.c_str(), nullptr);
	}
};

#ifdef METAMODULE
// MetaModule's firmware turns a latching button with an RGB light into a
// momentary one, but keeps a latching button with a one-color light: so
// there each channel's light is one color, its own, made when the light is
// (the firmware reads the color as it builds the element)
template <int Channel>
struct ChickMonoLight : ModuleLightWidget {
	ChickMonoLight() {
		addBaseColor(chick::color(Channel));
	}
};

template <int Channel>
static void addOnButton(ModuleWidget* w, Vec pos, Module* module) {
	w->addParam(createLightParamCentered<VCVLightBezelLatch<ChickMonoLight<Channel>>>(pos, module,
		MockingbirdChick::onParam(Channel), MockingbirdChick::ON_LIGHT + 3 * Channel));
}

template <int... C>
static void addOnButtons(ModuleWidget* w, Module* module, std::integer_sequence<int, C...>) {
	(addOnButton<C>(w, mm2px(Vec(15.0, 30.f + 12.25f * C)), module), ...);
}
#endif

// The panel: reset and down / up 8 beside the title, then eight rows of ON, a step readout, SELECT, EDIT, EDIT CV and its amount
struct MockingbirdChickWidget : ModuleWidget {
	MockingbirdChickWidget(MockingbirdChick* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/MockingbirdChick.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/mockingbird-chick.yaml
		using M = MockingbirdChick;
		// Beside the title: reset every Select
		addParam(createParamCentered<TL1105>(mm2px(Vec(48.6, 11.8)), module, M::SELECT_RESET_PARAM));
		// Beside the title: all Selects down / up 8
		addParam(createParamCentered<TL1105>(mm2px(Vec(63.58, 11.8)), module, M::PAGE_DOWN_PARAM));
		addParam(createParamCentered<TL1105>(mm2px(Vec(72.60, 11.8)), module, M::PAGE_UP_PARAM));
#ifdef METAMODULE
		addOnButtons(this, module, std::make_integer_sequence<int, chick::kChannels>());
#endif
		for (int i = 0; i < chick::kChannels; i++) {
			float y = 30.f + 12.25f * i;
#ifndef METAMODULE
			auto* on = createLightParamCentered<VCVLightBezelLatch<ChickLight>>(mm2px(Vec(15.0, y)), module, M::onParam(i), M::ON_LIGHT + 3 * i);
			static_cast<ChickLight*>(on->getLight())->channel = i;
			addParam(on);
#endif
			ChickReadout* readout = createWidget<ChickReadout>(mm2px(Vec(21.68, y - 2.8f)));
			readout->box.size = mm2px(Vec(8.0, 5.6));
			readout->module = module;
			readout->channel = i;
			addChild(readout);
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(37.56, y)), module, M::selectParam(i)));
			addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(50.36, y)), module, M::editParam(i)));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(63.16, y)), module, M::EDIT_INPUT + i));
			addParam(createParamCentered<Trimpot>(mm2px(Vec(72.16, y)), module, M::attenParam(i)));
		}
	}

	void appendContextMenu(Menu* menu) override {
		MockingbirdChick* module = dynamic_cast<MockingbirdChick*>(this->module);
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		// ASCII only: MetaModule's menu font has no plus-minus sign
		std::vector<std::string> labels = {"Follow Mockingbird"};
		for (int i = 1; i < chick::kNumEditSpans; i++)
			labels.push_back(string::f("+-%g V", chick::kEditSpans[i]));
		menu->addChild(createIndexSubmenuItem("Edit knob/CV range", labels,
			[=]() { return module->editSpanIndex.load(); },
			[=](int i) { module->editSpanIndex.store(i); }));
	}
};

Model* modelMockingbirdChick = createModel<MockingbirdChick, MockingbirdChickWidget>("MockingbirdChick");
