#include "Calque.hpp"
#include "descartes/ZoomView.hpp"

#include <algorithm>
#include <cmath>

// Calque: Descartes's pattern display. Six rows (K, S, H, P1, P2, P3), one
// column per 32nd-note step of the bar, a play cursor, and a Zoom knob from
// the whole bar (32 steps) to 8 steps scrolling with the cursor
// (descartes/ZoomView.hpp).

// Display rect (mm): the SCREEN rect in res/Calque.svg
// (panel-specs/calque.yaml).
static constexpr float kScreenX = 3.5f, kScreenY = 14.f, kScreenW = 94.6f, kScreenH = 82.f;

// Zoom's tooltip shows the steps on screen, e.g. "Zoom: 16.0 steps"
struct ZoomQuantity : ParamQuantity {
	float getDisplayValue() override {
		return descartes::visibleSteps(getValue());
	}
	void setDisplayValue(float steps) override {
		// visibleSteps inverted: zoom = log4(32 / steps)
		steps = clamp(steps, 8.f, 32.f);
		setValue(std::log(descartes::kBarSteps / steps) / std::log(4.f));
	}
	std::string getDisplayValueString() override {
		return string::f("%.1f", getDisplayValue());
	}
};

Calque::Calque() {
	config(PARAMS_LEN, 0, 0, 0);
	configParam<ZoomQuantity>(ZOOM_PARAM, 0.f, 1.f, 0.f, "Zoom", " steps");
}

CalqueSource* Calque::source() const {
	if (CalqueSource* s = dynamic_cast<CalqueSource*>(leftExpander.module))
		return s;
	return dynamic_cast<CalqueSource*>(rightExpander.module);
}

struct CalqueDisplay : widget::Widget {
	Calque* module = nullptr;
	CalqueSnapshot snap;
	bool demoReady = false;

	static constexpr int kRows = 6;

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1) {
			NVGcontext* vg = args.vg;
			nvgSave(vg);
			nvgScissor(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgBeginPath(vg);
			nvgRect(vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgFillColor(vg, nvgRGB(0, 0, 0));
			nvgFill(vg);

			if (!module) {
				// Module browser: the default settings' bar, no cursor
				if (!demoReady) {
					descartes::Engine e;
					e.preview(descartes::Settings(), snap.preview);
					snap.playStep = -1;
					demoReady = true;
				}
				drawPattern(args, 0.f, -1, 0.f);
			}
			else if (!module->isBypassed()) {
				CalqueSource* src = module->source();
				if (!src)
					drawMessage(args, "Place next to Descartes");
				else {
					// A failed read keeps the last snapshot
					src->snapshot.read(snap);
					drawPattern(args, module->params[Calque::ZOOM_PARAM].getValue(), snap.playStep, cursor());
				}
			}
			nvgRestore(vg);
		}
		Widget::drawLayer(args, layer);
	}

	// The fractional play position: the last evaluated step plus how far the
	// clock has got towards the next, scaled by the steps per clock so the
	// cursor glides through a skipped odd step. 0 with no cursor.
	float cursor() const {
		if (snap.playStep < 0)
			return 0.f;
		float phase = 0.f;
		if (snap.stepInterval > 0) {
			int64_t now = APP->engine->getFrame();
			phase = clamp(float(now - snap.lastStepFrame) / float(snap.stepInterval), 0.f, 1.f);
		}
		return descartes::wrapStep(snap.playStep + phase * snap.stepDelta);
	}

	std::shared_ptr<window::Font> font() {
		return APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
	}

	void drawMessage(const DrawArgs& args, const char* text) {
		std::shared_ptr<window::Font> f = font();
		if (!f)
			return;
		nvgFontFaceId(args.vg, f->handle);
		nvgFontSize(args.vg, box.size.x * 0.045f);
		nvgFillColor(args.vg, nvgRGB(0xd0, 0xd0, 0xd0));
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, text, nullptr);
	}

	void drawPattern(const DrawArgs& args, float zoom, int playStep, float cursorPos) {
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		const float pad = w * 0.02f;
		const float labelW = w * 0.07f;   // row labels at the left
		const float headerH = h * 0.09f;  // room for the EUCLID tag
		const float gx = labelW, gy = headerH;
		const float gw = w - labelW - pad, gh = h - headerH - pad;
		const float rowH = gh / kRows;

		const float visible = descartes::visibleSteps(zoom);
		const float start = descartes::windowStart(cursorPos, visible);
		const float colW = gw / visible;
		// Screen x of step position p (unwrapped, from floor(start))
		auto xOf = [&](float p) { return gx + (p - start) * colW; };
		const int first = int(std::floor(start));
		const int count = int(std::ceil(visible)) + 2;

		std::shared_ptr<window::Font> f = font();
		if (f) {
			nvgFontFaceId(vg, f->handle);
			nvgFontSize(vg, std::min(rowH * 0.45f, labelW * 0.55f));
			nvgFillColor(vg, nvgRGB(0xc0, 0xc0, 0xc0));
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			static const char* const kNames[kRows] = {"K", "S", "H", "P1", "P2", "P3"};
			for (int r = 0; r < kRows; r++)
				nvgText(vg, labelW * 0.5f, gy + (r + 0.5f) * rowH, kNames[r], nullptr);
			if (snap.euclidean) {
				nvgFontSize(vg, headerH * 0.55f);
				nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
				nvgText(vg, w - pad, headerH * 0.5f, "EUCLID", nullptr);
			}
		}

		nvgSave(vg);
		nvgIntersectScissor(vg, gx, gy, gw, gh);

		// Play cursor: the column of the step most recently evaluated
		if (playStep >= 0) {
			for (int k = 0; k < count; k++) {
				if (((first + k) % 32 + 32) % 32 != playStep)
					continue;
				nvgBeginPath(vg);
				nvgRect(vg, xOf(float(first + k)), gy, colW, gh);
				nvgFillColor(vg, nvgRGBA(255, 255, 255, 48));
				nvgFill(vg);
			}
		}

		// Beat lines: faint every 2 steps, strong every 8, strongest at step 0
		for (int k = 0; k < count; k++) {
			const int step = ((first + k) % 32 + 32) % 32;
			if (step % 2)
				continue;
			const float x = xOf(float(first + k));
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, gy);
			nvgLineTo(vg, x, gy + gh);
			if (step == 0) {
				nvgStrokeColor(vg, nvgRGB(0xf0, 0xf0, 0xf0));
				nvgStrokeWidth(vg, 1.6f);
			}
			else if (step % 8 == 0) {
				nvgStrokeColor(vg, nvgRGB(0x90, 0x90, 0x90));
				nvgStrokeWidth(vg, 1.f);
			}
			else {
				nvgStrokeColor(vg, nvgRGB(0x38, 0x38, 0x38));
				nvgStrokeWidth(vg, 0.6f);
			}
			nvgStroke(vg);
		}

		// Cells: accent full white, plain hit dimmer, no hit a faint outline
		const float insetX = std::min(colW * 0.15f, 3.f), insetY = rowH * 0.15f;
		for (int k = 0; k < count; k++) {
			const int step = ((first + k) % 32 + 32) % 32;
			const float x = xOf(float(first + k)) + insetX;
			const float cw = colW - 2.f * insetX;
			for (int r = 0; r < kRows; r++) {
				const float y = gy + r * rowH + insetY;
				const float ch = rowH - 2.f * insetY;
				const bool hit = snap.preview.triggers[step] & (1 << r);
				const bool accent = r < 3 && (snap.preview.accents[step] & (1 << r));
				nvgBeginPath(vg);
				nvgRect(vg, x, y, cw, ch);
				if (hit || accent) {
					nvgFillColor(vg, accent ? nvgRGB(0xff, 0xff, 0xff) : nvgRGB(0x80, 0x80, 0x80));
					nvgFill(vg);
				}
				else {
					nvgStrokeColor(vg, nvgRGB(0x30, 0x30, 0x30));
					nvgStrokeWidth(vg, 0.5f);
					nvgStroke(vg);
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

		// Position from panel-specs/calque.yaml
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(50.8, 106.5)), module, Calque::ZOOM_PARAM));
	}
};

Model* modelCalque = createModel<Calque, CalqueWidget>("Calque");
