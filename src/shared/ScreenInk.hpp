#pragma once
// A display color for NanoVG. MetaModule draws text without its opacity and
// other translucent colors too strongly, and its LCD flattens colors: so
// there `c` is mixed over the background `bg` here, then boosted.

#include "plugin.hpp"
#include "lucarne/DrawList.hpp"
#ifdef METAMODULE
#include "shared/DisplayBoost.hpp"
#endif

inline NVGcolor screenInk(lucarne::Rgb c, float alpha, lucarne::Rgb bg) {
#ifdef METAMODULE
	static const lucarne::DisplayBoost boost{lucarne::DisplayBoost::kMetaModule};
	c = boost.apply(lucarne::mix(bg, c, alpha));
	return nvgRGB(c.r, c.g, c.b);
#else
	return nvgRGBAf(c.r / 255.f, c.g / 255.f, c.b / 255.f, alpha);
#endif
}
