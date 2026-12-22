#pragma once

namespace shapes {

// Reads a button param with a narrow hysteresis band: pressed above 0.55,
// released below 0.45. A real button sends only 0 or 1, so it behaves as
// before; a MetaModule knob mapped to the button and resting near halfway
// no longer presses it again and again as its reading wobbles.
struct ButtonLatch {
	static constexpr float kPress = 0.55f;
	static constexpr float kRelease = 0.45f;
	bool held = false;

	bool process(float value) {
		held = held ? value > kRelease : value > kPress;
		return held;
	}
};

} // namespace shapes
