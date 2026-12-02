/**
 * test_new_voicing.cpp — Onbetap's new voicing through the per-side chain
 * (engine.hpp processSide<true> + new_voicing.hpp laws), at 48 kHz host and
 * 2x oversampling, against the Filtomika targets (spec 2026-12-01, O1–O5).
 * Levels: 5 V = 0 dBFS, as in the black-box scorer.
 *
 * -DRED_CLASSIC runs the same checks through the classic laws and core
 * (processSide<false>), which must fail them.
 */
#include "onbetap/engine.hpp"
#include "onbetap/new_voicing.hpp"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace onbetap;

static int passed = 0, failed = 0;
#define CHECK(cond, name) do { \
    if (cond) { printf("PASS %s\n", name); passed++; } \
    else      { printf("FAIL %s\n", name); failed++; } } while (0)

#ifdef RED_CLASSIC
static constexpr bool kNew = false;
#else
static constexpr bool kNew = true;
#endif

static constexpr float kFs = 48000.f;
static constexpr double kPi = 3.14159265358979;

struct Knobs {
	float fc = 1000.f, res = 0.f, drive = 0.f, amp = 0.f;
	int mode = 0;   // 0 LP 1 BP 2 HP 3 Notch 4 Peak
	int os = 2;
	float fs = kFs;   // host rate
};

// One side at fixed knob settings: modulate-rate laws as in Onbetap.cpp
// (Tamed), no smoothing (targets applied directly).
struct Chain {
	Side side;
	float g, k, driveScale, makeup, push;
	int os;
	float fs;
	TapMix mix;
	float dither = 1e-9f;

	explicit Chain(const Knobs& kn) : os(kn.os), fs(kn.fs), mix{kn.mode, kn.mode, 1.f, false} {
		float fsOs = fs * os;
		float res = std::clamp(kn.res, 0.f, 1.f);
		float labelLog = std::log2(kn.fc);
		float fcLog = kNew ? NewVoicing::newCutoffLog(labelLog, res, fsOs) : labelLog;
		float fc = std::exp2(fcLog);
		g = OnbetapFilter::cutoffToG(fc, fsOs);
		float kBase = kNew ? NewVoicing::newResK(res)
		                   : -0.06f + 1.08f * std::pow(1.f - res, 2.3f) + 0.045f;
		k = std::max(kBase - 0.25f * cutoffLagCorr(fc), -0.31f);
		DriveGains dg = kNew ? NewVoicing::newDriveGains(kn.drive) : driveGains(kn.drive);
		driveScale = dg.driveScale; makeup = dg.makeup; push = dg.vcaPush;
		side.dc.setCutoff(1.6f, fs);
		side.amp.setGain01(kn.amp);
		side.amp.snap();
		float boost = std::clamp(OnbetapFilter::kLeakCornerHz / fc, 1.f, OnbetapFilter::kLeakBoostMax);
		side.filter.setLeak(2.f * float(kPi) * OnbetapFilter::kLeakPoleHz / fsOs * boost);
	}
	float step(float inVolts) {
		dither = -dither;
		return processSide<kNew>(side, os, inVolts + dither, g, k, driveScale, makeup, push, mix);
	}
};

// Steady-state gain (dB) of a sine of `volts` peak at f: Goertzel-style
// projection over the last half of `secs`.
static double sineGainDb(const Knobs& kn, double f, double volts, double secs = 0.5) {
	Chain c(kn);
	int n = int(secs * kFs), start = n / 2;
	double re = 0, im = 0;
	for (int i = 0; i < n; i++) {
		double ph = 2 * kPi * f * i / kFs;
		float y = c.step(float(volts * std::sin(ph)));
		if (i >= start) { re += y * std::sin(ph); im += y * std::cos(ph); }
	}
	double amp = 2 * std::sqrt(re * re + im * im) / (n - start);
	return 20 * std::log10(amp / volts + 1e-30);
}

// Small-signal LP peak height above the passband at 1 kHz (dB).
static double peakHeightDb(float res) {
	Knobs kn; kn.res = res;
	double pb = sineGainDb(kn, 50.0, 0.015, 0.6);
	double best = -1e9;
	for (int c = -250; c <= 40; c += 3)
		best = std::max(best, sineGainDb(kn, 1000.0 * std::exp2(c / 1200.0), 0.015, 0.4));
	return best - pb;
}

struct Osc { double rmsDb, cents; };
// Silence in for `secs`: output RMS (dBFS) and pitch (cents re fc) over the
// last 0.5 s, pitch from interpolated upward zero crossings.
static Osc oscRun(float fc, float res, double secs, float fs = kFs, int os = 2) {
	Knobs kn; kn.fc = fc; kn.res = res; kn.fs = fs; kn.os = os;
	Chain c(kn);
	int n = int(secs * fs), start = n - int(0.5 * fs);
	double sum = 0; float prev = 0;
	double first = -1, last = -1; int crossings = 0;
	for (int i = 0; i < n; i++) {
		float y = c.step(0.f);
		if (i >= start) {
			sum += double(y) * y;
			if (prev <= 0.f && y > 0.f) {
				double t = (i - 1) + prev / double(prev - y);
				if (first < 0) first = t; else crossings++;
				last = t;
			}
		}
		prev = y;
	}
	double rms = std::sqrt(sum / (n - start)) / 5.0;
	double f = crossings > 0 ? crossings * fs / (last - first) : 0.0;
	return { 20 * std::log10(rms + 1e-30), f > 0 ? 1200 * std::log2(f / fc) : -1e9 };
}

int main() {
	// O3 taper: peak height at knob 0.5 and 0.9 (1 kHz LP).
	{
		double p5 = peakHeightDb(0.5f), p9 = peakHeightDb(0.9f);
		printf("  peak 0.5 = %.2f dB, 0.9 = %.2f dB\n", p5, p9);
		CHECK(std::fabs(p5 - 8.5) <= 1.5, "taper: knob 0.5 peaks 8.5 +-1.5 dB");
		CHECK(std::fabs(p9 - 24.1) <= 1.5, "taper: knob 0.9 peaks 24.1 +-1.5 dB");
	}
	// O1/O2: self-oscillation at knob 1.0, 1 kHz, from silence within 2 s.
	{
		Osc o = oscRun(1000.f, 1.f, 2.0);
		printf("  osc 1 kHz: %.2f dBFS, %.1f cents\n", o.rmsDb, o.cents);
		CHECK(o.rmsDb > -60.0, "self-oscillates at knob 1.0 within 2 s");
		CHECK(std::fabs(o.cents + 60.0) <= 40.0, "osc pitch -60 +-40 cents (on fc, not 0.37 fc)");
		CHECK(o.rmsDb >= 1.7 && o.rmsDb <= 2.4, "osc level 1.7..2.4 dBFS rms");
	}
	// O1 at every host rate and oversampling: the osc pitch law is keyed on
	// the oversampled rate. Band targets (log-interpolated between the
	// reference's 640 Hz / 2.5 kHz / 10 kHz points) +-25 cents. Pinned:
	// 48k/2x, 96k/2x, 48k/4x, 192k/2x; the rest of the grid too.
	{
		const float rates[] = {44100.f, 48000.f, 96000.f, 192000.f};
		const struct { float fc; double target; } pts[] = {
			{640.f, -49.0}, {1000.f, -57.2}, {2500.f, -74.0}, {10000.f, -97.0} };
		bool allOk = true;
		for (float fs : rates)
			for (int os : {2, 4})
				for (auto p : pts) {
					Osc o = oscRun(p.fc, 1.f, 2.5, fs, os);
					bool ok = o.rmsDb > -20.0 && std::fabs(o.cents - p.target) <= 25.0;
					if (!ok) printf("  fs %.0f %dx fc %.0f: %.1f cents (target %.1f), %.1f dBFS\n",
					                fs, os, p.fc, o.cents, p.target, o.rmsDb);
					bool pinned = (p.fc == 1000.f || p.fc == 10000.f) &&
					              ((fs == 48000.f && os == 2) || (fs == 96000.f && os == 2) ||
					               (fs == 48000.f && os == 4) || (fs == 192000.f && os == 2));
					if (pinned) {
						char name[96];
						snprintf(name, sizeof name, "O1 osc pitch %.0f Hz at %.0fk/%dx: %.1f cents",
						         p.fc, fs / 1000.f, os, o.cents);
						CHECK(ok, name);
					}
					allOk = allOk && ok;
				}
		CHECK(allOk, "O1 osc pitch within 25 cents at 640/1k/2.5k/10k, 44.1-192 kHz, 2x and 4x");
	}
	// O3 onset: knob 0.94 stays silent.
	{
		Osc o = oscRun(1000.f, 0.94f, 5.0);
		printf("  knob 0.94: %.1f dBFS\n", o.rmsDb);
		CHECK(o.rmsDb < -60.0, "knob 0.94 does not oscillate (5 s)");
	}
	// O4: filter Drive 1 small-signal gain (LP 2.5 kHz, 200 Hz, -40 dBFS).
	{
		Knobs kn; kn.fc = 2500.f; kn.drive = 1.f;
		double gdb = sineGainDb(kn, 200.0, 0.05, 0.5);
		printf("  drive 1 gain %.2f dB\n", gdb);
		CHECK(std::fabs(gdb - 11.8) <= 1.0, "Drive 1 small-signal gain 11.8 +-1 dB");
	}
	// O5: notch depth at fc, res 0 (1 kHz).
	{
		Knobs kn; kn.mode = 3;
		double d = sineGainDb(kn, 1000.0, 0.015, 0.5);
		printf("  notch depth %.2f dB\n", d);
		CHECK(std::fabs(d + 25.0) <= 3.0, "notch depth -25 +-3 dB at res 0");
	}

#ifndef RED_CLASSIC
	// Hot bound: Drive 1 + Amp 1 + resonance, ±50 V in: output stays within
	// the new output VCA's ceiling, finite.
	{
		Knobs kn; kn.drive = 1.f; kn.amp = 1.f; kn.res = 0.9f; kn.fc = 300.f;
		Chain c(kn);
		float peak = 0.f; bool finite = true;
		for (int i = 0; i < int(kFs); i++) {
			float y = c.step(float(50.0 * std::sin(2 * kPi * 310.0 * i / kFs)));
			finite = finite && std::isfinite(y);
			peak = std::max(peak, std::fabs(y));
		}
		printf("  hot peak %.3f V\n", peak);
		CHECK(finite && peak <= NewVoicing::kOutCeiling, "hot input + Amp 1: output within the VCA ceiling");
	}
	// Voicing switch while oscillating: classic oscillation (states near the
	// rails) handed to the new core settles to the new level, and back.
	{
		Knobs kn; kn.res = 1.f;
		Chain c(kn);
		float kClassic = std::max(-0.06f + 1.08f * 0.f + 0.045f - 0.25f * cutoffLagCorr(1000.f), -0.31f);
		float gClassic = OnbetapFilter::cutoffToG(1000.f, kFs * 2);
		DriveGains dc = driveGains(0.f);
		float peakC = 0.f;
		for (int i = 0; i < int(2 * kFs); i++)
			peakC = std::max(peakC, std::fabs(processSide<false>(c.side, 2, c.dither = -c.dither, gClassic, kClassic,
			                                                   dc.driveScale, dc.makeup, dc.vcaPush, c.mix)));
		float peakN = 0.f; double sum = 0; bool finite = true;
		for (int i = 0; i < int(kFs); i++) {
			float y = c.step(0.f);
			finite = finite && std::isfinite(y);
			peakN = std::max(peakN, std::fabs(y));
			if (i >= int(0.5 * kFs)) sum += double(y) * y;
		}
		double db = 20 * std::log10(std::sqrt(sum / (0.5 * kFs)) / 5.0);
		printf("  classic osc peak %.2f V -> new peak %.2f V, settled %.2f dBFS\n", peakC, peakN, db);
		CHECK(finite && peakN <= NewVoicing::kOutCeiling, "classic->new switch while oscillating: bounded");
		CHECK(db >= 1.2 && db <= 2.9, "classic->new switch: settles at the new osc level");
		float peakB = 0.f; finite = true;
		for (int i = 0; i < int(kFs); i++) {
			float y = processSide<false>(c.side, 2, c.dither = -c.dither, gClassic, kClassic,
			                             dc.driveScale, dc.makeup, dc.vcaPush, c.mix);
			finite = finite && std::isfinite(y);
			peakB = std::max(peakB, std::fabs(y));
		}
		printf("  back to classic: peak %.3f V, finite %d\n", peakB, (int)finite);
		CHECK(finite && peakB <= 9.001f && peakB > 5.f, "new->classic switch: classic oscillation, bounded");
	}
	// CV clamp: out-of-range knob+CV values clamp to the knob ends.
	{
		CHECK(NewVoicing::newResK(1.7f) == NewVoicing::newResK(1.f), "res above 1 clamps");
		CHECK(NewVoicing::newResK(-0.4f) == NewVoicing::newResK(0.f), "res below 0 clamps");
		DriveGains hi = NewVoicing::newDriveGains(3.f), one = NewVoicing::newDriveGains(1.f);
		DriveGains lo = NewVoicing::newDriveGains(-2.f), zero = NewVoicing::newDriveGains(0.f);
		CHECK(hi.driveScale == one.driveScale && lo.driveScale == zero.driveScale, "drive clamps to [0, 1]");
		bool ok = true;
		for (float l = -4.f; l <= 20.f; l += 0.25f)
			for (float r = -1.f; r <= 2.f; r += 0.25f) {
				float v = NewVoicing::newCutoffLog(l, r, 88200.f);
				float v4 = NewVoicing::newCutoffLog(l, r, 768000.f);
				ok = ok && std::isfinite(v) && std::isfinite(v4) && std::fabs(v - l) < 0.2f && std::fabs(v4 - l) < 0.2f;
			}
		CHECK(ok, "cutoff law finite, within 240 cents of the label for any CV");
	}
	// 16-voice pool: every voice oscillates on its own cutoff, bounded.
	{
		OnbetapPool pool;
		pool.setVoices(16);
		std::vector<Chain> chains;
		for (int v = 0; v < 16; v++) {
			Knobs kn; kn.res = 1.f; kn.fc = 100.f * std::exp2(v * 0.4f);
			chains.emplace_back(kn);
		}
		float worst = 0.f; bool finite = true;
		std::vector<double> sum(16, 0.0);
		for (int i = 0; i < int(2 * kFs); i++)
			for (int v = 0; v < 16; v++) {
				Chain& c = chains[v];
				float y = processSide<true>(pool.voices[v].l, 2, c.dither = -c.dither, c.g, c.k,
				                            c.driveScale, c.makeup, c.push, c.mix);
				finite = finite && std::isfinite(y);
				worst = std::max(worst, std::fabs(y));
				if (i >= int(1.5 * kFs)) sum[v] += double(y) * y;
			}
		bool allOsc = true;
		for (int v = 0; v < 16; v++)
			allOsc = allOsc && 20 * std::log10(std::sqrt(sum[v] / (0.5 * kFs)) / 5.0) > -6.0;
		CHECK(finite && worst <= NewVoicing::kOutCeiling, "16 voices: finite, within the ceiling");
		CHECK(allOsc, "16 voices: each self-oscillates (100 Hz..40 kHz labels)");
		pool.setVoices(1);
		pool.setVoices(16);
		auto o = pool.voices[15].l.filter.processGNew(0.f, chains[15].g, chains[15].k);
		CHECK(o.lp == 0.f && o.bp == 0.f, "16 voices: a re-entering voice starts clean");
	}
#endif

	printf("\ntest_new_voicing: %d passed, %d failed\n", passed, failed);
	return failed ? 1 : 0;
}
