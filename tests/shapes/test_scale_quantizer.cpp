#include "shapes/ScaleQuantizer.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace shapes;

static bool near(float a, double b) {
	return std::fabs(a - b) < 1e-5;
}
static int idx(const char* name) {
	for (int i = 0; i < kNumScales; i++)
		if (!std::strcmp(kScales[i].name, name))
			return i;
	assert(false);
	return 0;
}

int main() {
	// Off passes the voltage through
	assert(near(quantizeToScale(0.123f, 0, 0), 0.123));
	// Chromatic: nearest semitone
	int chrom = idx("Chromatic");
	assert(near(quantizeToScale(0.04f, chrom, 0), 0.0));
	assert(near(quantizeToScale(0.05f, chrom, 0), 1 / 12.0));
	// C major: F# (6) is between F and G: a tie goes up to G
	int major = idx("Major");
	assert(near(quantizeToScale(6 / 12.f, major, 0), 7 / 12.0));
	assert(near(quantizeToScale(5.4f / 12.f, major, 0), 5 / 12.0));
	// Negative voltages and other octaves: B below C is in C major
	assert(near(quantizeToScale(-1 / 12.f, major, 0), -1 / 12.0));
	assert(near(quantizeToScale(-1.5f / 12.f, major, 0), -1 / 12.0));
	assert(near(quantizeToScale(2.f + 1 / 12.f, major, 0), 2.0 + 2 / 12.0));
	// Root moves the scale: D major has F# and C#
	assert(near(quantizeToScale(6 / 12.f, major, 2), 6 / 12.0));
	assert(near(quantizeToScale(0.f, major, 2), 1 / 12.0) || near(quantizeToScale(0.f, major, 2), -1 / 12.0));
	// Dominant pentatonic in C: C D E G Bb; A (9) is a tie between G and Bb: up
	int dom = idx("Dominant pentatonic");
	assert(near(quantizeToScale(9 / 12.f, dom, 0), 10 / 12.0));
	assert(near(quantizeToScale(11 / 12.f, dom, 0), 12 / 12.0) || near(quantizeToScale(11 / 12.f, dom, 0), 10 / 12.0));
	assert(near(quantizeToScale(5.4f / 12.f, dom, 0), 4 / 12.0));
	// Whole tone: only even semitones from C
	int whole = idx("Whole tone");
	for (int s = -24; s <= 24; s++) {
		float q = quantizeToScale(s / 12.f, whole, 0);
		int n = (int) std::lround(q * 12.0);
		assert((n % 2 + 2) % 2 == 0);
		assert(std::abs(n - s) <= 1);
	}
	// Every scale returns one of its own notes, never more than a few semitones away
	for (int sc = 1; sc < kNumScales; sc++)
		for (int root = 0; root < 12; root++)
			for (int s = -130; s <= 130; s++) {
				float v = s / 120.f;
				float q = quantizeToScale(v, sc, root);
				int n = (int) std::lround(q * 12.0);
				assert(near(q, n / 12.0));
				assert(kScales[sc].notes & (1u << (((n - root) % 12 + 12) % 12)));
				assert(std::fabs(q - v) <= 2.0 / 12.0 + 1e-6);
			}
	// Not finite: unchanged
	assert(std::isnan(quantizeToScale(NAN, major, 0)));
	printf("test_scale_quantizer: ok\n");
	return 0;
}
