#include "Cuckoo.hpp"
#include "ShapeGenerator.hpp"

// Particules' Lock pitch modes, in its menu's order
const char* const Cuckoo::kLockNames[Cuckoo::kLockModes] = {
	"Off", "Octaves", "Octaves + 5ths", "Chromatic", "Major", "Minor", "Major pentatonic", "Minor pentatonic",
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

// The quantizer as SCALE and ROOT set it, e.g. "C# MINOR PENTATONIC" or "OFF". Dimmed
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
				text = string::uppercase(m < 3 ? std::string(Cuckoo::kLockNames[m]) : std::string(shapes::kRootNames[clamp(root, 0, 11)]) + " " + Cuckoo::kLockNames[m]);
		}
		else
			text = string::uppercase(scale <= 0 ? std::string(shapes::kScales[0].name)
				: std::string(shapes::kRootNames[clamp(root, 0, 11)]) + " " + shapes::kScales[clamp(scale, 0, shapes::kNumScales - 1)].name);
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

// The notes RANDOM picks from: a bar for each one it uses, as high as BIAS
// makes it likely, and a dash for each one NOTES leaves out. How many above,
// the ends of the window below. Turning a knob shows what it does to the last
// RANDOM's notes; the next RANDOM picks new ones. Dimmed while Cuckoo isn't
// attached, and empty beside a Particules, which has no use for NOTES and BIAS.
struct NotesDisplay : shapeui::Screen {
	Cuckoo* module = nullptr;

	// All the pool depends on, so it's only worked out again when that changes
	struct Key {
		double lo = 0.0, hi = 0.0;
		int mode = -1;
		shapes::PoolOptions options;
		uint32_t seed = 0, setVersion = 0;
		bool operator==(const Key& k) const {
			return lo == k.lo && hi == k.hi && mode == k.mode && options.notes == k.options.notes
				&& options.spread == k.options.spread && options.scale == k.options.scale
				&& options.root == k.options.root && seed == k.seed && setVersion == k.setVersion;
		}
	};
	Key key;
	shapes::NotePool pool;
	Cuckoo::MatchingSet set;

	NotesDisplay() {
		// Square corners inside the plate
		radiusMm = 0.f;
	}

	void text(NVGcontext* vg, float x, float y, float size, int align, NVGcolor c, const std::string& s) {
		shapeui::fontSize(vg, mm2px(size));
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, shapeui::screenColor(c));
		nvgText(vg, x, y, s.c_str(), nullptr);
	}

	// An end of the window: a note with the pitch limits on, else volts
	static std::string endName(double v, bool pitch) {
		if (!pitch)
			return string::f("%+.1fV", v);
		int k = (int) std::lround(v * 12.0) + 120;
		return shapes::kRootNames[k % 12] + std::to_string(k / 12 - 6);
	}

	void drawScreen(NVGcontext* vg) override {
		// The module browser's: 16 of C major's 22 notes from C2 to C5
		Key now;
		now.lo = -2.0;
		now.hi = 1.0;
		now.mode = (int) shapes::EditMode::Chromatic;
		now.options.notes = 15.0 / 21.0;
		now.options.bias = -0.2;
		now.options.scale = shapes::kScales[2].notes;
		now.seed = 5;
		bool live = true, blank = false, pitch = true;
		if (module) {
			module->window(module->rangePos.load(std::memory_order_relaxed), module->basePos.load(std::memory_order_relaxed),
				module->hostLo.load(std::memory_order_relaxed), module->hostHi.load(std::memory_order_relaxed), now.lo, now.hi);
			now.mode = module->hostMode.load(std::memory_order_relaxed);
			now.options = module->poolOptions(module->notesPos.load(std::memory_order_relaxed));
			now.seed = module->notesSeed.load(std::memory_order_relaxed);
			if (now.mode == (int) shapes::EditMode::Matching)
				now.setVersion = module->hostSet.version.load(std::memory_order_acquire);
			live = module->attached();
			blank = module->particules();
			pitch = module->pitchLimits.load(std::memory_order_relaxed);
		}
		if (!(now == key)) {
			bool ok = true;
			if (module && now.mode == (int) shapes::EditMode::Matching)
				ok = module->hostSet.read(set);
			if (ok) {
				shapes::makePool(pool, set.values, set.count, now.lo, now.hi, (shapes::EditMode) now.mode, now.options, now.seed);
				key = now;
			}
		}
		auto dim = [&](NVGcolor c, float a) {
			return nvgTransRGBAf(c, live && !blank ? a : 0.35f * a);
		};
		const NVGcolor ink = shapeui::inkColor();
		// Mockingbird's bars
		const NVGcolor blue = nvgRGB(0x5f, 0xb4, 0xff);
		const float w = box.size.x, h = box.size.y, x0 = mm2px(1.5f), x1 = w - x0;
		const float floor = h - mm2px(4.5f), tall = floor - mm2px(5.6f), gw = x1 - x0;

		nvgBeginPath(vg);
		nvgRect(vg, x0, floor - mm2px(0.17f), gw, mm2px(0.17f));
		nvgFillColor(vg, shapeui::screenColor(dim(ink, 0.3f)));
		nvgFill(vg);
		if (blank)
			return;

		const double bias = now.options.bias, width = pool.hi - pool.lo;
		const float thin = mm2px(0.34f), low = mm2px(0.7f);
		auto height = [&](double x) {
			return std::max((float) (tall * shapes::biasWeight(bias, x)), low);
		};
		int n = pool.listed();
		if (n == 0) {
			// Any voltage: the likelihood as one shape
			nvgBeginPath(vg);
			nvgMoveTo(vg, x0, floor);
			for (int i = 0; i <= 32; i++)
				nvgLineTo(vg, x0 + gw * i / 32.f, floor - height(i / 32.0));
			nvgLineTo(vg, x1, floor);
			nvgClosePath(vg);
		}
		else {
			// Each in its own slot from the lowest up; loose voltages where
			// they fall. Slots too thin for a gap run together.
			float slot = gw / n;
			bool gaps = pool.continuous || slot >= mm2px(0.7f);
			float bar = pool.continuous ? mm2px(0.6f) : gaps ? std::min(slot * 0.72f, mm2px(3.f)) : std::max(slot, thin);
			auto left = [&](int i) {
				float x = pool.continuous
					? x0 + (width > 0.0 ? (float) ((pool.values[i] - pool.lo) / width) : 0.5f) * (gw - bar)
					: x0 + slot * (i + 0.5f) - 0.5f * bar;
				return clamp(x, x0, x1 - bar);
			};
			if (gaps && pool.picked < pool.count && !pool.continuous) {
				nvgBeginPath(vg);
				for (int i = 0; i < n; i++)
					if (!pool.use[i])
						nvgRect(vg, left(i), floor - mm2px(0.45f), bar, mm2px(0.45f));
				nvgFillColor(vg, shapeui::screenColor(dim(ink, 0.45f)));
				nvgFill(vg);
			}
			nvgBeginPath(vg);
			for (int i = 0; i < n; i++) {
				if (!pool.use[i])
					continue;
				float bh = height(width > 0.0 ? (pool.values[i] - pool.lo) / width : 0.5);
				nvgRect(vg, left(i), floor - bh, bar, bh);
			}
		}
		nvgFillColor(vg, shapeui::screenColor(dim(blue, 1.f)));
		nvgFill(vg);

		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		std::string count;
		if (pool.continuous)
			count = n == 0 ? "ANY" : string::f("%d VALUE%s", n, n == 1 ? "" : "S");
		else if (pool.picked == pool.count)
			count = string::f("ALL %d", pool.count);
		else
			count = string::f("%d OF %d", pool.picked, pool.count);
		text(vg, w / 2.f, mm2px(3.f), 3.f, NVG_ALIGN_CENTER, dim(ink, 1.f), count);
		text(vg, x0, h - mm2px(2.2f), 2.4f, NVG_ALIGN_LEFT, dim(ink, 0.7f), endName(pool.lo, pitch));
		text(vg, x1, h - mm2px(2.2f), 2.4f, NVG_ALIGN_RIGHT, dim(ink, 0.7f), endName(pool.hi, pitch));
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

// The panel: RANDOM (bezel and trigger jack) and the notes display, then RANGE,
// NOTES, BASE and BIAS on the plum plate; the scale readout, SCALE and ROOT on
// the blue one (every knob with CV)
struct CuckooWidget : ModuleWidget {
	CuckooWidget(Cuckoo* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Cuckoo.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/cuckoo.yaml
		using C = Cuckoo;
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(7.7, 24.7)), module, C::RANDOM_PARAM, C::RANDOM_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(17.615, 24.7)), module, C::RANDOM_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(7.7, 49.786)), module, C::RANGE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(17.615, 49.786)), module, C::RANGE_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(28.89, 49.786)), module, C::NOTES_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(38.805, 49.786)), module, C::NOTES_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(7.7, 69.283)), module, C::BASE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(17.615, 69.283)), module, C::BASE_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(28.89, 69.283)), module, C::BIAS_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(38.805, 69.283)), module, C::BIAS_INPUT));

		ScaleReadout* readout = createWidget<ScaleReadout>(mm2px(Vec(2.9, 83.583)));
		readout->box.size = mm2px(Vec(39.92, 6));
		readout->module = module;
		addChild(readout);
		addParam(createParamCentered<ScaleKnob>(mm2px(Vec(7.7, 104.28)), module, C::SCALE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(17.615, 104.28)), module, C::SCALE_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(28.89, 104.28)), module, C::ROOT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(38.805, 104.28)), module, C::ROOT_INPUT));

		// After the readout, which MetaModule knows as Display 0
		NotesDisplay* notes = createWidget<NotesDisplay>(mm2px(Vec(24.09, 9.85)));
		notes->box.size = mm2px(Vec(18.73, 25.239));
		notes->module = module;
		addChild(notes);
	}

	// Each setting only where it means anything: the chord one beside a
	// Particules, the pitch limits and note spread everywhere else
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
			menu->addChild(createBoolMenuItem("Spread notes across range", "",
				[=]() { return module->spreadNotes.load(); },
				[=](bool b) {
					withMenuUndo(module, "set note spread", [=]() { module->spreadNotes = b; });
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
