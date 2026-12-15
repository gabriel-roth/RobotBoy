#include "Calque.hpp"

#include <algorithm>
#include <cmath>

// Calque: Descartes's pattern display. Seven rows (K, S, H and the four
// percussion outputs HAND HI, HAND LO, BELL, SHAKER), one column per
// 32nd-note step of the whole bar, and the play cursor: the column of the
// step most recently evaluated.

// Display rect (mm): the SCREEN rect in res/Calque.svg
// (panel-specs/calque.yaml).
static constexpr float kScreenX = 3.5f, kScreenY = 14.f, kScreenW = 94.6f, kScreenH = 107.f;

Calque::Calque() {
	config(0, 0, 0, 0);
}

json_t* Calque::dataToJson() {
	json_t* rootJ = json_object();
	json_object_set_new(rootJ, "keepPlayed", json_boolean(keepPlayed.load()));
	return rootJ;
}

void Calque::dataFromJson(json_t* rootJ) {
	keepPlayed = json_is_true(json_object_get(rootJ, "keepPlayed"));
}

CalqueSource* Calque::source() const {
	if (CalqueSource* s = dynamic_cast<CalqueSource*>(leftExpander.module))
		return s;
	return dynamic_cast<CalqueSource*>(rightExpander.module);
}

// The look: a dark screen in Lucarne's family (its "lucarne" scheme's bg and
// text, src/lucarne/ColorScheme.hpp), one hue per row. K, S and H are warm
// (orange, amber, gold); the two HAND rows are cyan and blue; BELL is pink
// and SHAKER green. local/descartes/calque-look.html mocks the same layout.
//
// VCV only. A MetaModule port would pass every color here through
// lucarne::DisplayBoost (src/shared/DisplayBoost.hpp, kMetaModule) in rgb()
// below, as Lucarne does; it isn't used on VCV.
namespace calque {

struct Rgb {
	uint8_t r, g, b;
};

constexpr Rgb kBg = {0x10, 0x14, 0x18};        // lucarne bg
constexpr Rgb kText = {0x80, 0x8A, 0x94};      // lucarne text
constexpr Rgb kBeat = {0x1C, 0x22, 0x29};      // every sixteenth
constexpr Rgb kBar = {0x2C, 0x34, 0x3E};       // every quarter
constexpr Rgb kDownbeat = {0x4A, 0x55, 0x62};  // step 0

constexpr int kRows = 7;
constexpr Rgb kRow[kRows] = {
	{0xFF, 0x6B, 0x3D},  // K: orange
	{0xFF, 0xA5, 0x3E},  // S: amber
	{0xF5, 0xD7, 0x6E},  // H: gold
	{0x3F, 0xD6, 0xFF},  // HAND HI: cyan
	{0x3F, 0x8C, 0xF5},  // HAND LO: blue
	{0xFF, 0x5C, 0x9A},  // BELL: pink
	{0x7C, 0xF0, 0xA8},  // SHAKER: green
};
constexpr const char* kNames[kRows] = {"K", "S", "H", "HI", "LO", "BELL", "SHK"};

inline NVGcolor rgb(Rgb c, float alpha = 1.f) {
	return nvgRGBAf(c.r / 255.f, c.g / 255.f, c.b / 255.f, alpha);
}

// c moved toward white by t (0-1): accents and the playing column
inline Rgb tint(Rgb c, float t) {
	auto m = [t](uint8_t v) { return uint8_t(v + (255 - v) * t + 0.5f); };
	return {m(c.r), m(c.g), m(c.b)};
}

}  // namespace calque

struct CalqueDisplay : widget::Widget {
	Calque* module = nullptr;
	CalqueSnapshot snap;
	bool demoReady = false;

	static constexpr int kRows = calque::kRows;
	static constexpr int kSteps = 32;

	// The whole screen is drawn on layer 1, so it stays lit in a dark room
	// like any display; the playing column's cells add their glow on top.
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1) {
			NVGcontext* vg = args.vg;
			nvgSave(vg);
			nvgScissor(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgBeginPath(vg);
			nvgRect(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgFillColor(vg, calque::rgb(calque::kBg));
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
				CalqueSource* src = module->source();
				if (!src)
					drawMessage(args, "Place next to Descartes");
				else {
					// A read that keeps meeting a write keeps the last snapshot
					CalqueSnapshot fresh;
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
			nvgFillColor(vg, calque::rgb(calque::kRow[r], 0.55f));
			nvgFill(vg);
		}
		std::shared_ptr<window::Font> f = font();
		if (!f)
			return;
		nvgFontFaceId(vg, f->handle);
		nvgFontSize(vg, w * 0.045f);
		nvgFillColor(vg, calque::rgb(calque::kText));
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgText(vg, w * 0.5f, h * 0.52f, text, nullptr);
	}

	void drawPattern(const DrawArgs& args) {
		using namespace calque;
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		const float pad = w * 0.02f;
		const float labelW = w * 0.1f;    // row labels at the left (up to 4 letters)
		const float headerH = h * 0.09f;  // room for the EUCLID and FROZEN tags
		const float gx = labelW, gy = headerH;
		const float gw = w - labelW - pad, gh = h - headerH - pad;
		const float rowH = gh / kRows;

		const float colW = gw / kSteps;
		auto xOf = [&](int step) { return gx + step * colW; };
		const bool playing = snap.playStep >= 0 && snap.playStep < kSteps;

		std::shared_ptr<window::Font> f = font();
		if (f) {
			nvgFontFaceId(vg, f->handle);
			nvgFontSize(vg, std::min(rowH * 0.4f, labelW * 0.36f));
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			for (int r = 0; r < kRows; r++) {
				nvgFillColor(vg, rgb(kRow[r], 0.85f));
				nvgText(vg, labelW * 0.5f, gy + (r + 0.5f) * rowH, kNames[r], nullptr);
			}
			// Tags in rounded outlines, top right, right to left: EUCLID,
			// then FROZEN (in the HAND HI cyan)
			const float fs = headerH * 0.45f;
			float right = w - pad;
			auto tag = [&](const char* text, int len, Rgb color) {
				nvgFontSize(vg, fs);
				const float tw = fs * 0.55f * len + fs * 0.8f, th = fs * 1.3f;
				const float tx = right - tw, ty = headerH * 0.5f - th * 0.5f;
				nvgBeginPath(vg);
				nvgRoundedRect(vg, tx, ty, tw, th, th * 0.5f);
				nvgStrokeColor(vg, rgb(color, 0.7f));
				nvgStrokeWidth(vg, 0.8f);
				nvgStroke(vg);
				nvgFillColor(vg, rgb(color));
				nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				nvgText(vg, tx + tw * 0.5f, headerH * 0.5f, text, nullptr);
				right = tx - fs * 0.6f;
			};
			if (snap.euclidean)
				tag("EUCLID", 6, kText);
			if (snap.frozen)
				tag("FROZEN", 6, kRow[3]);
		}

		nvgSave(vg);
		nvgIntersectScissor(vg, gx, gy, gw, gh);

		// Beat lines: faint every sixteenth, a little more every quarter, the
		// downbeat strongest
		for (int step = 0; step < kSteps; step += 2) {
			const float x = xOf(step);
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, gy);
			nvgLineTo(vg, x, gy + gh);
			nvgStrokeColor(vg, rgb(step == 0 ? kDownbeat : step % 8 == 0 ? kBar : kBeat));
			nvgStrokeWidth(vg, step == 0 ? 1.4f : step % 8 == 0 ? 1.f : 0.6f);
			nvgStroke(vg);
		}

		// Play cursor: a soft vertical highlight, brightest at the column's
		// centre
		if (playing) {
			const float cx = xOf(snap.playStep) + colW * 0.5f;
			const float half = colW * 1.2f;
			nvgBeginPath(vg);
			nvgRect(vg, cx - half, gy, 2.f * half, gh);
			NVGpaint l = nvgLinearGradient(vg, cx - half, 0.f, cx, 0.f, nvgRGBA(255, 255, 255, 0), nvgRGBA(255, 255, 255, 26));
			nvgFillPaint(vg, l);
			nvgFill(vg);
			nvgBeginPath(vg);
			nvgRect(vg, cx, gy, half, gh);
			NVGpaint rr = nvgLinearGradient(vg, cx, 0.f, cx + half, 0.f, nvgRGBA(255, 255, 255, 26), nvgRGBA(255, 255, 255, 0));
			nvgFillPaint(vg, rr);
			nvgFill(vg);
		}

		// Cells: a hit is a rounded cell in its row's color, an accent a lighter
		// tint with a soft glow; an empty step a dim dot (smaller off the
		// sixteenths). The playing column's hits are drawn last, brighter and
		// glowing.
		const float insetX = std::min(colW * 0.14f, 3.f), insetY = rowH * 0.16f;
		const float cw = colW - 2.f * insetX, ch = rowH - 2.f * insetY;
		const float radius = std::min(cw, ch) * 0.3f;
		auto glow = [&](float x, float y, Rgb c, float alpha) {
			const float g = std::min(cw, ch) * 0.6f;
			nvgBeginPath(vg);
			nvgRect(vg, x - g, y - g, cw + 2.f * g, ch + 2.f * g);
			nvgFillPaint(vg, nvgBoxGradient(vg, x, y, cw, ch, radius, g, rgb(c, alpha), rgb(c, 0.f)));
			nvgFill(vg);
		};
		// Keep played steps: before the cursor, what played (an unevaluated
		// step played nothing); from the cursor on, the preview
		const bool keep = module && module->keepPlayed.load() && playing;
		for (int pass = 0; pass < 2; pass++) {
			for (int step = 0; step < kSteps; step++) {
				const bool now = playing && step == snap.playStep;
				uint8_t trig = snap.preview.triggers[step], acc = snap.preview.accents[step];
				if (keep && step < snap.playStep) {
					const bool was = snap.playedMask & (uint32_t(1) << step);
					trig = was ? snap.played.triggers[step] : 0;
					acc = was ? snap.played.accents[step] : 0;
				}
				if ((pass == 1) != now)
					continue;
				const float x = xOf(step) + insetX;
				for (int r = 0; r < kRows; r++) {
					const float y = gy + r * rowH + insetY;
					const bool hit = trig & (1 << r);
					const bool accent = r < 3 && (acc & (1 << r));
					if (!hit && !accent) {
						nvgBeginPath(vg);
						nvgCircle(vg, x + cw * 0.5f, y + ch * 0.5f, std::min(cw, ch) * (step & 1 ? 0.07f : 0.11f));
						nvgFillColor(vg, rgb(kRow[r], now ? 0.45f : (step & 1 ? 0.14f : 0.24f)));
						nvgFill(vg);
						continue;
					}
					Rgb c = accent ? tint(kRow[r], 0.45f) : kRow[r];
					if (now)
						c = tint(c, 0.5f);
					if (accent || now)
						glow(x, y, kRow[r], now ? 0.7f : 0.35f);
					nvgBeginPath(vg);
					nvgRoundedRect(vg, x, y, cw, ch, radius);
					nvgFillColor(vg, rgb(c, accent || now ? 1.f : 0.82f));
					nvgFill(vg);
				}
			}
		}
		nvgRestore(vg);
	}
};

struct CalqueWidget : ModuleWidget {
	CalqueWidget(Calque* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Calque.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		CalqueDisplay* display = createWidget<CalqueDisplay>(mm2px(Vec(kScreenX, kScreenY)));
		display->box.size = mm2px(Vec(kScreenW, kScreenH));
		display->module = module;
		addChild(display);
	}

	void appendContextMenu(Menu* menu) override {
		Calque* module = getModule<Calque>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createBoolMenuItem("Keep played steps", "",
			[=]() { return module->keepPlayed.load(); },
			[=](bool b) { withMenuUndo(module, "change keep played steps", [=]() { module->keepPlayed = b; }); }));
	}
};

Model* modelCalque = createModel<Calque, CalqueWidget>("Calque");
