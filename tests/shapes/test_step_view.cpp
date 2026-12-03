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

static ViewRange vr(float lo, float hi) {
	ViewRange r;
	r.lo = lo;
	r.hi = hi;
	return r;
}

// The shown scale only moves when the values leave it or fill too little of it
static void sticky() {
	// Slack 1: always the values' own range
	ViewRange r = stickyRange(vr(-5, 5), true, vr(0, 1), 1.f);
	assert(near(r.lo, 0) && near(r.hi, 1));
	// No scale yet: the values' range widened by the slack about its middle
	r = stickyRange(vr(0, 0), false, vr(0, 2), 1.5f);
	assert(near(r.lo, -0.5f) && near(r.hi, 2.5f));
	// Inside the shown scale and filling enough of it: unchanged
	r = stickyRange(vr(-0.5f, 2.5f), true, vr(0.2f, 1.8f), 1.5f);
	assert(near(r.lo, -0.5f) && near(r.hi, 2.5f));
	// Leaving it: the new range widened by the slack
	r = stickyRange(vr(-0.5f, 2.5f), true, vr(0, 4), 1.5f);
	assert(near(r.lo, -1) && near(r.hi, 5));
	// Filling less than 1 / slack^2 of it: zooms in
	r = stickyRange(vr(-10, 10), true, vr(0, 2), 1.5f);
	assert(near(r.lo, -0.5f) && near(r.hi, 2.5f));
	// Just over 1 / slack^2: kept
	r = stickyRange(vr(-1, 3.4f), true, vr(0, 2), 1.5f);
	assert(near(r.lo, -1) && near(r.hi, 3.4f));
}

int main() {
	paging();
	recent();
	range();
	sticky();
	printf("test_step_view ok\n");
	return 0;
}
