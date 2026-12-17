#include "Cuckoo.hpp"
#include "ShapeGenerator.hpp"

// Short scale names for the readout, in shapes::kScales order
static const char* const kShortScales[] = {
	"OFF", "CHROMATIC", "MAJOR", "MINOR", "DORIAN", "PHRYGIAN", "LYDIAN", "MIXOLYD",
	"LOCRIAN", "HARM MIN", "MEL MIN", "MAJ PENT", "MIN PENT", "DOM PENT", "BLUES", "WHOLE",
};
static_assert(sizeof(kShortScales) / sizeof(kShortScales[0]) == shapes::kNumScales, "one short name per scale");

// Particules' Lock pitch modes, in its menu's order
const char* const Cuckoo::kLockNames[Cuckoo::kLockModes] = {
	"Off", "Octaves", "Octaves + 5ths", "Chromatic", "Major", "Minor", "Major pentatonic", "Minor pentatonic",
};
static const char* const kShortLocks[Cuckoo::kLockModes] = {
	"OFF", "OCTAVES", "OCT + 5THS", "CHROMATIC", "MAJOR", "MINOR", "MAJ PENT", "MIN PENT",
};

// SCALE's choices as a menu: Particules' Lock pitch modes on C-P, else
// Mockingbird's scales (the switch's own labels), the current one checked,
// then Initialize. Picks are undoable. For SCALE's right-click menu on C-P
// and the readout's on all.
static void setScale(Cuckoo* c, float v, const char* name) {
	float old = c->params[Cuckoo::SCALE_PARAM].getValue();
	if (v == old)
		return;
	c->params[Cuckoo::SCALE_PARAM].setValue(v);
	history::ParamChange* h = new history::ParamChange;
	h->name = name;
	h->moduleId = c->id;
	h->paramId = Cuckoo::SCALE_PARAM;
	h->oldValue = old;
	h->newValue = v;
	APP->history->push(h);
}

static void createScaleMenu(Cuckoo* c) {
	Menu* menu = createMenu();
	menu->addChild(createMenuLabel("Scale"));
	float knob = c->params[Cuckoo::SCALE_PARAM].getValue();
	if (c->particules()) {
		int current = Cuckoo::lockModeAt(knob);
		for (int m = 0; m < Cuckoo::kLockModes; m++)
			menu->addChild(createMenuItem(Cuckoo::kLockNames[m], CHECKMARK(m == current),
				[=]() { setScale(c, Cuckoo::lockModePosition(m), "change Scale"); }));
	}
	else {
		int current = (int) std::lround(knob);
		for (int i = 0; i < shapes::kNumScales; i++)
			menu->addChild(createMenuItem(shapes::kScales[i].name, CHECKMARK(i == current),
				[=]() { setScale(c, (float) i, "change Scale"); }));
	}
	menu->addChild(new MenuSeparator);
	ParamQuantity* pq = c->paramQuantities[Cuckoo::SCALE_PARAM];
	menu->addChild(createMenuItem("Initialize", "", [=]() { setScale(c, pq->getDefaultValue(), "reset Scale"); }));
}

// The quantizer as SCALE and ROOT set it, e.g. "C# MIN PENT" or "OFF". Dimmed
// while Cuckoo isn't attached to a Mockingbird, since it then sets nothing.
struct ScaleReadout : shapeui::Screen {
	Cuckoo* module = nullptr;

	ScaleReadout() {
		// Square corners inside the plate
		radiusMm = 0.f;
	}

	// Right-click: the same list as SCALE's
	void onButton(const ButtonEvent& e) override {
		if (module && e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_RIGHT && (e.mods & RACK_MOD_MASK) == 0) {
			e.consume(this);
			createScaleMenu(module);
			return;
		}
		shapeui::Screen::onButton(e);
	}

	void drawScreen(NVGcontext* vg) override {
		int scale = 2, root = 0;
		bool live = true;
		std::string text;
		if (module) {
			scale = module->scale.load(std::memory_order_relaxed);
			root = module->root.load(std::memory_order_relaxed);
			live = module->attached();
		}
		if (module && module->particules()) {
			// Particules' Lock pitch: the root only for the scale modes
			// A chord shows its notes, from the lowest up, e.g. "D F# A"
			uint32_t chord = module->chordShown.load(std::memory_order_relaxed);
			int m = clamp(module->lockMode.load(std::memory_order_relaxed), 0, Cuckoo::kLockModes - 1);
			if (chord & 0xfff) {
				int low = (chord >> 12) & 0xf;
				for (int i = 0; i < 12; i++) {
					int pc = (low + i) % 12;
					if (!(chord & (1u << pc)))
						continue;
					if (!text.empty())
						text += " ";
					text += shapes::kRootNames[pc];
				}
			}
			else
				text = m < 3 ? kShortLocks[m] : std::string(shapes::kRootNames[clamp(root, 0, 11)]) + " " + kShortLocks[m];
		}
		else
			text = scale <= 0 ? kShortScales[0]
				: std::string(shapes::kRootNames[clamp(root, 0, 11)]) + " " + kShortScales[clamp(scale, 0, shapes::kNumScales - 1)];
		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		shapeui::fontSize(vg, mm2px(3.0f));
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		NVGcolor c = shapeui::inkColor();
		if (!live)
			c = nvgTransRGBAf(c, 0.35f);
		nvgFillColor(vg, shapeui::screenColor(c));
		nvgText(vg, box.size.x / 2.f, box.size.y / 2.f, text.c_str(), nullptr);
	}
};

// SCALE: beside a Particules, its right-click menu lists Particules' Lock
// pitch modes instead of Mockingbird's scales (Rack builds that list from the
// switch's fixed labels)
struct ScaleKnob : RoundBlackSnapKnob {
	void onButton(const ButtonEvent& e) override {
		Cuckoo* c = module ? dynamic_cast<Cuckoo*>(module) : nullptr;
		if (!c || !c->particules() || e.action != GLFW_PRESS || e.button != GLFW_MOUSE_BUTTON_RIGHT
				|| (e.mods & RACK_MOD_MASK) != 0) {
			RoundBlackSnapKnob::onButton(e);
			return;
		}
		e.consume(this);
		createScaleMenu(c);
	}
};

// The panel: RANDOM (bezel and trigger jack), RANGE and BASE on the plum
// plate; the scale readout, SCALE and ROOT (each with CV) on the blue one
struct CuckooWidget : ModuleWidget {
	CuckooWidget(Cuckoo* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Cuckoo.svg")));

		// Two screws, diagonally opposite
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/cuckoo.yaml
		using C = Cuckoo;
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(7.89, 19.6)), module, C::RANDOM_PARAM, C::RANDOM_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.295, 19.6)), module, C::RANDOM_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(7.89, 36.615)), module, C::RANGE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.295, 36.615)), module, C::RANGE_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(7.89, 54.415)), module, C::BASE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.295, 54.415)), module, C::BASE_INPUT));

		ScaleReadout* readout = createWidget<ScaleReadout>(mm2px(Vec(3.09, 68.38)));
		readout->box.size = mm2px(Vec(19.22, 6.0));
		readout->module = module;
		addChild(readout);
		addParam(createParamCentered<ScaleKnob>(mm2px(Vec(7.89, 88.545)), module, C::SCALE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.295, 88.545)), module, C::SCALE_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(7.89, 107.511)), module, C::ROOT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.295, 107.511)), module, C::ROOT_INPUT));
	}

	// Each setting only where it means anything: the chord one beside a
	// Particules, the pitch limits everywhere else
	void appendContextMenu(Menu* menu) override {
		Cuckoo* module = getModule<Cuckoo>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		if (!module->particules()) {
			menu->addChild(createBoolMenuItem("Limit to pitch range", "",
				[=]() { return module->pitchLimits.load(); },
				[=](bool b) {
					withMenuUndo(module, "set pitch limits", [=]() { module->pitchLimits = b; });
				}));
			return;
		}
		menu->addChild(createIndexSubmenuItem("Second Random clears chord", {"Button", "Trigger", "Both", "Neither"},
			[=]() { return module->clearChord.load(); },
			[=](int i) {
				withMenuUndo(module, "set chord clearing", [=]() { module->clearChord = i; });
			}));
	}
};

bool isCuckoo(Module* m) {
	return dynamic_cast<Cuckoo*>(m) != nullptr;
}

Model* modelCuckoo = createModel<Cuckoo, CuckooWidget>("Cuckoo");
