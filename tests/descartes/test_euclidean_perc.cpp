// Descartes's percussion in Euclidean mode (DescartesEngine.hpp
// EuclideanLoops): evenly spaced hits in the rests of the K/S/H loops.
#include "descartes/DescartesEngine.hpp"
#include <cstdio>
#include <random>

using namespace descartes;

static int failures = 0;
static void check(bool ok, const char* what, int a = 0, int b = 0) {
	if (!ok) {
		if (failures < 20)
			std::printf("  FAIL %s [%d][%d]\n", what, a, b);
		failures++;
	}
}

static Settings euclid(int k, int s, int h, uint8_t fk, uint8_t fs, uint8_t fh, uint8_t ratio) {
	Settings o;
	o.euclidean = true;
	o.x = (k - 1) << 3; o.y = (s - 1) << 3; o.chaos = (h - 1) << 3;
	o.fill[0] = fk; o.fill[1] = fs; o.fill[2] = fh;
	o.ratio = ratio;
	return o;
}

static Settings randomEuclid(std::mt19937& rng) {
	auto r = [&](int n) { return int(rng() % n); };
	Settings s = euclid(1 + r(32), 1 + r(32), 1 + r(32), r(256), r(256), r(256), r(256));
	s.interplay = r(201);
	s.jitter = r(kJitterMax + 1);
	return s;
}

// Ratio 0: no percussion. A K/S/H loop that had hits keeps one at any Ratio.
static void ratio() {
	std::mt19937 rng(1);
	for (int n = 0; n < 400; n++) {
		Settings s = randomEuclid(rng), dry = s;
		dry.ratio = 0;
		Engine a, b;
		int hits[2][3] = {};
		for (int t = 0; t < 160; t++) {
			uint8_t x = a.tick(dry, 6).triggers, y = b.tick(s, 6).triggers;
			check(!(x & 0x78), "ratio 0: no percussion", n, t);
			for (int i = 0; i < 3; i++) {
				hits[0][i] += x >> i & 1;
				hits[1][i] += y >> i & 1;
			}
		}
		for (int i = 0; i < 3; i++) {
			check((hits[0][i] > 0) == (hits[1][i] > 0), "thinning never silences", n, i);
			check(hits[1][i] <= hits[0][i], "thinning never adds", n, i);
		}
	}
}

// INTERPLAY 100 %: never on the parent's hits, JITTER included. 200 %: on no
// K/S/H hit at all.
static void interplay() {
	std::mt19937 rng(2);
	for (int n = 0; n < 400; n++) {
		Settings s = randomEuclid(rng);
		s.ratio = 255;
		for (int i : {100, 200}) {
			s.interplay = i;
			Engine e;
			for (int t = 0; t < 200; t++) {
				uint8_t o = e.tick(s, 6).triggers;
				for (int slot = 0; slot < kNumPercOutputs; slot++)
					if (o >> (3 + slot) & 1)
						check(i == 100 ? !(o >> kPercParent[slot] & 1) : !(o & 7), "interplay", i, slot);
				check((o & 0x30) != 0x30, "HAND LO and BELL take turns", n, t);
			}
		}
	}
}

// Average hits per 16 steps at noon, near the drum map's, and no output
// silent at Ratio 50 %.
static void counts() {
	const double want[2][4] = {{1.1, 0.8, 0.8, 2.9}, {4.3, 3.1, 3.0, 10.8}};
	for (int r = 0; r < 2; r++) {
		double hits[4] = {};
		int steps = 0;
		for (int lk : {5, 7, 8, 12, 16})
			for (int ls : {7, 8, 12, 16})
				for (int lh : {7, 12, 16}) {
					Settings s = euclid(lk, ls, lh, 90, 60, 130, r ? 255 : 128);
					Engine e;
					int own[4] = {};
					for (int t = 0; t < 336; t++, steps++) {
						uint8_t o = e.tick(s, 6).triggers;
						for (int slot = 0; slot < 4; slot++)
							own[slot] += o >> (3 + slot) & 1;
					}
					for (int slot = 0; slot < 4; slot++) {
						check(own[slot] > 0, "no silent output", lk * 100 + ls, slot);
						hits[slot] += own[slot];
					}
				}
		std::printf("euclidean hits/16, Ratio %s:", r ? "100%" : "50%");
		for (int slot = 0; slot < 4; slot++) {
			double got = hits[slot] * 16 / steps;
			std::printf(" %.2f", got);
			check(got > want[r][slot] * 0.8 && got < want[r][slot] * 1.2, "hit count", r, slot);
		}
		std::printf("\n");
	}
}

// A percussion loop repeats with its parent's, and its density knob at 0
// silences it.
static void loops() {
	Settings s = euclid(7, 12, 5, 100, 80, 120, 200);
	const int period[4] = {24, 21, 21, 20};
	Engine e;
	uint8_t o[240];
	for (int t = 0; t < 240; t++)
		o[t] = e.tick(s, 6).triggers;
	for (int slot = 0; slot < 4; slot++)
		for (int t = period[slot]; t < 240; t++)
			check(((o[t] ^ o[t - period[slot]]) >> (3 + slot) & 1) == 0, "period", slot, t);
	Tuning tu;
	tu.densityScale[kBell] = 0;
	Engine q;
	q.setTuning(tu);
	for (int t = 0; t < 240; t++)
		check(!(q.tick(s, 6).triggers >> (3 + kBell) & 1), "density 0", t);
}

// JITTER moves hits, keeps their number, and differs from bar to bar.
static void jitter() {
	Settings s = euclid(16, 16, 16, 90, 60, 110, 200), still = s;
	s.jitter = kJitterMax;
	Engine a, b;
	int na = 0, nb = 0, moved = 0, changed = 0;
	uint8_t last[16] = {};
	for (int bar = 0; bar < 50; bar++)
		for (int k = 0; k < 16; k++) {
			uint8_t x = a.tick(s, 6).triggers >> 3, y = b.tick(still, 6).triggers >> 3;
			for (int slot = 0; slot < 4; slot++) {
				na += x >> slot & 1;
				nb += y >> slot & 1;
			}
			moved += x != y;
			changed += bar && x != last[k];
			last[k] = x;
		}
	check(na == nb, "jitter keeps the count", na, nb);
	check(moved > 100, "jitter moves hits", moved);
	check(changed > 100, "jitter changes every bar", changed);
}

// preview() = playback for the rest of the bar and for what has played,
// through lengths changing live.
static void preview() {
	std::mt19937 rng(3);
	for (int n = 0; n < 400; n++) {
		Engine e;
		e.seed(1 + n, 77 + n);
		Settings s = randomEuclid(rng);
		for (int t = 0; t < int(rng() % 300); t++)
			e.tick(t % 90 == 89 ? s = randomEuclid(rng) : s, 1);
		while (e.step() != 0)
			e.tick(s, 1);
		do
			e.tick(s, 1);
		while (e.lastStep() != 0);
		int stop = rng() % 31;
		while (e.lastStep() < stop)
			e.tick(s, 1);
		Preview p;
		e.preview(s, p);
		Engine f = e;
		for (int k = 0; k <= stop; k++)
			check(p.triggers[k] == e.played().triggers[k] && p.accents[k] == e.played().accents[k], "preview back", n, k);
		while (f.lastStep() < 31) {
			StepOutput o = f.tick(s, 1);
			if (o.evaluated)
				check(p.triggers[f.lastStep()] == o.triggers && p.accents[f.lastStep()] == o.accents, "preview forward", n,
				      f.lastStep());
		}
	}
}

int main() {
	ratio();
	interplay();
	counts();
	loops();
	jitter();
	preview();
	std::printf(failures ? "test_euclidean_perc: %d failures\n" : "test_euclidean_perc: all passed\n", failures);
	return failures != 0;
}
