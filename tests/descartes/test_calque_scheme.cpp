#include "../../src/calque/CalqueScheme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// Calque's schemes: every row readable on its background and told apart from
// the others, accents told apart from plain hits.

using calque::Rgb;

static int failures = 0;
static void check(bool ok, const char* scheme, const char* what, int a, int b = -1) {
	if (ok) return;
	std::printf("FAIL: %s: %s (row %d, %d)\n", scheme, what, a, b);
	failures++;
}
static float lin(int v) {
	float c = v / 255.f;
	return c <= 0.03928f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
static float lum(Rgb c) { return 0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b); }
static float contrast(Rgb a, Rgb b) {
	float x = lum(a), y = lum(b);
	return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}
static float dist(Rgb a, Rgb b) {
	float r = a.r - b.r, g = a.g - b.g, bl = a.b - b.b;
	return std::sqrt(r * r + g * g + bl * bl);
}

int main() {
	for (int i = 0; i < lucarne::kNumSchemes; i++) {
		const calque::Colors c = calque::colors(i);
		const char* name = lucarne::kSchemes[i].name;
		for (int r = 0; r < calque::kRows; r++) {
			check(contrast(c.row[r], c.bg) >= 3.f, name, "row contrast under 3", r);
			for (int q = 0; q < r; q++)
				check(dist(c.row[r], c.row[q]) >= 48.f, name, "rows too alike", r, q);
			if (r < 3)
				check(dist(c.row[r], calque::mix(c.row[r], c.hi, 0.45f)) >= 20.f, name, "accent too like a hit", r);
		}
		check(contrast(c.text, c.bg) >= 2.f, name, "text contrast", -1);
	}
	check(calque::colors(-1).row == calque::kRowColors[0] && calque::colors(99).row == calque::kRowColors[0],
	      "range", "out-of-range index", -1);
	for (const char* n : calque::kNames)
		check(std::strlen(n) <= 5, n, "name over 5 letters", -1);
	std::printf(failures ? "%d failures\n" : "calque schemes ok\n", failures);
	return failures != 0;
}
