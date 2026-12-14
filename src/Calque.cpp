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

CalqueSource* Calque::source() const {
	if (CalqueSource* s = dynamic_cast<CalqueSource*>(leftExpander.module))
		return s;
	return dynamic_cast<CalqueSource*>(rightExpander.module);
}

struct CalqueDisplay : widget::Widget {
	Calque* module = nullptr;
	CalqueSnapshot snap;
	bool demoReady = false;

	static constexpr int kRows = 7;
	static constexpr int kSteps = 32;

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
		std::shared_ptr<window::Font> f = font();
		if (!f)
			return;
		nvgFontFaceId(args.vg, f->handle);
		nvgFontSize(args.vg, box.size.x * 0.045f);
		nvgFillColor(args.vg, nvgRGB(0xd0, 0xd0, 0xd0));
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, text, nullptr);
	}

	void drawPattern(const DrawArgs& args) {
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		const float pad = w * 0.02f;
		const float labelW = w * 0.1f;    // row labels at the left (up to 4 letters)
		const float headerH = h * 0.09f;  // room for the EUCLID tag
		const float gx = labelW, gy = headerH;
		const float gw = w - labelW - pad, gh = h - headerH - pad;
		const float rowH = gh / kRows;

		const float colW = gw / kSteps;
		auto xOf = [&](int step) { return gx + step * colW; };

		std::shared_ptr<window::Font> f = font();
		if (f) {
			nvgFontFaceId(vg, f->handle);
			nvgFontSize(vg, std::min(rowH * 0.4f, labelW * 0.36f));
			nvgFillColor(vg, nvgRGB(0xc0, 0xc0, 0xc0));
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			static const char* const kNames[kRows] = {"K", "S", "H", "HI", "LO", "BELL", "SHK"};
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
		if (snap.playStep >= 0 && snap.playStep < kSteps) {
			nvgBeginPath(vg);
			nvgRect(vg, xOf(snap.playStep), gy, colW, gh);
			nvgFillColor(vg, nvgRGBA(255, 255, 255, 48));
			nvgFill(vg);
		}

		// Beat lines: faint every 2 steps, strong every 8, strongest at step 0
		for (int step = 0; step < kSteps; step += 2) {
			const float x = xOf(step);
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
		for (int step = 0; step < kSteps; step++) {
			const float x = xOf(step) + insetX;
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
	}
};

Model* modelCalque = createModel<Calque, CalqueWidget>("Calque");
