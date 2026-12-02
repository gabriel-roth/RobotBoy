// Mockingbird display layout: paging and the vertical range
#include "shapes/StepView.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace shapes;

static bool near(float a, float b) {
	return std::fabs(a - b) < 1e-5f;
}

static void paging() {
	assert(viewStart(0, 0) == 0);
	assert(viewStart(1, 0) == 0);
	assert(viewStart(64, 63) == 0);
	assert(viewStart(65, 63) == 0);
	assert(viewStart(65, 64) == 64);
	assert(viewStart(256, 255) == 192);
	assert(viewStart(256, 128) == 128);
	assert(viewStart(200, 199) == 192);
	// Out of range indices land on the first or last page
	assert(viewStart(256, 999) == 192);
	assert(viewStart(256, -3) == 0);
	assert(viewStart(1024, 1023) == 960);
}

static void recent() {
	assert(recentStart(0) == 0);
	assert(recentStart(64) == 0);
	assert(recentStart(65) == 1);
	assert(recentStart(1024) == 960);
}

static void range() {
	ViewRange e = viewRange(nullptr, 0);
	assert(near(e.lo, -0.5f) && near(e.hi, 0.5f) && near(e.base(), 0.f));

	// Flat: 1 V around the value, columns from the bottom edge
	float flat[3] = {3.f, 3.f, 3.f};
	ViewRange f = viewRange(flat, 3);
	assert(near(f.lo, 2.5f) && near(f.hi, 3.5f) && near(f.base(), 2.5f));

	// Full scale: padded past +-10 V
	float full[2] = {-10.f, 10.f};
	ViewRange w = viewRange(full, 2);
	assert(near(w.lo, -12.f) && near(w.hi, 12.f) && near(w.base(), 0.f));

	// All negative: columns hang from the top edge
	float neg[2] = {-5.f, -3.f};
	ViewRange n = viewRange(neg, 2);
	assert(near(n.lo, -5.2f) && near(n.hi, -2.8f) && near(n.base(), -2.8f));

	// Non-finite values are skipped
	float bad[3] = {NAN, 1.f, INFINITY};
	ViewRange b = viewRange(bad, 3);
	assert(near(b.lo, 0.5f) && near(b.hi, 1.5f));
}

int main() {
	paging();
	recent();
	range();
	printf("test_step_view ok\n");
	return 0;
}
