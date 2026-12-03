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

// The scale a display shows, sticky so edits don't rescale it at every step.
// need is the values' own range (viewRange). The shown range is kept while it
// holds need and need fills at least 1 / slack^2 of it; otherwise it becomes
// need widened by slack about its middle, leaving room to edit before the
// next change. slack 1 always shows need.
inline ViewRange stickyRange(ViewRange shown, bool haveShown, ViewRange need, float slack) {
	slack = std::max(slack, 1.f);
	float needSpan = need.hi - need.lo;
	if (haveShown && shown.lo <= need.lo && shown.hi >= need.hi
		&& shown.hi - shown.lo <= needSpan * slack * slack * 1.0001f)
		return shown;
	float mid = 0.5f * (need.lo + need.hi), half = 0.5f * needSpan * slack;
	ViewRange r;
	r.lo = mid - half;
	r.hi = mid + half;
	return r;
}

}  // namespace shapes
