// Descartes fills (src/descartes/Fills.cpp): every rule against the approved
// Python ones, hit for hit, and what must hold at every length.
#include "descartes/Fills.hpp"
#include "fills_golden.hpp"
#include <cstdio>

using namespace descartes;

static int failures = 0;
static void check(bool ok, const char* what, int a = 0, int b = 0, int c = 0) {
	if (!ok && failures++ < 20)
		std::printf("  FAIL %s [%d][%d][%d]\n", what, a, b, c);
}

static FillPattern groove(int x, int y, bool sixteenths, int density = 128, int ratio = 110) {
	Engine e;
	Settings s;
	s.x = x;
	s.y = y;
	s.ratio = ratio;
	s.fill[0] = s.fill[1] = s.fill[2] = density;
	e.tick(s, 1);
	Preview p;
	e.preview(s, p);
	FillPattern g;
	// The study's grooves have sixteenths only
	for (int k = 1; sixteenths && k < 32; k += 2)
		p.triggers[k] = p.accents[k] = 0;
	fillSource(p, g);
	return g;
}

int main() {
	for (const FillGolden& f : kFillGolden) {
		FillPattern g = groove(f.x, f.y, true, f.density, f.ratio);
		buildFill(f.kind, f.beats, g);
		// The study's grid is ticks, two units; its ratchets round down
		uint8_t t[96] = {}, a[96] = {};
		for (int u = 0; u < kUnitsPerBar; u++) {
			t[u / 2] |= g.triggers[u];
			a[u / 2] |= g.accents[u];
		}
		for (int i = 0; i < 96; i++) {
			check(t[i] == f.triggers[i], "golden triggers", f.kind, f.beats, i);
			check(a[i] == f.accents[i], "golden accents", f.kind, f.beats, i);
		}
	}
	// Any groove, any length: nothing before the fill changes, no accent
	// without its hit, and something plays
	for (int kind = 0; kind < kNumFillKinds; kind++)
		for (int beats = 1; beats <= 4; beats++)
			for (int x = 0; x < 256; x += 17)
				for (int y = 0; y < 256; y += 51) {
					const FillPattern was = groove(x, y, false);
					FillPattern g = was;
					buildFill(kind, beats, g);
					const int a = kUnitsPerBar - beats * kUnitsPerBeat;
					int hits = 0;
					for (int u = 0; u < kUnitsPerBar; u++) {
						if (u < a)
							check(g.triggers[u] == was.triggers[u] && g.accents[u] == was.accents[u], "before the fill", kind, beats, u);
						else
							hits += g.triggers[u] != 0;
						check(!(g.accents[u] & ~g.triggers[u]), "accent without a hit", kind, beats, u);
					}
					// These only copy hits, so a silent stretch can stay silent
					const bool copies = kind == kFillEcho || kind == kFillRatchet || kind == kFillDouble;
					check(hits > 0 || copies, "empty fill", kind, beats);
				}
	// Four to a sixteenth, evenly: ratchet's last quarter
	FillPattern g;
	g.triggers[kUnitsPerBar - 12] = 4;
	buildFill(kFillRatchet, 1, g);
	for (int i = 0; i < 12; i++)
		check((g.triggers[kUnitsPerBar - 12 + i] == 4) == (i % 3 == 0), "even ratchet", i);
	std::printf(failures ? "FAILED: %d\n" : "fills: all passed\n", failures);
	return failures != 0;
}
