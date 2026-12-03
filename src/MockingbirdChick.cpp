#include "MockingbirdChick.hpp"

// The panel: eight rows of ON, SELECT, EDIT and EDIT CV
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
			addParam(createLightParamCentered<VCVLightBezelLatch<RedGreenBlueLight>>(mm2px(Vec(12.4, y)), module, M::ON_PARAM + i, M::ON_LIGHT + 3 * i));
			addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(22.6, y)), module, M::SELECT_PARAM + i));
			addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(33.7, y)), module, M::EDIT_PARAM + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(43.9, y)), module, M::EDIT_INPUT + i));
		}
	}
};

Model* modelMockingbirdChick = createModel<MockingbirdChick, MockingbirdChickWidget>("MockingbirdChick");
