#include "MockingbirdChick.hpp"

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

// The panel: eight rows of ON, SELECT, EDIT, EDIT CV and its amount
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
		for (int i = 0; i < chick::kChannels; i++) {
			float y = 30.f + 12.25f * i;
			auto* on = createLightParamCentered<VCVLightBezelLatch<ChickLight>>(mm2px(Vec(15.0, y)), module, M::ON_PARAM + i, M::ON_LIGHT + 3 * i);
			static_cast<ChickLight*>(on->getLight())->channel = i;
			addParam(on);
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(27.4, y)), module, M::SELECT_PARAM + i));
			addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(40.2, y)), module, M::EDIT_PARAM + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(53.0, y)), module, M::EDIT_INPUT + i));
			addParam(createParamCentered<Trimpot>(mm2px(Vec(62.0, y)), module, M::ATTEN_PARAM + i));
		}
	}
};

Model* modelMockingbirdChick = createModel<MockingbirdChick, MockingbirdChickWidget>("MockingbirdChick");
