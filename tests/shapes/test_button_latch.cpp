// A button read with a narrow hysteresis band, so a knob mapped to a button
// and resting near halfway doesn't press it over and over.
#include "shapes/ButtonLatch.hpp"
#include <cassert>
#include <cstdio>

using namespace shapes;

static void plainButtonUnchanged() {
	ButtonLatch b;
	assert(!b.process(0.f));
	assert(b.process(1.f));
	assert(b.process(1.f));
	assert(!b.process(0.f));
}

static void wobbleNearHalfIsIgnored() {
	ButtonLatch b;
	int presses = 0;
	bool last = false;
	for (int i = 0; i < 100; i++) {
		bool now = b.process(i % 2 ? 0.52f : 0.48f);
		if (now && !last) presses++;
		last = now;
	}
	assert(presses == 0);
}

static void wobbleWhileHeldStaysHeld() {
	ButtonLatch b;
	assert(b.process(0.6f));
	for (int i = 0; i < 100; i++)
		assert(b.process(i % 2 ? 0.52f : 0.48f));
	assert(!b.process(0.44f));
}

static void smallTurnPresses() {
	ButtonLatch b;
	assert(!b.process(0.54f));
	assert(b.process(0.56f));
	assert(b.process(0.46f));
	assert(!b.process(0.44f));
}

int main() {
	plainButtonUnchanged();
	wobbleNearHalfIsIgnored();
	wobbleWhileHeldStaysHeld();
	smallTurnPresses();
	printf("test_button_latch: ok\n");
	return 0;
}
