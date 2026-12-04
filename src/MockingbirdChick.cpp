#include "MockingbirdChick.hpp"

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
		MockingbirdChick::ON_PARAM + Channel, MockingbirdChick::ON_LIGHT + 3 * Channel));
}

template <int... C>
static void addOnButtons(ModuleWidget* w, Module* module, std::integer_sequence<int, C...>) {
	(addOnButton<C>(w, mm2px(Vec(15.0, 30.f + 12.25f * C)), module), ...);
}
#endif

// The panel: down / up 8 beside the title, then eight rows of ON, SELECT, EDIT, EDIT CV and its amount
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
		// Beside the title: all Selects down / up 8
		addParam(createParamCentered<TL1105>(mm2px(Vec(51.8, 11.75)), module, M::PAGE_DOWN_PARAM));
		addParam(createParamCentered<TL1105>(mm2px(Vec(61.8, 11.75)), module, M::PAGE_UP_PARAM));
#ifdef METAMODULE
		addOnButtons(this, module, std::make_integer_sequence<int, chick::kChannels>());
#endif
		for (int i = 0; i < chick::kChannels; i++) {
			float y = 30.f + 12.25f * i;
#ifndef METAMODULE
			auto* on = createLightParamCentered<VCVLightBezelLatch<ChickLight>>(mm2px(Vec(15.0, y)), module, M::ON_PARAM + i, M::ON_LIGHT + 3 * i);
			static_cast<ChickLight*>(on->getLight())->channel = i;
			addParam(on);
#endif
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(27.4, y)), module, M::SELECT_PARAM + i));
			addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(40.2, y)), module, M::EDIT_PARAM + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(53.0, y)), module, M::EDIT_INPUT + i));
			addParam(createParamCentered<Trimpot>(mm2px(Vec(62.0, y)), module, M::ATTEN_PARAM + i));
		}
	}
};

Model* modelMockingbirdChick = createModel<MockingbirdChick, MockingbirdChickWidget>("MockingbirdChick");
