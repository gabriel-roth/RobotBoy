// Frames beside Retours: the picture of the echoes.
#include "../../src/loooop/EchoPortrait.hpp"
#include <cstdio>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}

static Keyframe echoes() {
	Keyframe f;
	f.heads = kFromRetours;
	f.values[BK_INTERVAL] = 0.3f;
	f.values[BK_PITCH] = f.values[BK_FILTER] = f.values[BK_DRY_WET] = 0.5f;
	f.values[BK_FEEDBACK] = 0.6f;
	return f;
}

static bool inside(const EchoPortrait& p) {
	bool ok = p.count >= 1 && p.count <= EchoPortrait::kMax && p.dry >= 0.f && p.dry <= 1.f;
	for (int i = 0; i < p.count; ++i) {
		const EchoBar& b = p.bars[i];
		ok &= b.x >= 0.f && b.width > 0.f && b.x + b.width <= 1.0001f && b.bottom >= 0.f && b.bottom < b.top && b.top <= 1.0001f
			&& b.peak >= 0.f && b.peak <= 1.f && b.fall >= 0.f && b.fall <= 1.f && b.alpha > 0.f && b.alpha <= 1.f;
	}
	return ok;
}

int main() {
	Keyframe grains = echoes(), looper;
	grains.heads = kFromParticules;
	looper.heads = 4;
	check(!echoes().shares(grains, BK_TIME, kAllBeadsKnobs) && !echoes().shares(looper, BK_TIME, kAllBeadsKnobs)
		&& echoes().shares(echoes(), BK_TIME, kAllBeadsKnobs), "Retours' keyframes share only with Retours");
	check(beadsKnobClamp(kFromRetours, BK_FILTER, -1.f) == 0.f && beadsKnobClamp(kFromRetours, BK_FILTER_CV, -1.f) == -1.f, "Filter's range isn't Size's");

	bool ok = true;
	for (int k = 0; k < BK_KNOBS; ++k)
		for (float interval : {0.f, 0.5f, 0.52f, 1.f})
			for (float feedback : {0.f, 1.f})
				for (float v : {-1.f, 0.f, 0.5f, 1.f}) {
					Keyframe f = echoes();
					f.values[BK_INTERVAL] = interval;
					f.values[BK_FEEDBACK] = feedback;
					f.values[k] = beadsKnobClamp(kFromRetours, k, v);
					ok &= inside(EchoPortrait(f));
				}
	Keyframe f = echoes();
	for (int k = 0; k < BK_KNOBS; ++k)
		f.values[k] = 1.f;
	check(ok && inside(EchoPortrait(f)), "every knob at its ends and noon stays on the screen, with an echo");

	f = echoes();
	const EchoPortrait plain(f);
	check(plain.count >= 3 && plain.bars[1].top - plain.bars[1].bottom < plain.bars[0].top - plain.bars[0].bottom
		&& plain.bars[1].x < plain.bars[0].x && !plain.bars[0].second, "echoes get smaller and further back");
	f.values[BK_FEEDBACK] = 0.f;
	check(EchoPortrait(f).count == 1, "without Feedback there's one");
	f = echoes();
	f.values[BK_INTERVAL] = 0.7f;
	const EchoPortrait two(f);
	check(two.bars[1].second && two.bars[1].x > two.bars[0].x, "right of noon there's a second, sooner tap");
	f = echoes();
	f.values[BK_PITCH] = 0.8f;
	const EchoPortrait up(f);
	check(up.bars[1].bottom + up.bars[1].top > up.bars[0].bottom + up.bars[0].top && up.bars[0].bottom + up.bars[0].top > 1.f, "Pitch up climbs with each repeat");
	f = echoes();
	f.values[BK_FILTER] = 0.2f;
	const EchoPortrait dark(f);
	check(dark.bars[0].top < plain.bars[0].top && std::fabs(dark.bars[0].bottom - plain.bars[0].bottom) < 1e-5f, "a low-pass takes the top off");

	// Nothing jumps during a glide, whichever knob it moves
	bool smooth = true;
	for (int k = 0; k < BK_KNOBS; ++k)
		for (int i = 1; i <= 4000; ++i) {
			f = echoes();
			const float lo = k >= BK_TIME_AR ? -1.f : 0.f;
			f.values[k] = lo + (1.f - lo) * (i - 1) / 4000.f;
			const EchoPortrait a(f);
			f.values[k] = lo + (1.f - lo) * i / 4000.f;
			const EchoPortrait b(f);
			for (int j = 0; j < EchoPortrait::kMax; ++j) {
				auto find = [j](const EchoPortrait& p) -> const EchoBar* {
					for (int n = 0; n < p.count; ++n)
						if (p.bars[n].repeat * 2 + p.bars[n].second == j)
							return &p.bars[n];
					return nullptr;
				};
				const EchoBar *was = find(a), *is = find(b);
				const float x = was ? was->alpha : 0.f, y = is ? is->alpha : 0.f;
				bool here = std::fabs(x - y) < 0.08f;
				if (was && is && x > 0.1f && y > 0.1f)
					here &= std::fabs(was->x - is->x) < 0.03f && std::fabs(was->top - is->top) < 0.03f;
				if (!here && smooth)
					std::printf("  knob %d at %.4f, bar %d: alpha %.3f to %.3f\n", k, f.values[k], j, x, y);
				smooth &= here;
			}
		}
	check(smooth, "and nothing jumps as a knob turns");
	std::printf("%d failure(s)\n", failures);
	return failures != 0;
}
