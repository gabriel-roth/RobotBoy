#pragma once
#include <cmath>
#include <cstdint>
#include <initializer_list>

// Mockingbird's Quantize output: a short list of scales, each a set of
// semitones above the root (bit n: n semitones), and the nearest note of one
// to a voltage at 1 V/octave, 0 V being C.
namespace shapes {

struct QuantizeScale {
	const char* name;
	uint16_t notes;
};

constexpr uint16_t notesOf(std::initializer_list<int> semis) {
	uint16_t m = 0;
	for (int s : semis)
		m |= (uint16_t) (1u << s);
	return m;
}

// Index 0 is Off; the menu shows the names in this order
inline const QuantizeScale kScales[] = {
	{"Off", 0},
	{"Chromatic", 0x0fff},
	{"Major", notesOf({0, 2, 4, 5, 7, 9, 11})},
	{"Natural minor", notesOf({0, 2, 3, 5, 7, 8, 10})},
	{"Dorian", notesOf({0, 2, 3, 5, 7, 9, 10})},
	{"Phrygian", notesOf({0, 1, 3, 5, 7, 8, 10})},
	{"Lydian", notesOf({0, 2, 4, 6, 7, 9, 11})},
	{"Mixolydian", notesOf({0, 2, 4, 5, 7, 9, 10})},
	{"Locrian", notesOf({0, 1, 3, 5, 6, 8, 10})},
	{"Harmonic minor", notesOf({0, 2, 3, 5, 7, 8, 11})},
	{"Melodic minor", notesOf({0, 2, 3, 5, 7, 9, 11})},
	{"Major pentatonic", notesOf({0, 2, 4, 7, 9})},
	{"Minor pentatonic", notesOf({0, 3, 5, 7, 10})},
	{"Dominant pentatonic", notesOf({0, 2, 4, 7, 10})},
	{"Blues", notesOf({0, 3, 5, 6, 7, 10})},
	{"Whole tone", notesOf({0, 2, 4, 6, 8, 10})},
};
constexpr int kNumScales = sizeof(kScales) / sizeof(kScales[0]);

inline const char* const kRootNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

// The scale note nearest v (a tie goes up); v itself with scale 0 (Off) or
// out of range. root: 0 (C) to 11 (B).
inline float quantizeToScale(float v, int scale, int root) {
	if (scale <= 0 || scale >= kNumScales || !std::isfinite(v))
		return v;
	uint16_t notes = kScales[scale].notes;
	double semis = v * 12.0;
	int base = (int) std::floor(semis);
	int best = base;
	double bestDist = 1e9;
	// Every scale here has a note in any 7 semitones, so +-6 around base reaches one
	for (int k = base - 6; k <= base + 7; k++) {
		int degree = ((k - root) % 12 + 12) % 12;
		if (!(notes & (1u << degree)))
			continue;
		double d = std::fabs(k - semis);
		// Within float error of a tie counts as one
		if (d < bestDist - 1e-4 || (std::fabs(d - bestDist) <= 1e-4 && k > best)) {
			best = k;
			bestDist = d;
		}
	}
	return (float) (best / 12.0);
}

}  // namespace shapes
