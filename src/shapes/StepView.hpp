#pragma once
#include <algorithm>
#include <cmath>

namespace shapes {

// Steps a display shows at once; longer sequences page
constexpr int kViewSteps = 64;

// First step of the page holding step index (pages of kViewSteps from step 1)
inline int viewStart(int count, int index) {
	if (count <= kViewSteps)
		return 0;
	index = std::clamp(index, 0, count - 1);
	return index / kViewSteps * kViewSteps;
}

// First event of the recording view: the newest kViewSteps events, sliding one at a time
inline int recentStart(int count) {
	return std::max(count - kViewSteps, 0);
}

// Vertical range for n values: their span padded 10% each side, at least
// 1 V, centred. Non-finite values are skipped; none at all gives -0.5..0.5.
struct ViewRange {
	float lo = -0.5f, hi = 0.5f;
	// Where columns grow from: 0 V, or the edge nearest it
	float base() const {
		return std::clamp(0.f, lo, hi);
	}
};

inline ViewRange viewRange(const float* v, int n) {
	float lo = INFINITY, hi = -INFINITY;
	for (int i = 0; i < n; i++) {
		if (!std::isfinite(v[i]))
			continue;
		lo = std::min(lo, v[i]);
		hi = std::max(hi, v[i]);
	}
	ViewRange r;
	if (lo > hi)
		return r;
	float pad = 0.1f * (hi - lo);
	r.lo = lo - pad;
	r.hi = hi + pad;
	if (r.hi - r.lo < 1.f) {
		float mid = 0.5f * (lo + hi);
		r.lo = mid - 0.5f;
		r.hi = mid + 0.5f;
	}
	return r;
}

}  // namespace shapes
