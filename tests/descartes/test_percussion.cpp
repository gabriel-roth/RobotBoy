// Descartes percussion layer vs the reference model (tools/descartes/engine.py):
// golden vectors from golden.py must match tick for tick, and the structural
// rules hold (no percussion at Ratio 0, on odd steps, or in Euclidean mode).
#include "descartes/DescartesEngine.hpp"
#include "golden_vectors.hpp"
#include "golden_vectors_ceiling255.hpp"
#include <algorithm>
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

static void euclideanNoPercussion() {
	std::mt19937 rng(79);
	for (int n = 0; n < 300; n++) {
		Settings s = randomSettings(rng);
		s.ratio = 255;
		s.euclidean = true;
		uint8_t tpc = kTicks[n % 3];
		Engine e;
		e.reset();
		for (int t = 0; t < 96 * 6 / tpc; t++) {
			StepOutput o = e.tick(s, tpc);
			check(!(o.triggers & kPercBits), "euclidean_no_percussion", n, t);
		}
	}
}

static void amountEndpoints() {
	std::mt19937 rng(80);
	std::uniform_int_distribution<int> byte(0, 255);
	for (int n = 0; n < 1000; n++) {
		const uint8_t fill[3] = {uint8_t(byte(rng)), uint8_t(byte(rng)), uint8_t(byte(rng))};
		check(percAmount(0, fill) == 0, "percAmount(0, any) == 0", n);
	}
	const uint8_t empty[3] = {0, 0, 0}, full[3] = {255, 255, 255};
	check(percAmount(255, empty) == 255, "percAmount(255, 0) == 255");
	check(percAmount(255, full) == 255, "percAmount(255, 255) == 255");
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

// Each Tuning value moved off its default changes the output; the defaults
// (and a reset to them) reproduce the golden vectors.
static void tuning() {
	const Tuning def;
	check(totalDiffs(def) == 0, "tuning: explicit defaults match golden");

	struct Edit { const char* name; void (*apply)(Tuning&); };
	const Edit edits[] = {
		{"pair hi>lo", [](Tuning& t) { t.pair[0][1] = 0; }},
		{"pair hi>bell", [](Tuning& t) { t.pair[0][2] = 200; }},
		{"pair hi>shaker", [](Tuning& t) { t.pair[0][3] = 200; }},
		{"pair lo>bell", [](Tuning& t) { t.pair[1][2] = 200; }},
		{"pair lo>shaker", [](Tuning& t) { t.pair[1][3] = 200; }},
		{"pair bell>shaker", [](Tuning& t) { t.pair[2][3] = 200; }},
		{"shaker vs snare", [](Tuning& t) { t.ksh[3][1] = 0; }},
		{"shaker vs hat", [](Tuning& t) { t.ksh[3][2] = 0; }},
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
		{"jitter 0", [](Tuning& t) { t.jitterScale = 0; }},
		{"jitter 200", [](Tuning& t) { t.jitterScale = 200; }},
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
		t.pair[0][1] = 0;
		t.densityScale[3] = 200;
		t.ksh[0][0] = 80;
		t.jitterScale = 0;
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
	std::mt19937 rng(81);
	std::uniform_int_distribution<int> byte(0, 255);
	for (int n = 0; n < 20000; n++) {
		const uint8_t fill[3] = {uint8_t(byte(rng)), uint8_t(byte(rng)), uint8_t(byte(rng))};
		uint8_t r = byte(rng);
		int mean = (fill[0] + fill[1] + fill[2]) / 3;
		int room = (65025 - mean * (255 - r)) * 255 / 65025;
		check(percAmount(r, fill) == r * room * room / 65025, "percAmount exact", n);
	}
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
	check(t.jitterScale == 133, "default jitter scale");
}

// INTERPLAY scales every pair penalty, clamps at 255, leaves the rest alone
static void interplay() {
	Tuning t;
	t.pair[0][1] = 200;
	t.ksh[3][1] = 90;
	t.densityScale[2] = 150;
	Tuning same = withInterplay(t, 100);
	for (int j = 0; j < 4; j++)
		for (int s = 0; s < 4; s++)
			check(same.pair[j][s] == t.pair[j][s], "interplay 100 identity", j, s);
	Tuning zero = withInterplay(t, 0);
	for (int j = 0; j < 4; j++)
		for (int s = 0; s < 4; s++)
			check(zero.pair[j][s] == 0, "interplay 0", j, s);
	Tuning dbl = withInterplay(t, 200);
	check(dbl.pair[0][1] == 255, "interplay clamps 200 * 2", dbl.pair[0][1]);
	check(dbl.pair[0][2] == 106, "interplay 53 * 2", dbl.pair[0][2]);
	check(dbl.pair[2][3] == 14, "interplay 7 * 2", dbl.pair[2][3]);
	Tuning half = withInterplay(t, 50);
	check(half.pair[2][3] == 3, "interplay 7 / 2 truncates", half.pair[2][3]);
	check(half.pair[1][2] == 3, "interplay 6 / 2", half.pair[1][2]);
	for (const Tuning* u : {&zero, &dbl, &half}) {
		check(u->ksh[3][1] == 90 && u->ksh[3][2] == 48, "interplay leaves K/S/H penalties");
		check(u->densityScale[2] == 150 && u->jitterScale == 133, "interplay leaves the rest");
	}
	// Interplay 100 on the defaults plays the golden vectors
	check(totalDiffs(withInterplay(Tuning(), 100)) == 0, "interplay 100 matches golden");
	check(totalDiffs(withInterplay(Tuning(), 0)) > 0, "interplay 0 changes output");
}

// The amount axis now reaches 510. Where no output's scaled amount passed 255
// the old (clamped) vectors still hold: K/S/H, accents, HAND HI, HAND LO and
// BELL (scales 100, 100, 70) always; SHAKER (130 %) only in cases whose
// amount stayed at or below 255 * 100 / 130.
static void ceiling255() {
	check(golden255::kNumCases == golden::kNumCases, "ceiling255 case count");
	const Tuning def;
	int same = 0, shakerCases = 0, shakerChanged = 0;
	for (int n = 0; n < golden::kNumCases; n++) {
		const golden::Case& c = golden::kCases[n];
		const golden255::Case& o = golden255::kCases[n];
		check(c.x == o.x && c.y == o.y && c.ratio == o.ratio && c.nTicks == o.nTicks, "ceiling255 same settings", n);
		int maxScaled = 0;
		for (uint8_t r : {c.ratio, c.ratio2}) {
			int a = percAmount(r, c.fill);
			for (int slot = 0; slot < kNumPercOutputs; slot++)
				maxScaled = std::max(maxScaled, scaledAmount(a, def.densityScale[slot]));
		}
		bool shakerSafe = maxScaled <= 255;
		shakerCases += shakerSafe;
		bool changed = false;
		for (int t = 0; t < c.nTicks; t++) {
			uint8_t mask = shakerSafe ? 0x7F : 0x3F;
			check((c.triggers[t] & mask) == (o.triggers[t] & mask), "ceiling255 triggers", n, t);
			check(c.accents[t] == o.accents[t] && c.evaluated[t] == o.evaluated[t], "ceiling255 accents", n, t);
			changed |= (c.triggers[t] ^ o.triggers[t]) != 0;
		}
		same += !changed;
		shakerChanged += changed;
	}
	check(shakerCases > 100, "ceiling255: enough cases under the old ceiling", shakerCases);
	std::printf("ceiling255: %d cases under 255 (all outputs identical), %d identical overall, %d with SHAKER changed\n",
	            shakerCases, same, shakerChanged);
}

int main() {
	goldenCases();
	ratioMidBar();
	ratioZeroNoPercussion();
	oddStepsNoPercussion();
	euclideanNoPercussion();
	amountEndpoints();
	tuning();
	interplay();
	densityKnob();
	ceiling255();
	if (failures) {
		std::printf("test_percussion: %d failures\n", failures);
		return 1;
	}
	std::printf("test_percussion: all passed\n");
	return 0;
}
