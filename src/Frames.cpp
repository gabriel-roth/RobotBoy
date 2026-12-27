#include "Frames.hpp"
#include "ShapeGenerator.hpp"
#include "loooop/ExpanderChain.hpp"
#include "loooop/LooperModuleDSP.hpp"
#include "loooop/GrainPortrait.hpp"
#include "loooop/HeadColors.hpp"
#include "lucarne/ColorScheme.hpp"

using loooop::Keyframe;
using loooop::KeyframeBank;

Frames::Frames() {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configButton(FIRST_PARAM, "First");
	configButton(PREV_PARAM, "Previous");
	configButton(NEXT_PARAM, "Next");
	configButton(SAVE_PARAM, "Save");
	configButton(RESET_PARAM, "Reset");
	configButton(DELETE_PARAM, "Delete");
	ParamQuantity* select = configParam<SelectQuantity>(SELECT_PARAM, 0.f, 1.f, 0.f, "Select");
	select->randomizeEnabled = false;
#ifdef METAMODULE
	// It shows a knob's plain value, never getDisplayValue's
	select->unit = "%";
	select->displayMultiplier = 100.f;
#endif
	configParam<GlideQuantity>(GLIDE_PARAM, 0.f, 1.f, 0.f, "Glide", " s")->randomizeEnabled = false;
	configInput(FIRST_INPUT, "First trigger");
	configInput(PREV_INPUT, "Previous trigger");
	configInput(NEXT_INPUT, "Next trigger");
	configInput(SAVE_INPUT, "Save trigger");
	configInput(RESET_INPUT, "Reset trigger");
	configInput(SELECT_INPUT, "Select CV");
	configInput(GLIDE_INPUT, "Glide CV");
}

void Frames::findHost() {
	// A looper or Particules, on the left, else on the right
	const loooop::LooperHost* looper = nullptr;
	const loooop::KeyframeHost* grains = nullptr;
	for (bool left : {true, false}) {
		if (looper || grains)
			break;
		looper = robotboy::findHostOn<const loooop::LooperHost, loooop::LooperExpander, loooop::kExpanderReach>(this, left);
		if (!looper)
			grains = robotboy::findHostOn<const loooop::KeyframeHost, BeadsExpander, kBeadsReach>(this, left);
	}
	if (looper == host.load(std::memory_order_relaxed) && grains == grainHost.load(std::memory_order_relaxed))
		return;
	// Neither while it changes over, so the old one stops sending its knobs
	host.store(nullptr, std::memory_order_relaxed);
	grainHost.store(nullptr, std::memory_order_relaxed);
	nowHeads.store(0, std::memory_order_relaxed);   // until the new one sends its knobs
	gliding.store(false, std::memory_order_relaxed);
	host.store(looper, std::memory_order_relaxed);
	grainHost.store(grains, std::memory_order_relaxed);
}

void Frames::recallCurrent() {
	const int i = bank.current();
	if (i >= 0)   // the menu can empty the bank from the other thread
		recall(bank.frame(i));
}

void Frames::press(int button) {
	bool changed = false;
	switch (button) {
		case FIRST_PARAM: changed = bank.select(0); break;
		case PREV_PARAM: changed = bank.step(-1); break;
		case NEXT_PARAM: changed = bank.step(1); break;
		case SAVE_PARAM: bank.save(knobs()); break;
		case RESET_PARAM: changed = bank.current() >= 0; break;
		// The keyframe that takes the deleted one's place is recalled
		case DELETE_PARAM: changed = bank.remove() && bank.count() > 0; break;
	}
	if (changed)
		recallCurrent();
}

void Frames::process(const ProcessArgs& args) {
	const bool settling = settleTime > 0.f;
	if (settling)
		settleTime -= args.sampleTime;

	// The triggers and buttons are followed all the time, but only count
	// while there's a looper
	const bool live = attached() && !settling;
	for (int i = 0; i < kTriggers; i++)
		if (triggers[i].process(inputs[i].getVoltage(), 0.1f, 1.f) && live)
			press(i);

	if (--countdown > 0)
		return;
	countdown = kControlInterval;
	findHost();
	const float glide = clamp(params[GLIDE_PARAM].getValue() + inputs[GLIDE_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
	glideSeconds.store(glide < 0.01f ? 0.f : glideAt(glide), std::memory_order_relaxed);
	for (int i = 0; i < kButtons; i++)
		if (buttons[i].process(params[i].getValue() > 0.5f) && live)
			press(i);
	// SELECT covers the keyframes there are. When their number changes, what
	// it points at does too, but only a turn or a new voltage recalls.
	const int count = bank.count();
	const bool resized = count != selectCount;
	if (resized)
		selector.resize(selectCount = count);
	// The CV adds to the knob, 10 V for all of it, as GLIDE's does.
	const float wanted = bank.at(params[SELECT_PARAM].getValue() + inputs[SELECT_INPUT].getVoltage() * 0.1f);
	if (!live || resized)
		selector.prime(wanted, 0.f);
	else if (selector.process(wanted, 0.f) && bank.select(selector.number()))
		recallCurrent();
}

void Frames::onReset(const ResetEvent& e) {
	Module::onReset(e);
	bank.clear();
	recallKnobs = loooop::kAllKnobs;
	recallGrainKnobs = loooop::kAllGrainKnobs;
	restart = true;
}

// Six decimals, to keep the patch small
static json_t* knobToJson(float v) {
	return json_real(std::round(v * 1e6) / 1e6);
}

// A keyframe is a list of its values: 4 for Löp, 24 for Loooop. Particules'
// are in an object that says so.
json_t* Frames::dataToJson() {
	json_t* rootJ = json_object();
	json_t* framesJ = json_array();
	for (int i = 0; i < bank.count(); i++) {
		const Keyframe& f = bank.frame(i);
		json_t* frameJ = json_array();
		if (f.fromParticules()) {
			for (int k = 0; k < loooop::GK_KNOBS; k++)
				json_array_append_new(frameJ, knobToJson(f.values[k]));
			json_t* grainsJ = json_object();
			json_object_set_new(grainsJ, "particules", frameJ);
			json_array_append_new(framesJ, grainsJ);
			continue;
		}
		for (int h = 0; h < loooop::kKeyframeHeads; h++)
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				if (f.has(h, k))
					json_array_append_new(frameJ, knobToJson(f.values[f.index(h, k)]));
		json_array_append_new(framesJ, frameJ);
	}
	json_object_set_new(rootJ, "keyframes", framesJ);
	json_object_set_new(rootJ, "current", json_integer(bank.current()));
	json_object_set_new(rootJ, "recallKnobs", json_integer(recallKnobs));
	json_object_set_new(rootJ, "recallGrainKnobs", json_integer(recallGrainKnobs));
	json_object_set_new(rootJ, "restart", json_boolean(restart));
	return rootJ;
}

void Frames::dataFromJson(json_t* rootJ) {
	json_t* framesJ = json_object_get(rootJ, "keyframes");
	bank.clear();
	for (size_t i = 0; i < json_array_size(framesJ); i++) {
		json_t* frameJ = json_array_get(framesJ, i);
		Keyframe f;
		if (json_t* grainsJ = json_object_get(frameJ, "particules")) {
			f.heads = loooop::kFromParticules;
			for (int k = 0; k < loooop::GK_KNOBS; k++)
				f.values[k] = loooop::grainKnobClamp(k, (float) json_number_value(json_array_get(grainsJ, k)));
			bank.save(f);
			continue;
		}
		f.heads = json_array_size(frameJ) > loooop::KF_KNOBS ? loooop::kKeyframeHeads : 1;
		size_t n = 0;
		for (int h = 0; h < loooop::kKeyframeHeads; h++)
			for (int k = 0; k < loooop::KF_KNOBS; k++)
				if (f.has(h, k))
					f.values[f.index(h, k)] = loooop::keyframeClamp(k, (float) json_number_value(json_array_get(frameJ, n++)));
		bank.save(f);
	}
	if (json_t* j = json_object_get(rootJ, "current"))
		bank.select((int) json_integer_value(j));
	if (json_t* j = json_object_get(rootJ, "recallKnobs"))
		recallKnobs = (int) json_integer_value(j) & loooop::kAllKnobs;
	if (json_t* j = json_object_get(rootJ, "recallGrainKnobs"))
		recallGrainKnobs = (int) json_integer_value(j) & loooop::kAllGrainKnobs;
	if (json_t* j = json_object_get(rootJ, "restart"))
		restart = json_is_true(j);
}

// Each playhead's window as the knobs have it now, so it moves during a glide.
// Where that isn't the current keyframe's, an outline shows the keyframe's:
// where a glide is going, or what has been changed since. Below them, the
// keyframe's number and how many there are, with a dot when the knobs have
// moved off it.
struct FramesDisplay : shapeui::Screen {
	Frames* module = nullptr;

	struct Window {
		float start, size, speed;   // of the track; the speed as the looper takes it
		float height;               // of the lane, from LEVEL
		bool operator==(const Window& o) const {
			return std::fabs(start - o.start) < 0.002f && std::fabs(size - o.size) < 0.002f
				&& std::fabs(speed - o.speed) < 0.01f && std::fabs(height - o.height) < 0.01f;
		}
	};
	static Window window(const Keyframe& f, int head) {
		const float size = clamp(f.values[f.index(head, loooop::KF_SIZE)], 0.01f, 1.f);
		return {clamp(f.values[f.index(head, loooop::KF_POSITION)] - size / 2.f, 0.f, 1.f - size), size,
			loooop::applySpeedNotch(f.values[f.index(head, loooop::KF_SPEED)]),
			// The square root gives the default, 25%, half the lane. Löp has no LEVEL
			f.has(head, loooop::KF_LEVEL) ? std::sqrt(clamp(f.values[f.index(head, loooop::KF_LEVEL)], 0.f, 1.f)) : 1.f};
	}

	void text(NVGcontext* vg, float x, float y, float px, int align, NVGcolor color, const std::string& s) {
		shapeui::fontSize(vg, px);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgText(vg, x, y, s.c_str(), nullptr);
	}

	// Fills or outlines a bar pointed the way it plays, x being its left end
	void pointed(NVGcontext* vg, float x, float y, float length, float h, float point, bool forward, NVGcolor color, bool outline) {
		const float tail = forward ? x : x + length, tip = forward ? x + length : x;
		const float shoulder = forward ? tip - point : tip + point;
		nvgBeginPath(vg);
		nvgMoveTo(vg, tail, y);
		nvgLineTo(vg, shoulder, y);
		if (point > 0.f)
			nvgLineTo(vg, tip, y + h / 2.f);
		nvgLineTo(vg, shoulder, y + h);
		nvgLineTo(vg, tail, y + h);
		nvgClosePath(vg);
		if (outline) {
			nvgStrokeColor(vg, shapeui::screenColor(color));
			nvgStrokeWidth(vg, box.size.y * 0.01f);
			nvgStroke(vg);
		}
		else {
			nvgFillColor(vg, shapeui::screenColor(color));
			nvgFill(vg);
		}
	}

	// A bar pointed the way it plays, its color fuller the faster. One that
	// stands still has no point, and one at LEVEL 0 isn't there. The track
	// runs from x, w long, and the bar is centered in its height.
	void bar(NVGcontext* vg, float x, float y, float w, float h, const Window& win, const loooop::HeadColor& c, bool outline) {
		if (win.height <= 0.f)
			return;
		const float lane = h;
		h = std::max(lane * win.height, lane * 0.08f);   // the lowest levels still show
		y += (lane - h) / 2.f;
		const float gray = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b;
		const float fullness = 0.1f + 0.9f * std::min(std::fabs(win.speed) * 0.5f, 1.f);   // full at 2x
		auto mix = [&](float v) { return (unsigned char) (gray + (v - gray) * fullness); };
		const NVGcolor color = nvgRGBA(mix(c.r), mix(c.g), mix(c.b), outline ? 190 : 255);

		// One shorter than its point shows as just the point
		const float point = win.speed == 0.f ? 0.f : h * 0.7f, length = std::max(win.size * w, point);
		const float left = clamp(x + win.start * w + (win.size * w - length) / 2.f, x, x + w - length);
		pointed(vg, left, y, length, h, point, win.speed >= 0.f, color, outline);
	}

	// Beside Particules: the grains its knobs make (GrainPortrait.hpp), in
	// Lucarne's colors for where they're panned. Outlined, only some of them.
	void grains(NVGcontext* vg, float x, float y, float w, float h, const Keyframe& f, bool outline) {
		const loooop::GrainPortrait portrait(f);
		const lucarne::ColorScheme& colors = lucarne::scheme(0);
		const float thick = box.size.y * 0.05f;
		for (int i = 0; i < portrait.count; i += outline ? (portrait.count + 4) / 5 : 1) {
			const loooop::GrainBar& b = portrait.bars[i];
			const lucarne::Rgb c = lucarne::mix(colors.panC, b.pan < 0.f ? colors.panL : colors.panR, std::sqrt(std::fabs(b.pan)));
			const float point = thick * portrait.point;
			const float length = std::max(b.length * w, point);   // a short one is just its point
			const float left = clamp(x + (b.x + b.length / 2.f) * w - length / 2.f, x, x + w - length);
			pointed(vg, left, y + (1.f - b.y) * (h - thick), length, thick, point, b.forward,
			        nvgRGBAf(c.r / 255.f, c.g / 255.f, c.b / 255.f, outline ? 0.75f : b.alpha), outline);
		}
	}

	// And its Feedback, Reverb and Dry/wet as meters
	void mix(NVGcontext* vg, float x, float y, float w, float h, const Keyframe& now, const Keyframe& saved) {
		const float wide = w * 0.23f, line = box.size.y * 0.01f;
		for (int i = 0; i < 3; i++) {
			const int k = loooop::GK_FEEDBACK + i;
			const float left = x + (w - wide) * i / 2.f, live = now.values[k], goal = saved.values[k];
			auto rect = [&](float top, float tall) {
				nvgBeginPath(vg);
				nvgRect(vg, left, top, wide, tall);
			};
			rect(y, h);
			nvgFillColor(vg, shapeui::screenColor(shapeui::gridColor()));
			nvgFill(vg);
			if (live > 0.f) {
				rect(y + h * (1.f - live), h * live);
				nvgFillColor(vg, shapeui::screenColor(shapeui::mutedColor()));
				nvgFill(vg);
			}
			if (std::fabs(live - goal) > 0.004f) {   // a line where the keyframe has it
				rect(y + (h - 2.f * line) * (1.f - goal), 2.f * line);
				nvgFillColor(vg, shapeui::screenColor(shapeui::inkColor()));
				nvgFill(vg);
			}
		}
	}

	void drawScreen(NVGcontext* vg) override {
		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		const float w = box.size.x, h = box.size.y, pad = w * 0.06f;

		// In the module browser, an example
		Keyframe now;
		now.heads = 4;
		now.values = {0.5f, 0.25f, 1, 0, 0, 0.7f, 0.2f, 0.7f, -2, 0, 0, 0.25f, 0.35f, 0.5f, 0.5f, 0, 0, 1, 0.12f, 0.12f, -1, 0, 0, 0.4f};
		Keyframe saved = now;
		int current = 2, count = 8;
		bool edited = false, fits = true;
		const char* message = nullptr;
		if (module) {
			count = module->bank.count();
			current = std::min(module->bank.current(), count - 1);
			if (!module->attached())
#ifdef METAMODULE
				message = "Add from the\nExpanders menu\nof Loooop or Lop";
#else
				message = "Place beside\nLoooop or Löp";
#endif
			else if (current < 0)
				message = "SAVE adds\na keyframe";
			else {
				now = module->knobs();
				const Keyframe& f = module->bank.frame(current);
				const int recalled = now.fromParticules() ? module->recallGrainKnobs : module->recallKnobs;
				fits = f.fits(now);
				edited = !module->gliding && !f.matches(now, recalled);
				// A knob the keyframe leaves alone is where it should be
				saved = now;
				for (int i = 0; i < loooop::kKeyframeValues; i++)
					if (f.shares(now, i, recalled))
						saved.values[i] = f.values[i];
			}
		}
		if (message) {
			// A line at a time: MetaModule doesn't wrap text
			const float px = w * 0.08f;
			std::vector<std::string> lines = string::split(message, "\n");
			for (size_t i = 0; i < lines.size(); i++)
				text(vg, w / 2.f, h / 2.f + (i - (lines.size() - 1) / 2.f) * px * 1.3f, px,
				     NVG_ALIGN_CENTER, shapeui::mutedColor(), lines[i]);
			return;
		}

		if (now.fromParticules()) {
			const float top = h * 0.07f, tall = h * 0.72f, meters = w * 0.105f, wide = w - 2.f * pad - meters - w * 0.04f;
			// Unison
			nvgBeginPath(vg);
			nvgRect(vg, pad, top + (tall - h * 0.006f) / 2.f, wide, h * 0.006f);
			nvgFillColor(vg, shapeui::screenColor(shapeui::gridColor()));
			nvgFill(vg);
			grains(vg, pad, top, wide, tall, now, false);
			if (!saved.matches(now, loooop::kAllGrainKnobs))
				grains(vg, pad, top, wide, tall, saved, true);
			mix(vg, w - pad - meters, top, meters, tall, now, saved);
		}

		// Four lanes; one playhead sits in the middle of them
		const float top = h * 0.09f, lane = h * 0.1775f, height = lane * 0.62f, track = w - 2.f * pad;
		const float first = top + lane * (loooop::kKeyframeHeads - now.heads) / 2.f + (lane - height) / 2.f;
		for (int i = 0; i < now.heads; i++) {
			const float y = first + lane * i;
			const loooop::HeadColor& c = loooop::kHeadColors[i];
			nvgBeginPath(vg);
			nvgRect(vg, pad, y, track, height);
			nvgFillColor(vg, shapeui::screenColor(shapeui::gridColor()));
			nvgFill(vg);
			const Window live = window(now, i), goal = window(saved, i);
			bar(vg, pad, y, track, height, live, c, false);
			if (!(goal == live))
				bar(vg, pad, y, track, height, goal, c, true);
		}

		// The number is dimmed when recalling the keyframe would do nothing here
		const float px = h * 0.095f, y = h * 0.895f;
		const std::string number = std::to_string(current + 1), of = "/" + std::to_string(count);
		const float wide = shapeui::textWidth(px, number.size() + of.size());
		const float x = (w - wide) / 2.f;
		text(vg, x, y, px, NVG_ALIGN_LEFT, fits ? shapeui::inkColor() : shapeui::mutedColor(), number);
		text(vg, x + shapeui::textWidth(px, number.size()), y, px, NVG_ALIGN_LEFT, shapeui::mutedColor(), of);
		if (edited) {
			nvgBeginPath(vg);
			nvgCircle(vg, x + wide + px * 0.5f, y, px * 0.16f);
			nvgFillColor(vg, shapeui::screenColor(shapeui::inkColor()));
			nvgFill(vg);
		}
	}
};

#ifndef METAMODULE
// Beside Particules, the plate's outline takes on that module's pink, over the
// one in the panel (panel-specs/frames.yaml). VCV only: MetaModule's faceplate
// is a picture.
struct FramesOutline : TransparentWidget {
	Frames* module = nullptr;

	void draw(const DrawArgs& args) override {
		if (!module || !module->grainHost.load(std::memory_order_relaxed))
			return;
		const float line = mm2px(0.4f);
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, line / 2.f, line / 2.f, box.size.x - line, box.size.y - line, mm2px(1.8f));
		nvgStrokeColor(args.vg, nvgRGB(0xcf, 0x99, 0xa5));
		nvgStrokeWidth(args.vg, line * 1.15f);   // a hair over, to hide the edges of the one beneath
		nvgStroke(args.vg);
	}
};
#endif

struct FramesWidget : ModuleWidget {
	FramesWidget(Frames* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Frames.svg")));

#ifndef METAMODULE
		FramesOutline* outline = createWidget<FramesOutline>(mm2px(Vec(1.5f, 51.61f)));
		outline->box.size = mm2px(Vec(52.88f, 71.29f));
		outline->module = module;
		addChild(outline);
#endif

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/frames.yaml. The display is 4:3, to
		// fill MetaModule's screen
		FramesDisplay* display = createWidget<FramesDisplay>(mm2px(Vec(1.5f, 10.4f)));
		display->box.size = mm2px(Vec(52.88f, 39.66f));
		display->radiusMm = 2.f;   // as the plates
		display->module = module;
		addChild(display);

		using F = Frames;
		// FIRST, PREV and NEXT over SAVE, RESET and DELETE, which has no jack
		static constexpr float x[3] = {8.2f, 21.1f, 34.f}, side = 46.9f;
		static constexpr float control[2] = {67.5f, 101.3f}, jack[2] = {79.5f, 113.3f};
		for (int i = 0; i < F::kButtons; i++) {
			const int row = i >= F::SAVE_PARAM;
			addParam(createParamCentered<VCVButton>(mm2px(Vec(x[i % 3], control[row])), module, i));
			if (i < F::kTriggers)
				addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[i % 3], jack[row])), module, i));
		}
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(side, control[0])), module, F::SELECT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(side, jack[0])), module, F::SELECT_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(side, control[1])), module, F::GLIDE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(side, jack[1])), module, F::GLIDE_INPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Frames* module = getModule<Frames>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		const bool grains = module->grainHost.load(std::memory_order_relaxed);
		menu->addChild(createSubmenuItem("Recall", "", [=](Menu* sub) {
			static const char* const heads[loooop::KF_KNOBS] = {"Size", "Position", "Speed", "Jitter", "Pan", "Level"};
			static const char* const clouds[loooop::kGrainRecalls] = {
				"Time", "Density", "Pitch", "Size", "Shape", "Feedback", "Reverb", "Dry/wet", "Trimpots"};
			std::atomic<int>* const mask = grains ? &module->recallGrainKnobs : &module->recallKnobs;
			for (int k = 0; k < (grains ? int(loooop::kGrainRecalls) : int(loooop::KF_KNOBS)); k++)
				sub->addChild(createBoolMenuItem(grains ? clouds[k] : heads[k], "",
					[=]() { return mask->load() >> k & 1; },
					[=](bool on) {
						withMenuUndo(module, "change recalled knobs", [=]() {
							const int bit = 1 << k, all = *mask;
							*mask = on ? all | bit : all & ~bit;
						});
					}));
		}));
		if (!grains)
			menu->addChild(createBoolMenuItem("Restart playheads", "",
				[=]() { return module->restart.load(); },
				[=](bool on) {
					withMenuUndo(module, "change playhead restart", [=]() { module->restart = on; });
				}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Delete all keyframes", "",
			[=]() { withMenuUndo(module, "delete all keyframes", [=]() { module->bank.clear(); }); },
			module->bank.count() == 0));
	}
};

Model* modelFrames = createModel<Frames, FramesWidget>("Frames");
