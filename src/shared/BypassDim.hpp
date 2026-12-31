#pragma once
#include <rack.hpp>

// While in scope, dims what a display draws on the light layer if its module
// is bypassed. Rack does so in ModuleWidget::draw(), which doesn't reach
// drawLayer(). VCV only.
struct BypassDim {
	NVGcontext* vg;
	BypassDim(NVGcontext* vg, rack::widget::Widget* display) : vg(vg) {
		nvgSave(vg);
#ifndef METAMODULE
		auto* mw = display->getAncestorOfType<rack::app::ModuleWidget>();
		if (mw && mw->module && mw->module->isBypassed())
			nvgAlpha(vg, 0.33f);   // as ModuleWidget::draw()
#endif
	}
	~BypassDim() { nvgRestore(vg); }
	BypassDim(const BypassDim&) = delete;
	BypassDim& operator=(const BypassDim&) = delete;
};
