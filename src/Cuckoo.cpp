#include "Cuckoo.hpp"

// The panel: the title up the top half, then NEW (bezel and trigger jack), RANGE and BASE
struct CuckooWidget : ModuleWidget {
	CuckooWidget(Cuckoo* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Cuckoo.svg")));

		// Four screws, as on the panel mockups
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/cuckoo.yaml
		using C = Cuckoo;
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(10.16, 66.05)), module, C::NEW_PARAM, C::NEW_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(10.16, 76.05)), module, C::NEW_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(10.16, 94.5)), module, C::RANGE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(10.16, 113.75)), module, C::BASE_PARAM));
	}
};

Model* modelCuckoo = createModel<Cuckoo, CuckooWidget>("Cuckoo");
