// Mockingbird analysis: clock grid, swing, expansion of long steps, loop trimming
#include "shapes/StepAnalysis.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace shapes;

static bool near(double a, double b, double eps) {
	return std::fabs(a - b) <= eps;
}

static EventLog logBuf;
static Analysis an;

static EventLog& fresh() {
	logBuf = EventLog{};
	return logBuf;
}

static void push(EventLog& log, double t, float v) {
	log.times[log.count] = t;
	log.values[log.count] = v;
	log.count++;
}

// Builds a change log from per-step values on a straight grid: one event per value change
static double fromSteps(EventLog& log, const std::vector<float>& steps, double T, double t0 = 0) {
	for (size_t j = 0; j < steps.size(); j++)
		if (j == 0 || steps[j] != steps[j - 1])
			push(log, t0 + j * T, steps[j]);
	return t0 + steps.size() * T;
}

static void checkFinite(const StepSequence& s) {
	assert(std::isfinite(s.tempoBpm) && std::isfinite(s.swing));
	for (int i = 0; i < s.count; i++)
		assert(std::isfinite(s.values[i]) && std::isfinite(s.durations[i]) && s.durations[i] >= 0);
}

static void straightGrid() {
	EventLog& log = fresh();
	std::mt19937 rng(1);
	std::uniform_real_distribution<double> jit(-0.0003, 0.0003);
	for (int j = 0; j < 64; j++)
		push(log, 0.2 + j * 0.125 + jit(rng), 0.01f * j);
	double end = log.times[63] + 0.125;
	GridFit g = fitGrid(log, end);
	assert(g.found);
	assert(near(g.stepSeconds, 0.125, 0.001));
	assert(g.swing == 0.5);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(near(an.trimmed.tempoBpm, 120, 0.5));
	assert(an.untrimmed.count == 64 && an.trimmed.count == 64 && an.loopLength == 0);
	assert(an.trimmed.setCount == 64);
	checkFinite(an.trimmed);
}

// A new recording starts with every trigger on and no dots row, even in a
// reused Analysis
static void newTakeClearsTrigFlags() {
	for (StepSequence* q : {&an.trimmed, &an.untrimmed, &an.raw}) {
		q->trigOff[0] = q->trigOff[3] = true;
		q->trigRow = true;
	}
	EventLog& log = fresh();
	for (int j = 0; j < 16; j++)
		push(log, 0.2 + j * 0.125, 0.1f * j);
	analyze(log, log.times[15] + 0.125, an);
	assert(an.status == AnalysisStatus::Ok);
	for (StepSequence* q : {&an.trimmed, &an.untrimmed, &an.raw}) {
		assert(!q->trigRow);
		for (int i = 0; i < kMaxSteps; i++)
			assert(!q->trigOff[i]);
	}
}

static void repeatedValuesExpand() {
	// Steps 3, 6, 7, 11, 14 repeat the previous value: 11 changes per cycle
	float p[16] = {0, 1, 2, 2, 3, 4, 4, 4, 5, 6, 7, 7, 8, 9, 9, 10};
	int events = 0;
	for (int j = 0; j < 16; j++)
		events += (j == 0 || p[j] != p[j - 1]);
	assert(events == 11);
	std::vector<float> steps;
	for (int c = 0; c < 3; c++)
		for (int j = 0; j < 16; j++)
			steps.push_back(p[j] * 0.25f);
	EventLog& log = fresh();
	double end = fromSteps(log, steps, 0.125);
	assert(log.count == 33);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(near(an.grid.stepSeconds, 0.125, 0.001));
	assert(an.untrimmed.count == 48);
	assert(an.loopLength == 16 && an.trimmed.count == 16);
	for (int j = 0; j < 16; j++) {
		assert(an.trimmed.values[j] == p[j] * 0.25f);
		assert(near(an.trimmed.durations[j], 0.125, 0.001));
	}
	assert(an.raw.count == 33);
	assert(!an.truncated);
}

// Pairs of 0.25 s, off-beat at 0.62 of the pair
static double swungLog(EventLog& log, bool startOffBeat) {
	double P = 0.25, s = 0.62;
	int v = 0;
	for (int m = 0; m < 16; m++) {
		if (!(m == 0 && startOffBeat))
			push(log, 0.1 + m * P, 0.03f * v++);
		push(log, 0.1 + m * P + s * P, 0.03f * v++);
	}
	return 0.1 + 16 * P;
}

static void swingDetected() {
	EventLog& log = fresh();
	double end = swungLog(log, false);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(near(an.grid.swing, 0.62, 0.01));
	assert(near(an.trimmed.swing, 0.62, 0.01));
	assert(near(an.grid.stepSeconds, 0.125, 0.001));
	assert(an.untrimmed.count == 32);
	for (int i = 0; i < 32; i++)
		assert(near(an.untrimmed.durations[i], i % 2 == 0 ? 0.155 : 0.095, 0.002));
}

static void swingStartsOffBeat() {
	EventLog& log = fresh();
	double end = swungLog(log, true);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(near(an.grid.swing, 0.62, 0.01));
	assert(an.untrimmed.count == 31);
	// Step 1 is an off-beat, so the short step comes first
	for (int i = 0; i < 31; i++)
		assert(near(an.untrimmed.durations[i], i % 2 == 0 ? 0.095 : 0.155, 0.002));
}

static void onBeatOnlyIsStraight() {
	// Changes only every 2nd step: the 2-step gap is the step
	{
		EventLog& log = fresh();
		for (int i = 0; i < 32; i++)
			push(log, i * 0.25, 0.01f * i);
		analyze(log, 32 * 0.25, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(an.grid.swing == 0.5);
		assert(near(an.grid.stepSeconds, 0.25, 0.001));
		assert(an.untrimmed.count == 32);
	}
	// One 1-step gap that shifts the phase: the 1-step grid
	{
		EventLog& log = fresh();
		double t = 0;
		int steps = 0;
		for (int i = 0; i < 32; i++) {
			push(log, t, 0.01f * i);
			int gap = i == 10 ? 1 : 2;
			t += gap * 0.125;
			steps += gap;
		}
		analyze(log, t, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(an.grid.swing == 0.5);
		assert(near(an.grid.stepSeconds, 0.125, 0.001));
		assert(an.untrimmed.count == steps);
	}
	// A single 1-step gap that keeps the phase (1 then 3) also forces the shorter step
	{
		EventLog& log = fresh();
		double t = 0;
		int steps = 0;
		for (int i = 0; i < 32; i++) {
			push(log, t, 0.01f * i);
			int gap = i == 10 ? 1 : i == 11 ? 3 : 2;
			t += gap * 0.125;
			steps += gap;
		}
		analyze(log, t, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(near(an.grid.stepSeconds, 0.125, 0.001));
		assert(an.untrimmed.count == steps);
	}
}

static void driftAbsorbed() {
	// Step length moves from 120 to 121 BPM (16ths) over 64 steps; every 5th step repeats
	EventLog& log = fresh();
	std::vector<float> expect;
	double t = 0, T0 = 60.0 / 120 / 4, T1 = 60.0 / 121 / 4;
	float v = 0;
	for (int j = 0; j < 64; j++) {
		if (j % 5 != 2) {
			v = 0.01f * j;
			push(log, t, v);
		}
		expect.push_back(v);
		t += T0 + (T1 - T0) * j / 63.0;
	}
	analyze(log, t, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.untrimmed.count == 64);
	for (int j = 0; j < 64; j++)
		assert(an.untrimmed.values[j] == expect[j]);
}

static void irregularNoClock() {
	EventLog& log = fresh();
	std::mt19937 rng(7);
	std::uniform_real_distribution<double> gap(0.05, 0.4);
	double t = 0;
	std::vector<double> gaps;
	for (int i = 0; i < 40; i++) {
		push(log, t, 0.02f * i);
		double g = gap(rng);
		gaps.push_back(g);
		t += g;
	}
	analyze(log, t, an);
	assert(an.status == AnalysisStatus::NoClock);
	assert(!an.grid.found);
	assert(an.untrimmed.count == 40 && an.trimmed.count == 40 && an.raw.count == 40);
	for (int i = 0; i < 40; i++)
		assert(near(an.untrimmed.durations[i], gaps[i], 1e-5));
	assert(an.trimmed.tempoBpm == 120);
	checkFinite(an.untrimmed);
}

static void triggerRestsExpand() {
	// Triggers on a 16th grid with steps 5, 12 and 20 missing; the source may repeat a value
	EventLog& log = fresh();
	std::vector<float> expect;
	float v = 0;
	for (int j = 0; j < 32; j++) {
		if (j != 5 && j != 12 && j != 20) {
			v = j == 9 ? v : 0.01f * j;
			push(log, 0.05 + j * 0.125, v);
		}
		expect.push_back(v);
	}
	analyze(log, 0.05 + 32 * 0.125, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.untrimmed.count == 32);
	for (int j = 0; j < 32; j++)
		assert(an.untrimmed.values[j] == expect[j]);
	assert(an.raw.count == 29);
}

static void loopSkipsLeadIn() {
	float p[16] = {1, 3, 2, 4, 1, 2, 3, 1, 4, 2, 1, 3, 2, 4, 3, 2};
	std::vector<float> steps = {5.0f, 5.1f, 5.2f};
	for (int k = 0; k < 40; k++)
		steps.push_back(p[k % 16]);
	EventLog& log = fresh();
	double end = fromSteps(log, steps, 0.125);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.untrimmed.count == 43);
	assert(an.loopLength == 16 && an.trimmed.count == 16);
	for (int j = 0; j < 16; j++)
		assert(an.trimmed.values[j] == p[j]);
	assert(an.trimmed.setCount == 4);
}

static void noFalseShortLoop() {
	std::mt19937 rng(3);
	std::uniform_int_distribution<int> note(0, 2);
	std::vector<float> steps;
	for (int j = 0; j < 36; j++)
		steps.push_back(note(rng) / 12.f);
	// A tail that repeats is not a loop
	for (float x : {0.f, 1.f / 12, 0.f, 1.f / 12})
		steps.push_back(x);
	EventLog& log = fresh();
	double end = fromSteps(log, steps, 0.125);
	analyze(log, end, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.loopLength == 0);
	assert(an.untrimmed.count == 40 && an.trimmed.count == 40);
	for (int j = 0; j < 40; j++)
		assert(an.trimmed.values[j] == steps[j] && an.untrimmed.values[j] == steps[j]);
}

static void findLoopCases() {
	int k = -1;
	float a[] = {1, 2, 1, 2, 1, 2};
	assert(findLoop(a, 6, k) == 2 && k == 0);
	float lead[] = {9, 8, 1, 2, 3, 1, 2, 3, 1};
	assert(findLoop(lead, 9, k) == 3 && k == 2);
	// Constant from the start of the repeat: a 1-step loop
	float flat[] = {9, 1, 1, 1, 1, 1};
	assert(findLoop(flat, 6, k) == 1 && k == 1);
	// Only a short tail repeats
	float tail[] = {1, 2, 3, 4, 5, 6, 7, 8, 1, 1};
	assert(findLoop(tail, 10, k) == 0);
	// Values within 5 mV match
	float close[] = {1, 2, 1.004f, 2.003f};
	assert(findLoop(close, 4, k) == 2 && k == 0);
	assert(findLoop(a, 1, k) == 0 && findLoop(a, 0, k) == 0);
}

static void tooFewEvents() {
	EventLog& log = fresh();
	analyze(log, 1.0, an);
	assert(an.status == AnalysisStatus::NotStepped);
	push(log, 0, 1.f);
	analyze(log, 1.0, an);
	assert(an.status == AnalysisStatus::NotStepped);
	assert(an.trimmed.empty());
}

static void capsAtMaxSteps() {
	EventLog& log = fresh();
	for (int j = 0; j < 400; j++)
		push(log, j * 0.125, 0.01f * j);
	analyze(log, 400 * 0.125, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.trimmed.count == kMaxSteps && an.untrimmed.count == kMaxSteps && an.raw.count == kMaxSteps);
	assert(an.truncated);
	assert(an.trimmed.values[255] == 0.01f * 255);
}

static void degenerateTimes() {
	// Identical times and an end before the last event: no NaN, no crash
	EventLog& log = fresh();
	for (int i = 0; i < 5; i++)
		push(log, 0.5, 0.1f * i);
	analyze(log, 0.0, an);
	checkFinite(an.trimmed);
	checkFinite(an.untrimmed);
	checkFinite(an.raw);
	assert(an.raw.count == 5);
}

static void offGridFirstEvent() {
	// Change mode: step 1 is logged at t = 0, wherever the source's grid is
	EventLog& log = fresh();
	push(log, 0, -1.f);
	for (int j = 0; j < 32; j++)
		push(log, 0.07 + j * 0.125, 0.01f * j);
	analyze(log, 0.07 + 32 * 0.125, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(near(an.grid.stepSeconds, 0.125, 0.001));
	assert(an.untrimmed.count == 33 && an.untrimmed.values[0] == -1.f);
}

// A random looping sequence from a clock module, recorded in change mode:
// values repeat, so many steps have no event; step 1 is logged at t = 0, off
// the grid; swing straight, light (hidden inside a straight grid's tolerance)
// or near-triplet; times jittered by 1 ms and quantized to 48 kHz.
static void clockModuleLoops() {
	for (int seed = 0; seed < 60; seed++) {
		std::mt19937 rng(seed + 1000);
		std::uniform_int_distribution<int> note(0, 3);
		std::uniform_real_distribution<double> bpm(80, 160), phase(0, 1), jit(-0.001, 0.001);
		double s = seed % 3 == 0 ? 0.5 : seed % 3 == 1 ? 0.58 : 0.66;
		float p[16];
		for (float& x : p)
			x = note(rng) / 12.f;
		double T = 60 / bpm(rng) / 4, P = 2 * T, t0 = 0.3 + phase(rng) * P;
		EventLog& log = fresh();
		push(log, 0, -1.f);
		float prev = -1;
		for (int j = 0; j < 64; j++) {
			double t = t0 + (j / 2) * P + (j % 2 ? s * P : 0) + jit(rng);
			t = std::round(t * 48000) / 48000;
			if (p[j % 16] != prev)
				push(log, t, prev = p[j % 16]);
		}
		analyze(log, t0 + 32 * P + 0.01, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(near(an.grid.stepSeconds, T, 0.002 * T));
		assert(near(an.grid.swing, s, 0.015));
		// The loop is the pattern or a period of it
		assert(an.loopLength > 0 && 16 % an.loopLength == 0);
	}
}

static const float kLoop16[16] = {0, 1, 2, 3, 1, 0, 3, 2, 0.5f, 1.5f, 2.5f, 0.25f, 1.25f, 3.5f, 2.25f, 0.75f};

// Three cycles of a 16-step loop, a change on every step
static void loop16(EventLog& log, double T) {
	for (int c = 0; c < 3; c++)
		for (int j = 0; j < 16; j++)
			push(log, (c * 16 + j) * T, kLoop16[j]);
}

static void strayEventKeepsGrid() {
	// One stray event at a random point inside a step must not refine the grid
	std::mt19937 rng(11);
	std::uniform_real_distribution<double> at(0.05, 0.95);
	int kept = 0, runs = 200;
	for (int r = 0; r < runs; r++) {
		double T = 0.125, glitch = (20 + at(rng)) * T;
		EventLog& log = fresh();
		for (int c = 0; c < 3; c++) {
			for (int j = 0; j < 16; j++) {
				double t = (c * 16 + j) * T;
				if (log.count && log.times[log.count - 1] < glitch && t > glitch)
					push(log, glitch, 5.f);
				push(log, t, kLoop16[j]);
			}
		}
		analyze(log, 49 * T, an);
		assert(an.status == AnalysisStatus::Ok);
		kept += near(an.grid.stepSeconds, 0.125, 0.002);
	}
	printf("stray event keeps the grid: %d/%d\n", kept, runs);
	// Only a stray within 3% of a half step can refine it (it looks just like
	// a genuine 1-step gap): about 3% of random positions
	assert(kept >= runs * 93 / 100);
}

static void stoppedSourceStillLoops() {
	// The source stopped well before recording did
	for (int tail : {4, 20, 60}) {
		EventLog& log = fresh();
		loop16(log, 0.125);
		analyze(log, (48 + tail) * 0.125, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(an.loopLength == 16 && an.trimmed.count == 16);
		assert(an.untrimmed.count == 48);
		assert(an.trimmed.grid && an.untrimmed.grid && an.raw.grid);
	}
	// Repeated adjacent values, source stopped mid-cycle: the last event (2 steps of 0.25) is held to
	// the longest span (3 steps), which doesn't match the next cycle, but the loop is still found
	{
		const std::vector<float> pat = {0.f, 0.f, 0.5f, 0.5f, 0.5f, 1.f, 0.25f, 0.25f, 0.f, 0.75f, 0.75f, 1.f, 1.f, 0.5f, 0.25f, 0.4f};
		std::vector<float> steps;
		for (int j = 0; j < 40; j++)
			steps.push_back(pat[j % 16]);
		EventLog& log = fresh();
		double end = fromSteps(log, steps, 0.125);
		analyze(log, end + 3.0, an);
		assert(an.status == AnalysisStatus::Ok);
		assert(an.untrimmed.count == 41);
		assert(an.loopLength == 16 && an.trimmed.count == 16);
		// The trimmed cycle is a rotation of the pattern
		bool rotation = false;
		for (int r = 0; r < 16 && !rotation; r++) {
			rotation = true;
			for (int j = 0; j < 16; j++)
				rotation = rotation && an.trimmed.values[j] == pat[(j + r) % 16];
		}
		assert(rotation);
	}
	// Source still running, two cycles and a step of a two-value pattern: the last event's
	// steps are real, so all the steps decide the loop. Dropping the tail first let a shorter
	// wrong period win at these rotations. (At some other rotations 33 steps really do repeat
	// with a shorter period first; findLoop takes the shortest.)
	struct Case {
		std::vector<int> bits;
		std::vector<int> rotations;
	};
	for (const Case& c : {Case{{1, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 1, 0, 1, 0}, {1, 2, 3}},
	                      Case{{1, 0, 0, 1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1}, {6}}}) {
		for (int r = 0; r < 16; r++) {
			std::vector<float> steps;
			for (int j = 0; j < 33; j++)
				steps.push_back(c.bits[(j + r) % 16] / 12.f);
			EventLog& log = fresh();
			double end = fromSteps(log, steps, 0.125);
			analyze(log, end - 0.06, an);
			assert(an.status == AnalysisStatus::Ok && an.expandedCount == 33);
			// Never a different loop from the one all the steps show
			int st = 0;
			int full = findLoop(an.expandedValues, an.expandedCount, st);
			assert(full == 0 || an.loopLength == full);
			if (std::find(c.rotations.begin(), c.rotations.end(), r) != c.rotations.end())
				assert(an.loopLength == 16);
		}
	}
	// Without a grid the last duration is held to the longest other span
	EventLog& log = fresh();
	double t = 0;
	for (int i = 0; i < 10; i++) {
		push(log, t, 0.1f * i);
		t += 0.05 + 0.031 * (i * 7 % 10);
	}
	analyze(log, t + 30, an);
	assert(an.status == AnalysisStatus::NoClock);
	// No grid: the sequences carry that, so their tempo isn't offered as the recorded one
	assert(!an.trimmed.grid && !an.untrimmed.grid && !an.raw.grid);
	float longest = 0;
	for (int i = 0; i < 9; i++)
		longest = std::max(longest, an.raw.durations[i]);
	assert(an.raw.durations[9] == longest && an.untrimmed.durations[9] == longest);
}

static void sameStepMerges() {
	// Two events land on the same grid step: one step, the later value
	EventLog& log = fresh();
	for (int j = 0; j < 32; j++) {
		push(log, j * 0.125, 0.01f * j);
		if (j == 10)
			push(log, j * 0.125 + 0.004, 7.f);
	}
	analyze(log, 32 * 0.125, an);
	assert(an.status == AnalysisStatus::Ok);
	assert(an.untrimmed.count == 32);
	assert(an.untrimmed.values[10] == 7.f && an.untrimmed.values[11] == 0.01f * 11);
}

static void fastEnough() {
	EventLog& log = fresh();
	std::mt19937 rng(5);
	std::uniform_real_distribution<double> jit(-0.0005, 0.0005);
	std::uniform_int_distribution<int> skip(0, 3);
	double t = 0;
	for (int i = 0; i < kMaxEvents; i++) {
		push(log, t + jit(rng), 0.01f * (i % 300));
		t += 0.125 * (1 + (skip(rng) == 0));
	}
	auto a = std::chrono::steady_clock::now();
	analyze(log, t, an);
	double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
	printf("analyze, %d events: %.1f ms\n", kMaxEvents, ms);
	assert(an.status == AnalysisStatus::Ok);
	assert(ms < 50);
	// No grid: every candidate is tried in full
	EventLog& irr = fresh();
	std::uniform_real_distribution<double> gap(0.01, 0.4);
	t = 0;
	for (int i = 0; i < kMaxEvents; i++) {
		push(irr, t, 0.01f * i);
		t += gap(rng);
	}
	a = std::chrono::steady_clock::now();
	analyze(irr, t, an);
	ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
	printf("analyze, %d irregular events: %.1f ms\n", kMaxEvents, ms);
	assert(an.status == AnalysisStatus::NoClock);
	assert(ms < 50);
}

int main() {
	newTakeClearsTrigFlags();
	straightGrid();
	repeatedValuesExpand();
	swingDetected();
	swingStartsOffBeat();
	onBeatOnlyIsStraight();
	driftAbsorbed();
	irregularNoClock();
	triggerRestsExpand();
	loopSkipsLeadIn();
	noFalseShortLoop();
	findLoopCases();
	tooFewEvents();
	capsAtMaxSteps();
	degenerateTimes();
	offGridFirstEvent();
	clockModuleLoops();
	strayEventKeepsGrid();
	stoppedSourceStillLoops();
	sameStepMerges();
	fastEnough();
	printf("test_step_analysis: ok\n");
	return 0;
}
