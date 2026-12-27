// Frames beside Particules: its keyframes and the picture of the grains.
#include "../../src/loooop/GrainPortrait.hpp"
#include <cstdio>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}

static Keyframe grains() {
	Keyframe f;
	f.heads = kFromParticules;
	for (int k = 0; k <= BK_DRY_WET; ++k)
		f.values[k] = k == BK_SIZE ? 0.f : 0.5f;
	return f;
}

static void testKeyframes() {
	const Keyframe a = grains();
	Keyframe b = a, looper;
	looper.heads = 4;
	looper.values.fill(0.9f);
	b.values[BK_SHAPE_AR] = -0.4f;
	check(!a.matches(b, kAllBeadsKnobs), "a trimpot counts as an edit");
	check(a.matches(b, kAllBeadsKnobs & ~(1 << BK_TIME_AR)), "unless Recall leaves the trimpots out");
	check(!a.fits(looper) && !looper.fits(a) && a.fits(b), "a looper's keyframe doesn't fit Particules");
	check(a.matches(looper, kAllKnobs) && !a.has(0, KF_SIZE), "and shares nothing with it");
	KeyframeGlide g;
	auto none = [](int, int, float) {};
	g.begin(a, looper, kAllBeadsKnobs, 1.f);
	check(!g.active(), "so there's nothing to glide to");

	Keyframe now = a, to = a;
	for (int k = 0; k < BK_KNOBS; ++k)
		to.values[k] = 1.f;
	g.begin(now, to, kAllBeadsKnobs & ~(1 << BK_PITCH), 1.f);
	auto set = [&](int h, int k, float v) { now.values[Keyframe::index(h, k)] = v; };
	g.step(now, 0.5f, set);
	check(std::fabs(now.values[BK_TIME] - 0.75f) < 1e-5f && std::fabs(now.values[BK_DRY_WET_CV] - 0.5f) < 1e-5f
		&& now.values[BK_PITCH] == 0.5f, "a glide moves all 15 but the one left out");
	now.values[BK_SIZE] = -0.9f;
	g.step(now, 0.6f, set);
	check(now.values[BK_SIZE] == -0.9f && now.values[BK_TIME] == 1.f && !g.active(), "a knob turned meanwhile stays");
	check(now.values[BK_KNOBS] == 0.f, "nothing past the last knob moves");
	g.step(now, 1.f, none);
	check(beadsKnobClamp(kFromParticules, BK_SIZE, -2.f) == -1.f && beadsKnobClamp(kFromParticules, BK_TIME, -2.f) == 0.f && beadsKnobClamp(kFromParticules, BK_PITCH, NAN) <= 1.f, "loaded values are kept in range");
}

static bool inside(const GrainPortrait& p) {
	bool ok = p.count >= 1 && p.count <= GrainPortrait::kMax;
	for (int i = 0; i < p.count; ++i) {
		const GrainBar& b = p.bars[i];
		ok &= b.x >= 0.f && b.length > 0.f && b.x + b.length <= 1.0001f && b.y >= 0.f && b.y <= 1.f
			&& b.alpha >= 0.f && b.alpha <= 1.f && std::fabs(b.pan) <= 1.f;
	}
	return ok;
}

static void testPortrait() {
	bool ok = true;
	for (int k = 0; k < BK_KNOBS; ++k)
		for (float density : {0.f, 0.5f, 1.f})
			for (float v : {-1.f, 0.f, 0.5f, 1.f}) {
				Keyframe f = grains();
				f.values[BK_DENSITY] = density;
				f.values[k] = beadsKnobClamp(kFromParticules, k, v);
				ok &= inside(GrainPortrait(f));
			}
	Keyframe f = grains();
	for (int k = 0; k < BK_KNOBS; ++k)
		f.values[k] = 1.f;
	check(ok && inside(GrainPortrait(f)), "every knob at its ends and noon stays on the screen");

	f = grains();
	const GrainPortrait noon(f);
	check(noon.count == 1 && noon.bars[0].alpha < 0.3f && noon.bars[0].pan == 0.f, "Density at noon leaves one dim bar");
	f.values[BK_DENSITY] = 0.f;
	const GrainPortrait steady(f);
	bool even = steady.count == GrainPortrait::kMax;
	for (int i = 0; i < steady.count; ++i)
		even &= steady.bars[i].y == 0.5f && steady.bars[i].pan == 0.f;
	check(even, "to the left they're many, level and centered");
	f.values[BK_DENSITY] = 1.f;
	const GrainPortrait cloud(f), again(f);
	check(cloud.bars[3].pan != 0.f && cloud.bars[3].x == again.bars[3].x, "to the right they scatter, the same every time");

	f.values[BK_SIZE] = -0.3f;
	const GrainPortrait shortest(f);
	f.values[BK_SIZE] = -1.f;
	const GrainPortrait back(f);
	f.values[BK_SIZE] = 1.f;
	const GrainPortrait forth(f);
	check(shortest.bars[0].length < 0.1f && !back.bars[0].forward && forth.bars[0].forward
		&& back.bars[0].length > 0.4f && forth.bars[0].length > 0.4f, "Size is shortest near 10 o'clock and reversed below");

	// No jumps as a glide passes through noon and as bars come and go
	bool smooth = true;
	for (int i = 1; i <= 2000; ++i) {
		f = grains();
		f.values[BK_DENSITY] = (i - 1) / 2000.f;
		const GrainPortrait a(f);
		f.values[BK_DENSITY] = i / 2000.f;
		const GrainPortrait b(f);
		for (int j = 0; j < GrainPortrait::kMax; ++j) {
			const float was = j < a.count ? a.bars[j].alpha : 0.f, is = j < b.count ? b.bars[j].alpha : 0.f;
			smooth &= std::fabs(was - is) < 0.02f;
			if (was > 0.05f && is > 0.05f)
				smooth &= std::fabs(a.bars[j].x - b.bars[j].x) < 0.01f;
		}
	}
	check(smooth, "bars fade in and slide as Density turns");
}

int main() {
	testKeyframes();
	testPortrait();
	std::printf("%d failure(s)\n", failures);
	return failures != 0;
}
