#include "DescartesTuning.hpp"

#include <cstdio>
#include <ctime>
#include <osdialog.h>

// Descartes Tuning: a knob per descartes::Tuning value (one HAND density sets
// both HAND outputs), defaults from the engine's Tuning (engine.py
// engine.FOUR), plus INTERPLAY (a multiplier on the six pair penalties) and
// EXPORT.

namespace {

using T = DescartesTuning;

// Each knob's Tuning field. DENSITY_HAND_PARAM is HAND HI's scale here;
// readKnobs() copies it to HAND LO.
uint8_t& field(descartes::Tuning& t, int id) {
	using namespace descartes;
	if (id >= T::HI_VS_K_PARAM && id <= T::SHAKER_VS_H_PARAM) {
		int k = id - T::HI_VS_K_PARAM;
		return t.ksh[k / 3][k % 3];
	}
	switch (id) {
		case T::PAIR_HI_LO_PARAM: return t.pair[kHandHi][kHandLo];
		case T::PAIR_HI_BELL_PARAM: return t.pair[kHandHi][kBell];
		case T::PAIR_HI_SHAKER_PARAM: return t.pair[kHandHi][kShaker];
		case T::PAIR_LO_BELL_PARAM: return t.pair[kHandLo][kBell];
		case T::PAIR_LO_SHAKER_PARAM: return t.pair[kHandLo][kShaker];
		case T::PAIR_BELL_SHAKER_PARAM: return t.pair[kBell][kShaker];
		case T::DENSITY_HAND_PARAM: return t.densityScale[kHandHi];
		case T::DENSITY_BELL_PARAM: return t.densityScale[kBell];
		case T::DENSITY_SHAKER_PARAM: return t.densityScale[kShaker];
		case T::FLOOR_K_PARAM: return t.sparseFloor[0];
		case T::FLOOR_S_PARAM: return t.sparseFloor[1];
		case T::FLOOR_H_PARAM: return t.sparseFloor[2];
		default: return t.jitterScale;  // JITTER_PARAM
	}
}

constexpr int kNumTuningKnobs = T::JITTER_PARAM + 1;

// Tooltip names and the export's keys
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
	{"HI vs K", "hand_hi_vs_k", 255, ""},
	{"HI vs S", "hand_hi_vs_s", 255, ""},
	{"HI vs H", "hand_hi_vs_h", 255, ""},
	{"LO vs K", "hand_lo_vs_k", 255, ""},
	{"LO vs S", "hand_lo_vs_s", 255, ""},
	{"LO vs H", "hand_lo_vs_h", 255, ""},
	{"BELL vs K", "bell_vs_k", 255, ""},
	{"BELL vs S", "bell_vs_s", 255, ""},
	{"BELL vs H", "bell_vs_h", 255, ""},
	{"SHK vs K", "shaker_vs_k", 255, ""},
	{"SHK vs S", "shaker_vs_s", 255, ""},
	{"SHK vs H", "shaker_vs_h", 255, ""},
	{"HAND density", "hand_density", 200, "%"},
	{"BELL density", "bell_density", 200, "%"},
	{"SHAKER density", "shaker_density", 200, "%"},
	{"K sparse floor", "sparse_floor_k", 255, ""},
	{"S sparse floor", "sparse_floor_s", 255, ""},
	{"H sparse floor", "sparse_floor_h", 255, ""},
	{"Chaos jitter", "chaos_jitter", 200, "%"},
};

}  // namespace

DescartesTuning::DescartesTuning() {
	config(PARAMS_LEN, 0, 0, 0);
	descartes::Tuning def;
	for (int i = 0; i < kNumTuningKnobs; i++) {
		const TuningKnob& k = kKnobs[i];
		ParamQuantity* q = configParam(i, 0.f, float(k.max), float(field(def, i)), k.name, k.unit);
		q->snapEnabled = true;
	}
	ParamQuantity* q = configParam(INTERPLAY_PARAM, 0.f, 200.f, 100.f, "Interplay", "%");
	q->snapEnabled = true;
	configButton(EXPORT_PARAM, "Export");
}

void DescartesTuning::readKnobs(descartes::Tuning& t) {
	for (int i = 0; i < kNumTuningKnobs; i++) {
		int v = int(params[i].getValue() + 0.5f);
		field(t, i) = uint8_t(clamp(v, 0, kKnobs[i].max));
	}
	t.densityScale[descartes::kHandLo] = t.densityScale[descartes::kHandHi];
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

		// Positions from panel-specs/descartes-tuning.yaml (19 HP): two
		// blocks of three columns, 14.49 apart with a 3 mm wider gutter
		// between them, centred; rows 21 to 114 every 23.25. Left: the
		// percussion-vs-K/S/H table (rows HI, LO, BELL, SHK; columns K, S,
		// H). Right: pair penalties (two rows), densities, floors, then
		// JITTER, INTERPLAY, EXPORT.
		const float cols[6] = {10.535f, 25.025f, 39.515f, 57.005f, 71.495f, 85.985f};
		const float rows[5] = {21.f, 44.25f, 67.5f, 90.75f, 114.f};
		auto knob = [&](int col, int row, int id) {
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(cols[col], rows[row])), module, id));
		};
		for (int k = 0; k < 12; k++)
			knob(k % 3, k / 3, DescartesTuning::HI_VS_K_PARAM + k);
		for (int k = 0; k < 6; k++)
			knob(3 + k % 3, k / 3, DescartesTuning::PAIR_HI_LO_PARAM + k);
		for (int k = 0; k < 3; k++) {
			knob(3 + k, 2, DescartesTuning::DENSITY_HAND_PARAM + k);
			knob(3 + k, 3, DescartesTuning::FLOOR_K_PARAM + k);
		}
		knob(3, 4, DescartesTuning::JITTER_PARAM);
		knob(4, 4, DescartesTuning::INTERPLAY_PARAM);
		addParam(createParamCentered<ExportButton>(mm2px(Vec(cols[5], rows[4])), module, DescartesTuning::EXPORT_PARAM));
	}
};

Model* modelDescartesTuning = createModel<DescartesTuning, DescartesTuningWidget>("DescartesTuning");
