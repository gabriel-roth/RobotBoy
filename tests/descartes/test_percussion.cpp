// Descartes percussion layer vs the reference model (tools/descartes/engine.py):
// golden vectors from golden.py must match tick for tick, and the structural
// rules hold (no percussion at Ratio 0 or on odd steps; Euclidean mode has its own test).
#include "descartes/DescartesEngine.hpp"
#include "golden_vectors.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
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

static const uint8_t kTicks[3] = {6, 3, 1};
static const uint8_t kPercBits = 0x78;

static Settings caseSettings(const golden::Case& c) {
	Settings s;
	s.x = c.x;
	s.y = c.y;
	s.chaos = c.chaos;
	for (int i = 0; i < 3; i++)
		s.fill[i] = c.fill[i];
	s.ratio = c.ratio;
	s.interplay = c.interplay;
	s.jitter = c.jitter;
	s.euclidean = false;
	return s;
}

// Runs one golden case; returns false on the first mismatch.
static bool runCase(int n) {
	const golden::Case& c = golden::kCases[n];
	Engine e;
	e.seed(c.kshSeed, c.percSeed);
	e.reset();
	Settings s = caseSettings(c);
	for (int t = 0; t < c.nTicks; t++) {
		if (t >= c.changeTick)
			s.ratio = c.ratio2;
		StepOutput o = e.tick(s, c.ticksPerClock);
		if (o.evaluated != (c.evaluated[t] != 0) || o.triggers != c.triggers[t] || o.accents != c.accents[t]) {
			std::printf("  case %d tick %d: got ev %d trig 0x%02X acc 0x%02X, want ev %d trig 0x%02X acc 0x%02X\n", n, t,
			            o.evaluated, o.triggers, o.accents, c.evaluated[t], c.triggers[t], c.accents[t]);
			return false;
		}
	}
	return true;
}

static void goldenCases() {
	int percHits = 0;
	for (int n = 0; n < golden::kNumCases; n++) {
		check(runCase(n), "golden_cases", n);
		const golden::Case& c = golden::kCases[n];
		for (int t = 0; t < c.nTicks; t++)
			percHits += (c.triggers[t] & kPercBits) != 0;
	}
	check(golden::kNumCases >= 340, "golden_cases count", golden::kNumCases);
	check(percHits > 0, "golden_cases have percussion");
	std::printf("golden_cases: %d cases, %d steps with percussion\n", golden::kNumCases, percHits);
}

static void ratioMidBar() {
	int cases = 0;
	for (int n = 0; n < golden::kNumCases; n++) {
		const golden::Case& c = golden::kCases[n];
		if (!c.midBar)
			continue;
		cases++;
		check(c.changeTick == 7 && c.ratio != c.ratio2, "ratio_mid_bar setup", n);
		check(runCase(n), "ratio_mid_bar", n);
		// Ratio 0 before the change: no percussion until then.
		if (c.ratio == 0)
			for (int t = 0; t < c.changeTick; t++)
				check(!(c.triggers[t] & kPercBits), "ratio_mid_bar ratio 0 part", n, t);
	}
	check(cases >= 4, "ratio_mid_bar count", cases);
}

static Settings randomSettings(std::mt19937& rng) {
	std::uniform_int_distribution<int> byte(0, 255);
	Settings s;
	s.x = byte(rng);
	s.y = byte(rng);
	s.chaos = byte(rng);
	for (int i = 0; i < 3; i++)
		s.fill[i] = byte(rng);
	s.ratio = byte(rng);
	return s;
}

static void ratioZeroNoPercussion() {
	std::mt19937 rng(77);
	std::uniform_int_distribution<int> seed(1, 0xFFFF);
	for (int n = 0; n < 500; n++) {
		Settings s = randomSettings(rng);
		s.ratio = 0;
		uint8_t tpc = kTicks[n % 3];
		Engine e;
		e.seed(seed(rng), seed(rng));
		e.reset();
		for (int t = 0; t < 96 * 6 / tpc; t++) {
			StepOutput o = e.tick(s, tpc);
			check(!(o.triggers & kPercBits), "ratio_zero_no_percussion", n, t);
		}
	}
}

static void oddStepsNoPercussion() {
	std::mt19937 rng(78);
	int evenHits = 0;
	for (int n = 0; n < 300; n++) {
		Settings s = randomSettings(rng);
		s.ratio = 255;
		Engine e;
		e.reset();
		for (int t = 0; t < 192; t++) {
			uint8_t step = e.step();
			StepOutput o = e.tick(s, 3);
			if (step & 1)
				check(!(o.triggers & kPercBits), "odd_steps_no_percussion", n, t);
			else
				evenHits += (o.triggers & kPercBits) != 0;
		}
	}
	check(evenHits > 0, "odd_steps_no_percussion: even steps have percussion");
}

static void amountEndpoints() {
	check(percAmount(0) == 0, "percAmount(0) == 0");
	check(percAmount(255) == 255, "percAmount(255) == 255");
	check(percAmount(128) == 64, "percAmount(128) == 64");
	for (int f = 0; f < 256; f++)
		for (int floor = 0; floor < 256; floor += 17)
			check(effectiveFill(f, floor, 0) == f, "effectiveFill(f, floor, 0) == f", f, floor);
	// Ratio max: fill * floor / 255, so a full part lands on the floor;
	// never above fill at any Ratio.
	for (int f = 0; f < 256; f++)
		check(effectiveFill(f, 77, 255) == f * 77 / 255, "effectiveFill(f, 77, 255) == f * 77 / 255", f);
	check(effectiveFill(255, 77, 255) == 77 && effectiveFill(255, 64, 255) == 64, "full part lands on the floor");
	for (int f = 0; f < 256; f += 3)
		for (int r = 0; r < 256; r += 5)
			for (int floor = 0; floor < 256; floor += 17)
				check(effectiveFill(f, floor, r) <= f, "effectiveFill <= fill", f, r);
}


// Runs case n with tuning t; returns how many ticks differ from the golden
// triggers.
static int caseDiffs(int n, const Tuning& t) {
	const golden::Case& c = golden::kCases[n];
	Engine e;
	e.setTuning(t);
	e.seed(c.kshSeed, c.percSeed);
	e.reset();
	Settings s = caseSettings(c);
	int diffs = 0;
	for (int t2 = 0; t2 < c.nTicks; t2++) {
		if (t2 >= c.changeTick)
			s.ratio = c.ratio2;
		StepOutput o = e.tick(s, c.ticksPerClock);
		diffs += o.triggers != c.triggers[t2];
	}
	return diffs;
}

static int totalDiffs(const Tuning& t) {
	int d = 0;
	for (int n = 0; n < golden::kNumCases; n++)
		d += caseDiffs(n, t);
	return d;
}

// A pair penalty moved well away from its default
static void flipPair(Tuning& t, int i, int j) {
	t.setPair(i, j, t.pair[i][j] > 100 ? 0 : 200);
}

// Each Tuning value moved off its default changes the output; the defaults
// (and a reset to them) reproduce the golden vectors.
static void tuning() {
	const Tuning def;
	check(totalDiffs(def) == 0, "tuning: explicit defaults match golden");

	struct Edit { const char* name; void (*apply)(Tuning&); };
	const Edit edits[] = {
		{"pair hi-lo", [](Tuning& t) { flipPair(t, 0, 1); }},
		{"pair hi-bell", [](Tuning& t) { flipPair(t, 0, 2); }},
		{"pair hi-shaker", [](Tuning& t) { flipPair(t, 0, 3); }},
		{"pair lo-bell", [](Tuning& t) { flipPair(t, 1, 2); }},
		{"pair lo-shaker", [](Tuning& t) { flipPair(t, 1, 3); }},
		{"pair bell-shaker", [](Tuning& t) { flipPair(t, 2, 3); }},
		{"shaker vs snare", [](Tuning& t) { t.ksh[3][1] = 0; }},
		{"shaker vs hat", [](Tuning& t) { t.ksh[3][2] = 120; }},
		{"density hi", [](Tuning& t) { t.densityScale[0] = 50; }},
		{"density lo", [](Tuning& t) { t.densityScale[1] = 200; }},
		{"density bell", [](Tuning& t) { t.densityScale[2] = 0; }},
		{"density shaker", [](Tuning& t) { t.densityScale[3] = 150; }},
		{"floor k", [](Tuning& t) { t.sparseFloor[0] = 200; }},
		{"floor s", [](Tuning& t) { t.sparseFloor[1] = 200; }},
		{"floor h", [](Tuning& t) { t.sparseFloor[2] = 200; }},
		// Percussion vs K/S/H beyond SHAKER's two (all 0 by default)
		{"hi vs k", [](Tuning& t) { t.ksh[0][0] = 60; }},
		{"lo vs s", [](Tuning& t) { t.ksh[1][1] = 60; }},
		{"bell vs h", [](Tuning& t) { t.ksh[2][2] = 60; }},
		{"shaker vs k", [](Tuning& t) { t.ksh[3][0] = 60; }},
		// INTERPLAY's strict targets (golden cases above 100 only)
		{"strict ks", [](Tuning& t) { t.strictKs = 200; }},
		{"strict h", [](Tuning& t) { t.strictH = 200; }},
		{"strict pair", [](Tuning& t) { t.strictPair = 200; }},
	};
	int i = 0;
	for (const Edit& ed : edits) {
		Tuning t;
		ed.apply(t);
		int d = totalDiffs(t);
		check(d > 0, ed.name, i++);
		std::printf("tuning: %-16s changes %d ticks\n", ed.name, d);
	}

	// One engine, tuned then reset mid-run: after the reset it plays the
	// golden output again (from a bar start, so the jitter draws match).
	for (int n = 0; n < golden::kNumCases; n++) {
		const golden::Case& c = golden::kCases[n];
		if (c.midBar || c.ticksPerClock != 6)
			continue;
		Engine e;
		Tuning t;
		t.setPair(0, 1, 0);
		t.densityScale[3] = 200;
		t.ksh[0][0] = 80;
		e.setTuning(t);
		e.seed(c.kshSeed, c.percSeed);
		e.reset();
		Settings s = caseSettings(c);
		for (int k = 0; k < 16; k++)
			e.tick(s, 6);           // one tuned bar: draws advance the same way
		e.setTuning(Tuning());
		// The golden run's second bar starts at tick 16 with the same RNG state
		for (int k = 16; k < c.nTicks; k++) {
			StepOutput o = e.tick(s, 6);
			check(o.triggers == c.triggers[k] && o.accents == c.accents[k], "tuning: reset restores", n, k);
		}
	}

	// Formula identities at the defaults
	for (int a = 0; a < 256; a++)
		check(scaledAmount(a, 100) == a, "scaledAmount(a, 100) == a", a);
	check(scaledAmount(200, 200) == 400, "scaledAmount past 255");
	check(scaledAmount(255, 200) == 510, "scaledAmount reaches 510");
	check(percAmount(0) == 0 && percAmount(127) == 63 && percAmount(128) == 64 && percAmount(255) == 255,
	      "percAmount ends and noon");
	for (int r = 1; r < 256; r++)
		check(percAmount(r) >= percAmount(r - 1) && percAmount(r) - percAmount(r - 1) <= 2, "percAmount even", r);
}

// The module's density knobs: 0, noon and full CW hit 0, the default, 200
static void densityKnob() {
	for (int def : {70, 100, 130}) {
		check(densityScaleFromKnob(0.f, def) == 0, "density knob 0", def);
		check(densityScaleFromKnob(0.5f, def) == def, "density knob noon", def);
		check(densityScaleFromKnob(1.f, def) == 200, "density knob full", def);
		int prev = -1;
		for (int k = 0; k <= 1000; k++) {
			int v = densityScaleFromKnob(k / 1000.f, def);
			check(v >= prev, "density knob monotone", def, k);
			prev = v;
		}
	}
	const Tuning t;
	check(t.densityScale[0] == 100 && t.densityScale[1] == 100 && t.densityScale[2] == 70 && t.densityScale[3] == 130,
	      "default density scales");

}

// INTERPLAY blends every penalty: 0 at I = 0, the fitted value at 100, the
// strict target at 200 (or the fitted value if higher), linear in between
static void interplay() {
	for (int p = 0; p < 256; p += 15)
		for (int st = 0; st < 256; st += 17) {
			check(interplayPenalty(p, st, 100) == p, "interplay 100 identity", p, st);
			check(interplayPenalty(p, st, 0) == 0, "interplay 0", p, st);
			check(interplayPenalty(p, st, 200) == std::max(p, st), "interplay 200 = strict, never looser", p, st);
			check(interplayPenalty(p, st, 50) == p * 50 / 100, "interplay 50 truncates", p, st);
			int mid = interplayPenalty(p, st, 150);
			check(mid >= p && mid <= std::max(p, st), "interplay 150 between", p, st);
		}
	check(interplayPenalty(200, 0, 150) == 200, "a lower strict leaves it");
	check(interplayPenalty(0, 200, 150) == 100, "interplay toward a higher strict");
	// Settings::interplay 100 on the defaults plays exactly as before: the
	// golden cases at 100 match with the strict targets moved anywhere
	Tuning t;
	t.strictKs = 0;
	t.strictH = 255;
	t.strictPair = 255;
	int d100 = 0, dOther = 0;
	for (int n = 0; n < golden::kNumCases; n++)
		(golden::kCases[n].interplay <= 100 ? d100 : dOther) += caseDiffs(n, t);
	check(d100 == 0, "strict targets leave INTERPLAY <= 100 alone", d100);
	check(dOther > 0, "strict targets change INTERPLAY > 100", dOther);
}

// INTERPLAY places percussion without changing the count. The tables are
// calibrated at the noon density scales over 3 x 3 patches around the 25 map
// nodes (calibrate.node_patches), so at the default Tuning, on those patches,
// each output's hits per bar at I = 0 and 200 stay within 10 % of I = 100 on
// a sparse skeleton (fills 64) at Ratio 50 %. Nothing saturates there. At
// Ratio 100 % HAND HI saturates (no threshold reaches its count at I = 100
// and 200), so there only the total is checked. Between the nodes the
// engine's threshold blending drifts further from the calibration model.
static void interplayHits(int ratio, int interplay, long hits[kNumPercOutputs]) {
	for (int i = 0; i < kNumPercOutputs; i++)
		hits[i] = 0;
	for (int node = 0; node < 25; node++)
		for (int d = 0; d < 9; d++) {
			int x = std::min(255, std::max(0, 64 * (node / 5) + 16 * (d / 3 - 1)));
			int y = std::min(255, std::max(0, 64 * (node % 5) + 16 * (d % 3 - 1)));
			Engine e;
			Settings s;
			s.x = x;
			s.y = y;
			s.chaos = 0;
			s.fill[0] = s.fill[1] = s.fill[2] = 64;
			s.ratio = ratio;
			s.interplay = interplay;
			for (int t = 0; t < 4 * 16; t++) {
				StepOutput o = e.tick(s, 6);
				for (int i = 0; i < kNumPercOutputs; i++)
					if (o.triggers & (8 << i))
						hits[i]++;
			}
		}
}

static void interplayKeepsCount() {
	const int interplays[4] = {0, 50, 100, 200};
	const double bars = 25 * 9 * 4;
	for (int ratio : {128, 255}) {
		long hits[4][kNumPercOutputs];
		long all[4] = {};
		for (int k = 0; k < 4; k++) {
			interplayHits(ratio, interplays[k], hits[k]);
			for (int i = 0; i < kNumPercOutputs; i++)
				all[k] += hits[k][i];
		}
		std::printf("interplay hits/bar (node patches, fills 64, Ratio %d), I = 0 / 50 / 100 / 200:", ratio);
		for (int k = 0; k < 4; k++) {
			std::printf("  %.2f (", all[k] / bars);
			for (int i = 0; i < kNumPercOutputs; i++)
				std::printf(i ? " %.2f" : "%.2f", hits[k][i] / bars);
			std::printf(")");
		}
		std::printf("\n");
		for (int k : {0, 1, 3}) {
			// HAND HI saturates at Ratio 255, so the total has more room there
			check(std::labs(all[k] - all[2]) * 100 <= all[2] * (ratio == 255 ? 12 : 10), "interplay keeps the total",
			      interplays[k], ratio);
			if (ratio != 128)
				continue;
			for (int i = 0; i < kNumPercOutputs; i++)
				// BELL plays less than a hit a bar here and gives up every
				// kick step on the way, so its count is coarser
				check(std::labs(hits[k][i] - hits[2][i]) * 100 <= hits[2][i] * (i == kBell ? 35 : 10),
				      "interplay keeps each output's count", interplays[k], i);
		}
	}
}

// JITTER moves the percussion only: with Chaos 0 the K/S/H bar repeats
// exactly, while the percussion changes from bar to bar
static void jitterPercussionOnly() {
	int percVaried = 0;
	for (int pos = 0; pos < 5; pos++) {
		Engine e;
		Settings s;
		s.x = 40 + 40 * pos;
		s.y = 200 - 35 * pos;
		s.chaos = 0;
		s.ratio = 180;
		s.jitter = kJitterMax;
		uint8_t first[16] = {};
		bool percDiffers = false;
		for (int bar = 0; bar < 8; bar++)
			for (int k = 0; k < 16; k++) {
				StepOutput o = e.tick(s, 6);
				if (bar == 0) {
					first[k] = o.triggers;
					continue;
				}
				check((o.triggers & 0x07) == (first[k] & 0x07), "jitter leaves K/S/H alone", pos, bar * 16 + k);
				check(o.accents == 0 || (o.accents & ~0x07) == 0, "accents K/S/H only", pos);
				if ((o.triggers & kPercBits) != (first[k] & kPercBits))
					percDiffers = true;
			}
		percVaried += percDiffers;
	}
	check(percVaried == 5, "jitter varies the percussion bar to bar", percVaried);
	// And with JITTER 0 and Chaos 0 every bar is the same
	Engine e;
	Settings s;
	s.ratio = 180;
	uint8_t first[16] = {};
	for (int bar = 0; bar < 4; bar++)
		for (int k = 0; k < 16; k++) {
			StepOutput o = e.tick(s, 6);
			if (bar == 0)
				first[k] = o.triggers;
			else
				check(o.triggers == first[k], "no jitter, no chaos: bars repeat", bar, k);
		}
}

int main() {
	goldenCases();
	ratioMidBar();
	ratioZeroNoPercussion();
	oddStepsNoPercussion();
	amountEndpoints();
	tuning();
	interplay();
	interplayKeepsCount();
	jitterPercussionOnly();
	densityKnob();
	if (failures) {
		std::printf("test_percussion: %d failures\n", failures);
		return 1;
	}
	std::printf("test_percussion: all passed\n");
	return 0;
}
