// Descartes percussion layer vs the reference model (tools/descartes/engine.py):
// golden vectors from golden.py must match tick for tick, and the structural
// rules hold (no percussion at Ratio 0, on odd steps, or in Euclidean mode).
#include "descartes/DescartesEngine.hpp"
#include "golden_vectors.hpp"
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
static const uint8_t kPercBits = 0x38;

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
	// Ratio max: the floor whatever the fill.
	for (int f = 0; f < 256; f++)
		check(effectiveFill(f, 77, 255) == 77, "effectiveFill(f, 77, 255) == 77", f);
}

int main() {
	goldenCases();
	ratioMidBar();
	ratioZeroNoPercussion();
	oddStepsNoPercussion();
	euclideanNoPercussion();
	amountEndpoints();
	if (failures) {
		std::printf("test_percussion: %d failures\n", failures);
		return 1;
	}
	std::printf("test_percussion: all passed\n");
	return 0;
}
