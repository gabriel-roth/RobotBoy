// Descartes engine vs a transcription of the Grids firmware (firmware_ref.hpp):
// at Ratio = 0 the K/S/H triggers and accents must match step for step, in
// drum-map and Euclidean modes, at 4, 8 and 24 PPQN, at any Chaos.
#include "descartes/DescartesEngine.hpp"
#include "firmware_ref.hpp"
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

static const uint16_t kSeed = 0x21;
static const uint8_t kTicks[3] = {6, 3, 1};

// Write Settings into the oracle's settings (the active union member only).
static void applySettings(firmware_ref::PatternGenerator& fw, const Settings& s) {
	firmware_ref::PatternGeneratorSettings* fs = fw.mutable_settings();
	if (s.euclidean) {
		fs->options.euclidean_length[0] = s.x;
		fs->options.euclidean_length[1] = s.y;
		fs->options.euclidean_length[2] = s.chaos;
	} else {
		fs->options.drums.x = s.x;
		fs->options.drums.y = s.y;
		fs->options.drums.randomness = s.chaos;
	}
	for (int i = 0; i < 3; i++)
		fs->density[i] = s.fill[i];
	fw.set_output_mode(s.euclidean ? firmware_ref::OUTPUT_MODE_EUCLIDEAN : firmware_ref::OUTPUT_MODE_DRUMS);
}

// One tick on both; returns false on the first mismatch.
static bool tickBoth(Engine& e, firmware_ref::PatternGenerator& fw, const Settings& s, uint8_t numTicks,
                     StepOutput* outE = nullptr) {
	applySettings(fw, s);
	bool fwEvaluated = fw.pulse() == 0;
	fw.TickClock(numTicks);
	StepOutput o = e.tick(s, numTicks);
	if (outE)
		*outE = o;
	uint8_t fwTrig = fwEvaluated ? (fw.state() & 0x07) : 0;
	uint8_t fwAcc = fwEvaluated ? ((fw.state() >> 3) & 0x07) : 0;
	return o.evaluated == fwEvaluated && o.triggers == fwTrig && o.accents == fwAcc && e.step() == fw.step();
}

static Settings randomSettings(std::mt19937& rng, bool euclidean) {
	std::uniform_int_distribution<int> byte(0, 255);
	Settings s;
	s.x = byte(rng);
	s.y = byte(rng);
	s.chaos = byte(rng);
	for (int i = 0; i < 3; i++)
		s.fill[i] = byte(rng);
	s.ratio = 0;
	s.euclidean = euclidean;
	return s;
}

static void freshPair(Engine& e, firmware_ref::PatternGenerator& fw) {
	e.seed(kSeed, 0x5A5A);
	e.reset();
	fw.Seed(kSeed);
	fw.Reset();
}

// 2,000 random settings x 3 resolutions x 96 ticks, settings fixed per run.
static void parityFixed(bool euclidean, const char* name) {
	std::mt19937 rng(euclidean ? 4242 : 1234);
	int runs = 0, evaluated = 0, hits = 0;
	for (int n = 0; n < 2000; n++) {
		Settings s = randomSettings(rng, euclidean);
		for (int r = 0; r < 3; r++) {
			Engine e;
			firmware_ref::PatternGenerator fw;
			freshPair(e, fw);
			for (int t = 0; t < 96; t++) {
				StepOutput o;
				bool ok = tickBoth(e, fw, s, kTicks[r], &o);
				check(ok, name, n, t);
				if (!ok)
					break;
				evaluated += o.evaluated;
				hits += o.triggers != 0;
			}
			runs++;
		}
	}
	// Guard against a vacuous pass (both silent).
	check(hits > runs, "parity produced hits", hits, runs);
	check(evaluated > runs * 16, "parity evaluated steps", evaluated, runs);
	std::printf("%s: %d runs, %d evaluated steps, %d with hits\n", name, runs, evaluated, hits);
}

static void parityDrums() { parityFixed(false, "parity_drums"); }
static void parityEuclidean() { parityFixed(true, "parity_euclidean"); }

// Settings (mode included) re-randomized every 5 ticks.
static void paritySettingsChangeMidBar() {
	std::mt19937 rng(777);
	std::uniform_int_distribution<int> coin(0, 1);
	for (int n = 0; n < 2000; n++) {
		for (int r = 0; r < 3; r++) {
			Engine e;
			firmware_ref::PatternGenerator fw;
			freshPair(e, fw);
			Settings s = randomSettings(rng, coin(rng));
			for (int t = 0; t < 96; t++) {
				if (t % 5 == 0)
					s = randomSettings(rng, coin(rng));
				bool ok = tickBoth(e, fw, s, kTicks[r]);
				check(ok, "parity_settings_change_mid_bar", n, t);
				if (!ok)
					break;
			}
		}
	}
}

// Long drum-map run, then Euclidean: the Euclidean step counters keep
// counting (and wrap as uint8_t) while drum mode never reduces them.
static void parityModeSwitchAfterLongRun() {
	std::mt19937 rng(99);
	for (int n = 0; n < 50; n++) {
		Engine e;
		firmware_ref::PatternGenerator fw;
		freshPair(e, fw);
		Settings drums = randomSettings(rng, false);
		Settings euclid = randomSettings(rng, true);
		uint8_t numTicks = kTicks[n % 3];
		int total = 2000 + n * 37;
		for (int t = 0; t < total + 200; t++) {
			bool ok = tickBoth(e, fw, t < total ? drums : euclid, numTicks);
			check(ok, "parity_mode_switch_after_long_run", n, t);
			if (!ok)
				break;
		}
	}
}

// Corners of the map and the fill range: X/Y = 255 reads node pair i + 1 = 4.
// Built once with -fsanitize=address,undefined during development; here the
// oracle is the reference, plus the obvious fill rules.
static void edges() {
	const uint8_t xs[2] = {0, 255};
	const uint8_t fills[2] = {0, 255};
	const uint8_t chaoses[2] = {0, 255};
	for (bool euclidean : {false, true})
		for (uint8_t xy : xs)
			for (uint8_t f : fills)
				for (uint8_t c : chaoses)
					for (int r = 0; r < 3; r++) {
						Settings s;
						s.x = s.y = xy;
						s.chaos = c;
						s.fill[0] = s.fill[1] = s.fill[2] = f;
						s.euclidean = euclidean;
						Engine e;
						firmware_ref::PatternGenerator fw;
						freshPair(e, fw);
						int hits = 0;
						for (int t = 0; t < 192; t++) {
							StepOutput o;
							check(tickBoth(e, fw, s, kTicks[r], &o), "edges parity", xy, t);
							check(o.triggers >> 3 == 0, "edges no percussion", xy, t);
							check(e.step() < 32, "edges step range", xy, t);
							hits += o.triggers != 0;
						}
						// Fill 0: threshold 255, nothing fires in drum mode; one-hit
						// Euclidean patterns at density 0 are all-zero too.
						if (f == 0)
							check(hits == 0, "edges fill 0 silent", xy, r);
						else
							check(hits > 0, "edges fill 255 fires", xy, r);
					}
}

// Review Focus 5: Ratio exactly 0 is Grids even with Chaos up.
static void ratioZeroWithChaos() {
	std::mt19937 rng(5);
	for (int n = 0; n < 500; n++) {
		Settings s = randomSettings(rng, false);
		s.chaos = 255;
		s.ratio = 0;
		for (int r = 0; r < 3; r++) {
			Engine e;
			firmware_ref::PatternGenerator fw;
			freshPair(e, fw);
			for (int t = 0; t < 384; t++) {
				bool ok = tickBoth(e, fw, s, kTicks[r]);
				check(ok, "ratio_zero_with_chaos", n, t);
				if (!ok)
					break;
			}
		}
	}
}

static void ticksPerClockTable() {
	check(ticksPerClock(0) == 6, "ticksPerClock 4 PPQN");
	check(ticksPerClock(1) == 3, "ticksPerClock 8 PPQN");
	check(ticksPerClock(2) == 1, "ticksPerClock 24 PPQN");
}

int main() {
	parityDrums();
	parityEuclidean();
	paritySettingsChangeMidBar();
	parityModeSwitchAfterLongRun();
	edges();
	ratioZeroWithChaos();
	ticksPerClockTable();
	if (failures) {
		std::printf("test_grids_parity: %d failures\n", failures);
		return 1;
	}
	std::printf("test_grids_parity: all passed\n");
	return 0;
}
