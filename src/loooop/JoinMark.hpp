#pragma once
#include "ExpanderChain.hpp"

// VCV only: a small, faint O, as in the titles, across the seam between a looper
// and an expander, or two expanders. Each module draws the half on its own
// side, above Tape's outline and between the screws.
#ifndef METAMODULE
namespace loooop {

struct JoinMark : TransparentWidget {
	Module* module = nullptr;
	bool left = false;   // which edge of the module it's on

	static bool joins(Module* m, bool left) {
		Module* other = m ? neighbor(m, left) : nullptr;
		if (!other)
			return false;
		const bool expander = dynamic_cast<LooperExpander*>(m), otherExpander = dynamic_cast<LooperExpander*>(other);
		return (expander && otherExpander)
			|| (expander && dynamic_cast<LooperHost*>(other))
			|| (otherExpander && dynamic_cast<LooperHost*>(m));
	}

	void draw(const DrawArgs& args) override {
		if (!joins(module, left))
			return;
		nvgSave(args.vg);
		nvgTranslate(args.vg, left ? 0.f : box.size.x, box.size.y / 2.f);   // the center of the O
		// The middle of the line: half the O's width and height, and the cut at
		// its corners
		const float x = mm2px(left ? 1.525f : -1.525f), y = mm2px(1.885f), cut = mm2px(0.455f);
		const float cutX = left ? cut : -cut;
		nvgBeginPath(args.vg);
		nvgMoveTo(args.vg, 0.f, -y);
		nvgLineTo(args.vg, x - cutX, -y);
		nvgLineTo(args.vg, x, cut - y);
		nvgLineTo(args.vg, x, y - cut);
		nvgLineTo(args.vg, x - cutX, y);
		nvgLineTo(args.vg, 0.f, y);
		nvgStrokeWidth(args.vg, mm2px(0.35f));
		nvgStrokeColor(args.vg, nvgRGBAf(0xe8 / 255.f, 0xe8 / 255.f, 0xe8 / 255.f, 0.35f));
		nvgStroke(args.vg);
		nvgRestore(args.vg);
	}
};

// Call once the panel is set, for the width
inline void addJoinMarks(ModuleWidget* widget) {
	for (bool left : {true, false}) {
		JoinMark* mark = new JoinMark;
		// Inside the panel, or Rack skips drawing it
		mark->box.size = mm2px(Vec(1.7f, 4.12f));
		mark->box.pos = Vec(left ? 0.f : widget->box.size.x - mark->box.size.x, mm2px(0.64f));
		mark->module = widget->module;
		mark->left = left;
		widget->addChild(mark);
	}
}

} // namespace loooop
#endif
