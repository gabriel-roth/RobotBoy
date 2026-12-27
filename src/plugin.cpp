#include "plugin.hpp"
#include "Lucarne.hpp"
#include "lucarne/ColorScheme.hpp"

#ifdef METAMODULE_BUILTIN
// Combined MetaModule build (both the .mmplugin build and the simulator
// built-in build enter through init_RobotBoy). It registers every module, so the
// same code path works whether it is called by metamodule/register.cc's init()
// (.mmplugin) or by the simulator's generated init_RobotBoy dispatch (built-in).
extern Plugin* pluginInstance;
void init_RobotBoy(Plugin* p) {
	pluginInstance = p;
	p->addModel(modelLoooop);
	p->addModel(modelLop);
	p->addModel(modelFrames);
	p->addModel(modelTape);
	p->addModel(modelReels);
	p->addModel(modelMF20Filter);
	p->addModel(modelOnbetap);
	p->addModel(modelParticules);
	p->addModel(modelOndes);
	p->addModel(modelVespid);
	p->addModel(modelRetours);
	p->addModel(modelLucarne);
	p->addModel(modelSkylark);
	p->addModel(modelWeaver);
	p->addModel(modelLyrebird);
	p->addModel(modelMockingbird);
	p->addModel(modelMockingbirdChick);
	p->addModel(modelCuckoo);
	p->addModel(modelTune);
	p->addModel(modelDescartes);
	p->addModel(modelComte);
}
#else
#include "Comte.hpp"
// VCV Rack build: standard single init() registering every module.
Plugin* pluginInstance;
void init(Plugin* p) {
	pluginInstance = p;
	p->addModel(modelLoooop);
	p->addModel(modelLop);
	p->addModel(modelFrames);
	p->addModel(modelTape);
	p->addModel(modelReels);
	p->addModel(modelMF20Filter);
	p->addModel(modelOnbetap);
	p->addModel(modelParticules);
	p->addModel(modelOndes);
	p->addModel(modelVespid);
	p->addModel(modelRetours);
	p->addModel(modelLucarne);
	p->addModel(modelSkylark);
	p->addModel(modelWeaver);
	p->addModel(modelLyrebird);
	p->addModel(modelMockingbird);
	p->addModel(modelMockingbirdChick);
	p->addModel(modelCuckoo);
	p->addModel(modelTune);
	p->addModel(modelDescartes);
	p->addModel(modelComte);
}

// Rack's settings.json carries the Lucarne and Comte "Make default" schemes and
// Mockingbird's Color-blind mode.
extern "C" json_t* settingsToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "lucarneParticulesColorScheme",
		json_string(lucarne::scheme(lucarneDefaultScheme[kSlotParticules]).id));
	json_object_set_new(rootJ, "lucarneRetoursColorScheme",
		json_string(lucarne::scheme(lucarneDefaultScheme[kSlotRetours]).id));
	json_object_set_new(rootJ, "comteColorScheme", json_string(lucarne::scheme(comteDefaultScheme).id));
	json_object_set_new(rootJ, "mockingbirdColorBlind", json_boolean(mockingbirdColorBlind));
	return rootJ;
}

extern "C" void settingsFromJson(json_t* rootJ) {
	lucarneDefaultScheme[kSlotParticules] = lucarne::schemeFromPatch(
		json_string_value(json_object_get(rootJ, "lucarneParticulesColorScheme")));
	lucarneDefaultScheme[kSlotRetours] = lucarne::schemeFromPatch(
		json_string_value(json_object_get(rootJ, "lucarneRetoursColorScheme")));
	comteDefaultScheme = lucarne::schemeFromPatch(
		json_string_value(json_object_get(rootJ, "comteColorScheme")));
	mockingbirdColorBlind = json_is_true(json_object_get(rootJ, "mockingbirdColorBlind"));
}
#endif
