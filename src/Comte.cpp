#include "Comte.hpp"
#include "comte/ComteScheme.hpp"
#include "shared/BypassDim.hpp"
#include "shared/ScreenInk.hpp"

#include <algorithm>
#include <cmath>

// Comte: Descartes's pattern display. Seven rows (kick, snare, hat and the
// four percussion outputs HAND HI, HAND LO, BELL, SHAKER), one column per
// 32nd-note step of the whole bar, and the play cursor: the column of the
// step most recently evaluated.

// Display rect (mm) and the FREEZE and MUTE buttons and jacks, in line with the screen's
// rows. VCV: res/Comte.svg (panel-specs/comte.yaml). MetaModule: a wider screen,
// to fill more of its 320 x 240 full-screen view (panel-specs/comte-mm.yaml);
// the firmware resets displays wider than 400 px (135.46 mm).
static constexpr float kScreenX = 1.5f, kScreenY = 17.f, kScreenH = 106.f;
#ifdef METAMODULE
static constexpr float kScreenW = 135.24f;
static constexpr float kFreezeX = 145.34f, kMuteX = 170.2f;
#else
static constexpr float kScreenW = 90.6f;
static constexpr float kFreezeX = 100.16f, kMuteX = 124.48f;
#endif
static constexpr float kJackDX = 10.2f;   // a button to its jack
static constexpr float kRowY = 33.295f, kRowPitch = 13.5097f;
// Below the rows and at their right (mm); the row positions depend on it
static constexpr float kScreenPad = 1.892f;

// MetaModule has no neighbors on a panel: expanders are chosen from a menu
#ifdef METAMODULE
static const char* const kNoSource = "Add from Descartes's Expanders menu";
#else
static const char* const kNoSource = "Place next to Descartes";
#endif

int comteDefaultScheme = 0;

Comte::Comte() : colorScheme(comteDefaultScheme) {
	config(PARAMS_LEN, INPUTS_LEN, 0, LIGHTS_LEN);
	static const char* const kRowNames[kRows] = {"kick", "snare", "hat", "hand hi", "hand lo", "bell", "shaker"};
	for (int r = 0; r < kRows; r++) {
		const std::string name = std::string("Freeze ") + kRowNames[r];
		configSwitch(FREEZE_PARAM + r, 0.f, 1.f, 0.f, name, {"Off", "On"})->randomizeEnabled = false;
		configInput(FREEZE_INPUT + r, name);
	}
	for (int r = 0; r < kRows; r++) {
		const std::string name = std::string("Mute ") + kRowNames[r];
		configSwitch(MUTE_PARAM + r, 0.f, 1.f, 0.f, name, {"Off", "On"})->randomizeEnabled = false;
		configInput(MUTE_INPUT + r, name);
	}
	lightDivider.setDivision(kLightDivision);
}

void Comte::process(const ProcessArgs& args) {
	// The rows whose button is on or gate is high; a trigger flips the button
	auto read = [this](int param, int input, dsp::SchmittTrigger* edges, bool triggers) {
		int on = 0;
		for (int r = 0; r < kRows; r++) {
			const bool rise = edges[r].process(inputs[input + r].getVoltage(), 0.1f, 1.f);
			if (triggers && rise)
				params[param + r].setValue(params[param + r].getValue() > 0.5f ? 0.f : 1.f);
			if (params[param + r].getValue() > 0.5f || (!triggers && edges[r].isHigh()))
				on |= 1 << r;
		}
		return on;
	};
	wantedFreeze.store(read(FREEZE_PARAM, FREEZE_INPUT, freezeTriggers, triggerInputs.load(std::memory_order_relaxed)),
		std::memory_order_relaxed);
	const int mutes = read(MUTE_PARAM, MUTE_INPUT, muteTriggers, !muteGates.load(std::memory_order_relaxed));
	wantedMutes.store(mutes, std::memory_order_relaxed);

	// Lit while held, blinking (4 Hz) while a release waits for the bar, as
	// Descartes's FREEZE
	if (lightDivider.process()) {
		blink += args.sampleTime * kLightDivision;
		if (blink >= 0.25f)
			blink -= 0.25f;
		const ComteSource* src = source();
		const uint8_t held = src ? src->channelsHeld.load(std::memory_order_relaxed) : 0;
		const uint8_t releasing = src ? src->channelsReleasing.load(std::memory_order_relaxed) : 0;
		for (int r = 0; r < kRows; r++) {
			const bool on = (held >> r & 1) && (!(releasing >> r & 1) || blink < 0.125f);
			lights[FREEZE_LIGHT + r].setBrightness(on ? 1.f : 0.f);
			lights[MUTE_LIGHT + r].setBrightness(mutes >> r & 1);
		}
	}
}

json_t* Comte::dataToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "keepPlayed", json_boolean(keepPlayed.load()));
	json_object_set_new(rootJ, "triggerInputs", json_boolean(triggerInputs.load()));
	json_object_set_new(rootJ, "muteGates", json_boolean(muteGates.load()));
	json_object_set_new(rootJ, "colorScheme", json_string(lucarne::scheme(colorScheme.load()).id));
	return rootJ;
}

void Comte::dataFromJson(json_t* rootJ) {
	keepPlayed = json_is_true(json_object_get(rootJ, "keepPlayed"));
	triggerInputs = json_is_true(json_object_get(rootJ, "triggerInputs"));
	muteGates = json_is_true(json_object_get(rootJ, "muteGates"));
	colorScheme = lucarne::schemeFromPatch(json_string_value(json_object_get(rootJ, "colorScheme")));
}

ComteSource* Comte::source() const {
	if (ComteSource* s = dynamic_cast<ComteSource*>(leftExpander.module))
		return s;
	return dynamic_cast<ComteSource*>(rightExpander.module);
}

// The look: one hue per row on a plain screen, in one of Lucarne's color
// schemes (comte/ComteScheme.hpp).
//
// MetaModule's NanoVG has no gradients (it fills with the inner color) and
// renders every shape separately, clip included. So there the glows and clips
// are left out, the play cursor is a flat column and only the sixteenths get a
// dot when empty.

struct ComteDisplay : widget::Widget {
	Comte* module = nullptr;
	ComteSnapshot snap;
	bool demoReady = false;
	comte::Colors colors = comte::colors(0);

	NVGcolor ink(comte::Rgb c, float alpha = 1.f) const {
		return screenInk(c, alpha, colors.bg);
	}
	// For text. MetaModule draws any colored text at full brightness, which a
	// light screen swallows; grays it leaves alone.
	NVGcolor textInk(comte::Rgb c, float alpha = 1.f) const {
#ifdef METAMODULE
		if (colors.bg.g > 0x80)
			c = {0x40, 0x40, 0x40};
		const NVGcolor n = ink(c, alpha);
		return colors.bg.g > 0x80 ? nvgRGBf(n.g, n.g, n.g) : n;
#else
		return ink(c, alpha);
#endif
	}

	static constexpr int kRows = comte::kRows;
	static constexpr int kSteps = 32;

	// The whole screen is drawn on layer 1, so it stays lit in a dark room
	// like any display; the playing column's cells add their glow on top.
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1) {
			BypassDim dim(args.vg, this);
			colors = comte::colors(module ? module->colorScheme.load() : 0);
			NVGcontext* vg = args.vg;
			nvgSave(vg);
#ifndef METAMODULE
			nvgScissor(vg, 0.f, 0.f, box.size.x, box.size.y);
#endif
			nvgBeginPath(vg);
			nvgRect(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgFillColor(vg, ink(colors.bg));
			nvgFill(vg);

			if (!module) {
				// Module browser: a busy bar so every row shows, no cursor
				if (!demoReady) {
					descartes::Settings demo;
					demo.x = 60;
					demo.y = 180;
					demo.fill[0] = 160;
					demo.fill[1] = 140;
					demo.fill[2] = 200;
					demo.ratio = 180;
					descartes::Engine e;
					e.preview(demo, snap.preview);
					snap.playStep = -1;
					demoReady = true;
				}
				drawPattern(args);
			}
			else if (!module->isBypassed()) {
				ComteSource* src = module->source();
				if (!src)
					drawMessage(args, kNoSource);
				else {
					// A read that keeps meeting a write keeps the last snapshot
					ComteSnapshot fresh;
					if (src->snapshot.read(fresh))
						snap = fresh;
					drawPattern(args);
				}
			}
			nvgRestore(vg);
		}
		Widget::drawLayer(args, layer);
	}

	std::shared_ptr<window::Font> font() {
		return APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
	}

	void drawMessage(const DrawArgs& args, const char* text) {
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		// A row of the seven colors as dim dots above the text
		const float dot = w * 0.012f, gap = w * 0.045f;
		for (int r = 0; r < kRows; r++) {
			nvgBeginPath(vg);
			nvgCircle(vg, w * 0.5f + (r - 3) * gap, h * 0.44f, dot);
			nvgFillColor(vg, ink(colors.row[r], 0.55f));
			nvgFill(vg);
		}
		std::shared_ptr<window::Font> f = font();
		if (!f)
			return;
		nvgFontFaceId(vg, f->handle);
		nvgFontSize(vg, w * 0.045f);
		nvgFillColor(vg, textInk(colors.text));
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgText(vg, w * 0.5f, h * 0.52f, text, nullptr);
	}

	void drawPattern(const DrawArgs& args) {
		using namespace comte;
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		const float pad = mm2px(kScreenPad);
		const float labelW = w * 0.165f;   // row labels at the left (up to 7 letters)
		const float headerH = h * 0.09f;  // room for the EUCLID and FROZEN tags
		const float gx = labelW, gy = headerH;
		const float gw = w - labelW - pad, gh = h - headerH - pad;
		const float rowH = gh / kRows;

		const float colW = gw / kSteps;
		auto xOf = [&](int step) { return gx + step * colW; };
		const bool playing = snap.playStep >= 0 && snap.playStep < kSteps;

		// A muted row is dimmed, its name gray
		auto muted = [&](int r) { return snap.channelsMuted >> r & 1; };
		constexpr float kMutedAlpha = 0.28f;

		std::shared_ptr<window::Font> f = font();
		if (f) {
			nvgFontFaceId(vg, f->handle);
			nvgFontSize(vg, std::min(rowH * 0.4f, w * 0.036f));
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			for (int r = 0; r < kRows; r++) {
				const uint8_t gray = colors.bg.g > 0x80 ? 0xA8 : 0x60;
				nvgFillColor(vg, muted(r) ? nvgRGB(gray, gray, gray) : textInk(colors.row[r], 0.85f));
				const float ly = gy + (r + 0.5f) * rowH;
				nvgText(vg, labelW * 0.5f, ly, kNames[r], nullptr);
				// A frozen row's name is outlined, as the FROZEN tag
				if (snap.channelsHeld >> r & 1) {
					const float bw = labelW * 0.94f, bh = w * 0.055f;
					nvgBeginPath(vg);
					nvgRoundedRect(vg, (labelW - bw) * 0.5f, ly - bh * 0.5f, bw, bh, bh * 0.3f);
					nvgStrokeColor(vg, ink(colors.row[r], muted(r) ? kMutedAlpha : 0.85f));
					nvgStrokeWidth(vg, 0.8f);
					nvgStroke(vg);
				}
			}
			// Tags in rounded outlines, top right, right to left: EUCLID,
			// then FROZEN (in the HAND HI color)
			const float fs = headerH * 0.45f;
			float right = w - pad;
			// (unlit: only its space)
			auto tag = [&](const char* text, int len, Rgb color, bool lit = true) {
				nvgFontSize(vg, fs);
				const float tw = fs * 0.55f * len + fs * 0.8f, th = fs * 1.3f;
				const float tx = right - tw, ty = headerH * 0.5f - th * 0.5f;
				right = tx - fs * 0.6f;
				if (!lit)
					return;
				nvgBeginPath(vg);
				nvgRoundedRect(vg, tx, ty, tw, th, th * 0.5f);
				nvgStrokeColor(vg, ink(color, 0.7f));
				nvgStrokeWidth(vg, 0.8f);
				nvgStroke(vg);
				nvgFillColor(vg, textInk(color));
				nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				nvgText(vg, tx + tw * 0.5f, headerH * 0.5f, text, nullptr);
			};
			if (snap.euclidean)
				tag("EUCLID", 6, colors.text);
			if (snap.frozen)
				tag("FROZEN", 6, colors.row[3], snap.frozenLit);  // flashes with FREEZE
			if (snap.fill.kind >= 0) {
				const std::string name = string::uppercase(descartes::kFillNames[snap.fill.kind]);
				tag(name.c_str(), name.size(), colors.row[1]);
			}
		}

		nvgSave(vg);
#ifndef METAMODULE
		nvgIntersectScissor(vg, gx, gy, gw, gh);
#endif

		// A fill in this bar: its stretch lighter
		if (snap.fill.fillStart >= 0) {
			const float x = xOf(snap.fill.fillStart / descartes::kUnitsPerStep);
			nvgBeginPath(vg);
			nvgRect(vg, x, gy, gx + gw - x, gh);
			nvgFillColor(vg, ink(colors.hi, 0.06f));
			nvgFill(vg);
		}

#ifdef METAMODULE
		// Play cursor: a flat column, under the beat lines
		if (playing) {
			nvgBeginPath(vg);
			nvgRect(vg, xOf(snap.playStep), gy, colW, gh);
			nvgFillColor(vg, ink(colors.hi, 0.16f));
			nvgFill(vg);
		}
#endif

		// Beat lines: faint every sixteenth, a little more every quarter, the
		// downbeat strongest
		for (int step = 0; step < kSteps; step += 2) {
			const float x = xOf(step);
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, gy);
			nvgLineTo(vg, x, gy + gh);
			nvgStrokeColor(vg, ink(step == 0 ? colors.downbeat : step % 8 == 0 ? colors.bar : colors.beat));
			nvgStrokeWidth(vg, step == 0 ? 1.4f : step % 8 == 0 ? 1.f : 0.6f);
			nvgStroke(vg);
		}

#ifndef METAMODULE
		// Play cursor: a soft vertical highlight, brightest at the column's
		// centre
		if (playing) {
			const float cx = xOf(snap.playStep) + colW * 0.5f;
			const float half = colW * 1.2f;
			nvgBeginPath(vg);
			nvgRect(vg, cx - half, gy, half, gh);
			NVGpaint l = nvgLinearGradient(vg, cx - half, 0.f, cx, 0.f, ink(colors.hi, 0.f), ink(colors.hi, 0.1f));
			nvgFillPaint(vg, l);
			nvgFill(vg);
			nvgBeginPath(vg);
			nvgRect(vg, cx, gy, half, gh);
			NVGpaint rr = nvgLinearGradient(vg, cx, 0.f, cx + half, 0.f, ink(colors.hi, 0.1f), ink(colors.hi, 0.f));
			nvgFillPaint(vg, rr);
			nvgFill(vg);
		}
#endif

		// Cells: a hit is a rounded cell in its row's color, an accent a
		// tint toward the scheme's highlight with a soft glow; an empty step a dim dot (smaller off the
		// sixteenths). The playing column's hits are drawn last, brighter and
		// glowing.
		const float insetX = std::min(colW * 0.14f, 3.f), insetY = rowH * 0.16f;
		const float cw = colW - 2.f * insetX, ch = rowH - 2.f * insetY;
		const float radius = std::min(cw, ch) * 0.3f;
#ifndef METAMODULE
		auto glow = [&](float x, float y, float cw, Rgb c, float alpha) {
			const float g = std::min(cw, ch) * 0.6f;
			nvgBeginPath(vg);
			nvgRect(vg, x - g, y - g, cw + 2.f * g, ch + 2.f * g);
			nvgFillPaint(vg, nvgBoxGradient(vg, x, y, cw, ch, radius, g, ink(c, alpha), ink(c, 0.f)));
			nvgFill(vg);
		};
#endif
		// From here on the fill's finer pattern
		const int fillStep = snap.fill.start >= 0 ? snap.fill.start / descartes::kUnitsPerStep : kSteps;
		auto cell = [&](int r, float x, float y, float cw, bool accent, bool now) {
			Rgb c = accent ? mix(colors.row[r], colors.hi, 0.45f) : colors.row[r];
			if (now)
				c = mix(c, colors.hi, 0.5f);
#ifndef METAMODULE
			if ((accent || now) && !muted(r))
				glow(x, y, cw, colors.row[r], now ? 0.7f : 0.35f);
#endif
			nvgBeginPath(vg);
			nvgRoundedRect(vg, x, y, cw, ch, std::min(radius, cw * 0.3f));
			nvgFillColor(vg, ink(c, muted(r) ? kMutedAlpha : accent || now ? 1.f : 0.82f));
			nvgFill(vg);
		};
		// A fill's hits in one row and step, each as wide as the time to the
		// next, up to a step
		auto fillCells = [&](int r, int step, float y, bool now) {
			using namespace descartes;
			const FillPattern& f = snap.fill.bar;
			bool any = false;
			for (int u = step * kUnitsPerStep; u < (step + 1) * kUnitsPerStep; u++) {
				const bool accent = f.accents[u] >> r & 1;
				if (!(f.triggers[u] >> r & 1) && !accent)
					continue;
				any = true;
				int length = 1;
				while (length < kUnitsPerStep && u + length < kUnitsPerBar && !(f.triggers[u + length] >> r & 1))
					length++;
				const float unit = colW / kUnitsPerStep;
				cell(r, gx + u * unit + insetX * length / kUnitsPerStep, y, cw * length / kUnitsPerStep, accent, now);
			}
			return any;
		};
		// Keep played steps (descartes::keptStep): up to the cursor, what
		// played; after it, the preview
		const bool keep = module && module->keepPlayed.load() && playing;
		for (int pass = 0; pass < 2; pass++) {
			for (int step = 0; step < kSteps; step++) {
				const bool now = playing && step == snap.playStep;
				uint8_t trig = snap.preview.triggers[step], acc = snap.preview.accents[step];
				if (keep)
					descartes::keptStep(snap.preview, snap.played, snap.playedMask, snap.playStep, step, trig, acc);
				if ((pass == 1) != now)
					continue;
				const float x = xOf(step) + insetX;
				for (int r = 0; r < kRows; r++) {
					const float y = gy + r * rowH + insetY;
					const bool hit = trig & (1 << r);
					const bool accent = r < 3 && (acc & (1 << r));
					if (step >= fillStep) {
						if (fillCells(r, step, y, now))
							continue;
					}
					else if (hit || accent) {
						cell(r, x, y, cw, accent, now);
						continue;
					}
#ifdef METAMODULE
					if (step & 1)
						continue;
					const float dot = std::max(cw * 0.22f, 2.5f);
					nvgBeginPath(vg);
					nvgRect(vg, x + (cw - dot) * 0.5f, y + (ch - dot) * 0.5f, dot, dot);
					nvgFillColor(vg, ink(colors.row[r], now ? 0.6f : 0.35f));
					nvgFill(vg);
#else
					nvgBeginPath(vg);
					nvgCircle(vg, x + cw * 0.5f, y + ch * 0.5f, std::min(cw, ch) * (step & 1 ? 0.07f : 0.11f));
					nvgFillColor(vg, ink(colors.row[r], now ? 0.45f : (step & 1 ? 0.14f : 0.24f)));
					nvgFill(vg);
#endif
				}
			}
		}
		nvgRestore(vg);
	}
};

struct ComteWidget : ModuleWidget {
	ComteWidget(Comte* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Comte.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		ComteDisplay* display = createWidget<ComteDisplay>(mm2px(Vec(kScreenX, kScreenY)));
		display->box.size = mm2px(Vec(kScreenW, kScreenH));
		display->module = module;
		addChild(display);

		for (int r = 0; r < Comte::kRows; r++) {
			const float y = kRowY + r * kRowPitch;
			addParam(createLightParamCentered<VCVLightBezelLatch<WhiteLight>>(mm2px(Vec(kFreezeX, y)), module,
				Comte::FREEZE_PARAM + r, Comte::FREEZE_LIGHT + r));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(kFreezeX + kJackDX, y)), module, Comte::FREEZE_INPUT + r));
			addParam(createLightParamCentered<VCVLightBezelLatch<RedLight>>(mm2px(Vec(kMuteX, y)), module,
				Comte::MUTE_PARAM + r, Comte::MUTE_LIGHT + r));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(kMuteX + kJackDX, y)), module, Comte::MUTE_INPUT + r));
		}
	}

	void appendContextMenu(Menu* menu) override {
		Comte* module = getModule<Comte>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("FREEZE inputs take", {"Gate", "Trigger"},
			[=]() { return module->triggerInputs.load() ? 1 : 0; },
			[=](int i) { withMenuUndo(module, "change FREEZE inputs", [=]() { module->triggerInputs = i == 1; }); }));
		menu->addChild(createIndexSubmenuItem("MUTE inputs take", {"Trigger", "Gate"},
			[=]() { return module->muteGates.load() ? 1 : 0; },
			[=](int i) { withMenuUndo(module, "change MUTE inputs", [=]() { module->muteGates = i == 1; }); }));
		menu->addChild(createBoolMenuItem("Keep played steps", "",
			[=]() { return module->keepPlayed.load(); },
			[=](bool b) { withMenuUndo(module, "change keep played steps", [=]() { module->keepPlayed = b; }); }));
		menu->addChild(createSubmenuItem("Color scheme", "", [=](Menu* sub) {
			for (int i = 0; i < lucarne::kNumSchemes; i++)
				sub->addChild(createCheckMenuItem(lucarne::kSchemes[i].name, "",
					[=]() { return module->colorScheme.load() == i; },
					[=]() { withMenuUndo(module, "change color scheme", [=]() { module->colorScheme = i; }); }));
#ifndef METAMODULE
			sub->addChild(new MenuSeparator);
			sub->addChild(createCheckMenuItem("Make default", "",
				[=]() { return module->colorScheme.load() == comteDefaultScheme; },
				[=]() { comteDefaultScheme = module->colorScheme.load(); }));
#endif
		}));
	}
};

Model* modelComte = createModel<Comte, ComteWidget>("Comte");
