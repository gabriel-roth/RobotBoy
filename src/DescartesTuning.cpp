#include "DescartesTuning.hpp"

#include <cstdio>
#include <ctime>
#include <osdialog.h>

// Descartes Tuning: one knob per descartes::Tuning value, defaults from the
// engine's Tuning (engine.py engine.FOUR), plus INTERPLAY (a multiplier on the
// six pair penalties) and EXPORT.

namespace {

using T = DescartesTuning;

// Each knob's Tuning field
uint8_t& field(descartes::Tuning& t, int id) {
	using namespace descartes;
	switch (id) {
		case T::PAIR_HI_LO_PARAM: return t.pair[kHandHi][kHandLo];
		case T::PAIR_HI_BELL_PARAM: return t.pair[kHandHi][kBell];
		case T::PAIR_HI_SHAKER_PARAM: return t.pair[kHandHi][kShaker];
		case T::PAIR_LO_BELL_PARAM: return t.pair[kHandLo][kBell];
		case T::PAIR_LO_SHAKER_PARAM: return t.pair[kHandLo][kShaker];
		case T::PAIR_BELL_SHAKER_PARAM: return t.pair[kBell][kShaker];
		case T::SHAKER_SNARE_PARAM: return t.ksh[kShaker][1];
		case T::SHAKER_HAT_PARAM: return t.ksh[kShaker][2];
		case T::DENSITY_HI_PARAM: return t.densityScale[kHandHi];
		case T::DENSITY_LO_PARAM: return t.densityScale[kHandLo];
		case T::DENSITY_BELL_PARAM: return t.densityScale[kBell];
		case T::DENSITY_SHAKER_PARAM: return t.densityScale[kShaker];
		case T::FLOOR_K_PARAM: return t.sparseFloor[0];
		case T::FLOOR_S_PARAM: return t.sparseFloor[1];
		case T::FLOOR_H_PARAM: return t.sparseFloor[2];
		case T::AMOUNT_CURVE_PARAM: return t.amountCurve;
		default: return t.jitterScale;  // JITTER_PARAM
	}
}

constexpr int kNumTuningKnobs = T::JITTER_PARAM + 1;

// Tooltip names (engine.FOUR's output names) and the export's keys
struct TuningKnob {
	const char* name;
	const char* key;
	int max;
	const char* unit;
};
const TuningKnob kKnobs[kNumTuningKnobs] = {
	{"HAND HI > HAND LO", "pair_hand_hi_hand_lo", 255, ""},
	{"HAND HI > BELL", "pair_hand_hi_bell", 255, ""},
	{"HAND HI > SHAKER", "pair_hand_hi_shaker", 255, ""},
	{"HAND LO > BELL", "pair_hand_lo_bell", 255, ""},
	{"HAND LO > SHAKER", "pair_hand_lo_shaker", 255, ""},
	{"BELL > SHAKER", "pair_bell_shaker", 255, ""},
	{"SHAKER vs snare", "shaker_vs_snare", 255, ""},
	{"SHAKER vs hat", "shaker_vs_hat", 255, ""},
	{"HAND HI density", "density_hand_hi", 200, "%"},
	{"HAND LO density", "density_hand_lo", 200, "%"},
	{"BELL density", "density_bell", 200, "%"},
	{"SHAKER density", "density_shaker", 200, "%"},
	{"K sparse floor", "sparse_floor_k", 255, ""},
	{"S sparse floor", "sparse_floor_s", 255, ""},
	{"H sparse floor", "sparse_floor_h", 255, ""},
	{"Amount curve", "amount_curve", 3, ""},
	{"Chaos jitter", "chaos_jitter", 200, "%"},
};

}  // namespace

DescartesTuning::DescartesTuning() {
	config(PARAMS_LEN, 0, 0, 0);
	descartes::Tuning def;
	for (int i = 0; i < kNumTuningKnobs; i++) {
		const TuningKnob& k = kKnobs[i];
		float min = i == AMOUNT_CURVE_PARAM ? 1.f : 0.f;
		ParamQuantity* q = configParam(i, min, float(k.max), float(field(def, i)), k.name, k.unit);
		q->snapEnabled = true;
	}
	ParamQuantity* q = configParam(INTERPLAY_PARAM, 0.f, 200.f, 100.f, "Interplay", "%");
	q->snapEnabled = true;
	configButton(EXPORT_PARAM, "Export");
}

void DescartesTuning::readKnobs(descartes::Tuning& t) {
	for (int i = 0; i < kNumTuningKnobs; i++) {
		int v = int(params[i].getValue() + 0.5f);
		int min = i == AMOUNT_CURVE_PARAM ? 1 : 0;
		field(t, i) = uint8_t(clamp(v, min, kKnobs[i].max));
	}
}

void DescartesTuning::readTuning(descartes::Tuning& t) {
	descartes::Tuning knobs;
	readKnobs(knobs);
	int interplay = int(params[INTERPLAY_PARAM].getValue() + 0.5f);
	t = descartes::withInterplay(knobs, clamp(interplay, 0, 200));
}

void DescartesTuning::exportTuning() {
	osdialog_filters* filters = osdialog_filters_parse("Text:txt");
	char* path = osdialog_file(OSDIALOG_SAVE, nullptr, "descartes-tuning.txt", filters);
	osdialog_filters_free(filters);
	if (!path)
		return;
	std::string chosen = path;
	std::free(path);

	descartes::Tuning t;
	readKnobs(t);
	std::time_t now = std::time(nullptr);
	char date[32];
	std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", std::localtime(&now));
	FILE* f = std::fopen(chosen.c_str(), "w");
	if (!f) {
		osdialog_message(OSDIALOG_WARNING, OSDIALOG_OK, ("Could not write " + chosen).c_str());
		return;
	}
	int interplay = clamp(int(params[INTERPLAY_PARAM].getValue() + 0.5f), 0, 200);
	std::fprintf(f, "# Descartes tuning, exported %s. Raw knob values, then interplay.\n", date);
	std::fprintf(f, "# Baking applies interplay to the six pair penalties (value \u00d7 interplay / 100,\n");
	std::fprintf(f, "# clamped 0-255); nothing else is recalibrated.\n");
	for (int i = 0; i < kNumTuningKnobs; i++)
		std::fprintf(f, "%s: %d\n", kKnobs[i].key, int(field(t, i)));
	std::fprintf(f, "interplay: %d\n", interplay);
	std::fclose(f);
}

// EXPORT fires on release, so the dialog never opens with the button held
struct ExportButton : VCVButton {
	void onDragEnd(const DragEndEvent& e) override {
		VCVButton::onDragEnd(e);
		if (e.button != GLFW_MOUSE_BUTTON_LEFT)
			return;
		if (DescartesTuning* m = module ? dynamic_cast<DescartesTuning*>(module) : nullptr)
			m->exportTuning();
	}
};

struct DescartesTuningWidget : ModuleWidget {
	DescartesTuningWidget(DescartesTuning* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/DescartesTuning.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions from panel-specs/descartes-tuning.yaml: columns 8.745 /
		// 23.235 / 37.725 / 52.215, rows 21 to 114 every 23.25.
		const float cols[4] = {8.745f, 23.235f, 37.725f, 52.215f};
		const float rows[5] = {21.f, 44.25f, 67.5f, 90.75f, 114.f};
		for (int i = 0; i <= DescartesTuning::FLOOR_H_PARAM; i++)
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(cols[i % 4], rows[i / 4])), module, i));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(cols[3], rows[3])), module,
			DescartesTuning::AMOUNT_CURVE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(cols[0], rows[4])), module, DescartesTuning::JITTER_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(cols[1], rows[4])), module, DescartesTuning::INTERPLAY_PARAM));
		addParam(createParamCentered<ExportButton>(mm2px(Vec(cols[3], rows[4])), module, DescartesTuning::EXPORT_PARAM));
	}
};

Model* modelDescartesTuning = createModel<DescartesTuning, DescartesTuningWidget>("DescartesTuning");
