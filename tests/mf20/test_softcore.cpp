/**
 * test_softcore.cpp: linear-skeleton tests for mf20::SoftCore (run by tests/run.sh).
 */

#include "../../src/mf20/SoftCore.hpp"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

static int sPassed = 0, sFailed = 0;

static void report(bool ok, const char* name, const char* detail = nullptr) {
	if (ok) {
		printf("  PASS  %s\n", name);
		++sPassed;
	} else {
		printf("  FAIL  %s", name);
		if (detail) printf("  (%s)", detail);
		printf("\n");
		++sFailed;
	}
}

static const double kPi = 3.14159265358979323846;

// Steady-state amplitude (dB re input) of a unit sine through `fn`.
template <class Fn>
static double sineGainDb(Fn fn, double f, double fs, int settleSamples = 48000, int measureSamples = 48000) {
	double w = 2.0 * kPi * f / fs;
	double acc = 0.0;
	for (int i = 0; i < settleSamples + measureSamples; ++i) {
		float y = fn(0.01f * (float)std::sin(w * i));
		if (i >= settleSamples) acc += (double)y * y;
	}
	double rms = std::sqrt(acc / measureSamples);
	return 20.0 * std::log10(rms / (0.01 / std::sqrt(2.0)));
}

static void test_softcore_linear_lp() {
	const float fs = 48000.f;
	const float g = mf20::MF20Filter::cutoffToG(1000.f, fs);
	mf20::SoftCore sc;
	sc.reset();
	mf20::MF20Filter ref;
	ref.setMode(mf20::MF20Filter::Mode::OTA);
	ref.reset();
	double worst = 0.0;
	for (int i = 0; i < 4096; ++i) {
		float x = i == 0 ? 1.f : 0.f;
		float a = sc.processLP(x, g, 0.f);
		float b = ref.processG(x, g, 0.f).lp;
		worst = std::fmax(worst, std::fabs((double)a - b));
	}
	char d[64];
	snprintf(d, sizeof d, "max diff %.3g", worst);
	report(worst < 1e-5, "softcore_linear_lp", d);
}

static void test_softcore_hp_shape() {
	const double fs = 48000.0, fc = 1000.0, c = 0.75;
	mf20::SoftParams p;
	p.hpBpMix = (float)c;
	mf20::SoftCore sc;
	sc.setSampleRate((float)fs);
	sc.setParams(p);
	const float g = mf20::MF20Filter::cutoffToG((float)fc, (float)fs);
	// Analytic |H| of (s^2 + c s)/(s^2 + 2 s + 1) at the bilinear-warped frequency.
	auto analytic = [&](double f) {
		double w = std::tan(kPi * f / fs) / g;
		double nr = -w * w, ni = c * w;
		double dr = 1.0 - w * w, di = 2.0 * w;
		return 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
	};
	bool ok = true;
	char d[128] = "";
	for (double m : {1.0 / 16, 1.0 / 4, 1.0, 4.0}) {
		sc.reset();
		double meas = sineGainDb([&](float x) { return sc.processHP(x, g, 0.f); }, fc * m, fs);
		double an = analytic(fc * m);
		if (std::fabs(meas - an) > 0.5) ok = false;
		if (m == 1.0 / 16) snprintf(d, sizeof d, "fc/16: meas %.2f dB, analytic %.2f dB", meas, an);
	}
	report(ok, "softcore_hp_shape", d);
}

static void test_softcore_shelf() {
	const double fs = 48000.0;
	mf20::SoftParams p;
	p.shelfHz = 250.f;
	p.shelfDb = 4.f;
	mf20::SoftCore sc;
	sc.setSampleRate((float)fs);
	sc.setParams(p);
	sc.reset();
	double g50 = sineGainDb([&](float x) { return sc.processPost(x); }, 50.0, fs);
	sc.reset();
	double g1k = sineGainDb([&](float x) { return sc.processPost(x); }, 1000.0, fs);
	char d[96];
	snprintf(d, sizeof d, "50 Hz %.3f dB, 1 kHz %.3f dB", g50, g1k);
	report(std::fabs(g50 - 4.0) <= 0.1 && std::fabs(g1k) < 0.2, "softcore_shelf", d);
}

static void test_softcore_knob_to_k() {
	mf20::SoftParams p;
	bool ok = mf20::softKnobToK(0.f, false, p) == 0.f
	       && mf20::softKnobToK(1.f, true, p) < mf20::softKnobToK(1.f, false, p)
	       && std::fabs(mf20::softKnobToK(1.f, true, p) - mf20::softKnobToK(p.limitKnobScale, false, p)) < 1e-6f;
	report(ok, "softcore_knob_to_k");
}

static void test_softcore_nan_and_denormals() {
	mf20::SoftCore sc;
	sc.reset();
	const float g = mf20::MF20Filter::cutoffToG(1000.f, 48000.f);
	sc.processLP(1e30f, g, 1.9f);
	bool finiteBefore = sc.stateFinite();
	sc.processLP(NAN, g, 0.f);
	bool bad = !sc.stateFinite();
	sc.reset();
	sc.processLP(1.f, g, 0.f);
	for (int i = 0; i < 200000; ++i) sc.processLP(0.f, g, 0.f);
	sc.snapDenormals();
	report(finiteBefore && bad && sc.stateFinite(), "softcore_nan_and_denormals");
}


// ── Task 5: loop nonlinearity ───────────────────────────────────────────────

static void test_softsat_shape() {
	bool odd = true, mono = true, bounded = true, slopeOk = true, c2 = true;
	double worstSlopeErr = 0.0, worstD2Jump = 0.0;
	const double h = 1e-3;
	float prev = mf20::softSat(-20.f);
	double prevD2 = NAN;
	for (int i = -20000; i <= 20000; ++i) {
		const float v = (float)(i * h);
		const float s = mf20::softSat(v);
		if (std::fabs(s + mf20::softSat(-v)) > 1e-7f) odd = false;
		if (i > -20000 && s < prev) mono = false;
		if (!(std::fabs(s) < 1.f)) bounded = false;
		prev = s;
		// Slope from softSatWithSlope vs central difference (double steps on float).
		float sl = 0.f;
		const float sv = mf20::softSatWithSlope(v, sl);
		if (sv != s) slopeOk = false;
		const float vp = v + 1e-3f, vm = v - 1e-3f;
		const double fd = ((double)mf20::softSat(vp) - (double)mf20::softSat(vm)) / ((double)vp - (double)vm);
		worstSlopeErr = std::fmax(worstSlopeErr, std::fabs(fd - sl));
		// Second derivative by finite differences of the analytic slope: a jump
		// between neighbouring steps shows a C2 break.
		float slP = 0.f, slM = 0.f;
		mf20::softSatWithSlope(v + (float)h, slP);
		mf20::softSatWithSlope(v - (float)h, slM);
		const double d2 = ((double)slP - slM) / (2 * h);
		if (std::isfinite(prevD2)) worstD2Jump = std::fmax(worstD2Jump, std::fabs(d2 - prevD2));
		prevD2 = d2;
	}
	float s0 = 0.f;
	mf20::softSatWithSlope(0.f, s0);
	if (std::fabs(s0 - 1.f) > 1e-6f) slopeOk = false;
	if (worstSlopeErr > 1e-4) slopeOk = false;
	if (worstD2Jump > 0.02) c2 = false;
	char d[160];
	snprintf(d, sizeof d, "odd %d mono %d bounded %d slope %d (err %.2g) C2 %d (jump %.3g)",
	         odd, mono, bounded, slopeOk, worstSlopeErr, c2, worstD2Jump);
	report(odd && mono && bounded && slopeOk && c2, "softsat_shape", d);
}

// Small signal at k = 1.5 (well below the loop nonlinearity): LP and HP + c·BP
// match MF20Filter's linear OTA solve (res 0.75 -> k 1.5).
static void test_softcore_small_signal_k15() {
	const float fs = 48000.f;
	const float g = mf20::MF20Filter::cutoffToG(1000.f, fs);
	mf20::SoftCore sc;
	sc.reset();
	mf20::MF20Filter ref;
	ref.setMode(mf20::MF20Filter::Mode::OTA);
	ref.reset();
	mf20::SoftCore sh;
	sh.reset();
	mf20::MF20Filter refH;
	refH.setMode(mf20::MF20Filter::Mode::OTA);
	refH.reset();
	const float c = sh.getParams().hpBpMix;
	double worst = 0.0, peak = 0.0;
	for (int i = 0; i < 4096; ++i) {
		float x = i == 0 ? 1e-3f : 0.f;
		float a = sc.processLP(x, g, 1.5f);
		float b = ref.processG(x, g, 0.75f).lp;
		float ah = sh.processHP(x, g, 1.5f);
		auto o = refH.processG(x, g, 0.75f);
		float bh = o.hp + c * o.bp;
		worst = std::fmax(worst, std::fmax(std::fabs((double)a - b), std::fabs((double)ah - bh)));
		peak = std::fmax(peak, std::fmax(std::fabs((double)b), std::fabs((double)bh)));
	}
	char d[64];
	snprintf(d, sizeof d, "max rel diff %.3g", worst / peak);
	report(worst / peak < 1e-3, "softcore_small_signal_k15", d);
}

// Deterministic white noise in [-1, 1).
struct Lcg {
	uint32_t s;
	explicit Lcg(uint32_t seed) : s(seed) {}
	float next() { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (2.f / 16777216.f) - 1.f; }
};

static bool boundedRun(int oversample, double& worstOut) {
	const float fs = 48000.f;
	mf20::SoftParams p;
	p.oversample = oversample;
	mf20::SoftCore sc;
	sc.setSampleRate(fs);
	sc.setParams(p);
	sc.reset();
	const float k = mf20::softKnobToK(1.f, false, p);
	const float gHp = sc.cutoffToG(20.f);
	Lcg rng(1234);
	const int n = 10 * (int)fs;
	bool ok = true;
	worstOut = 0.0;
	for (int i = 0; i < n; ++i) {
		// Cutoff swept 20 Hz -> 20 kHz and back, exponentially, every 2 s.
		const double ph = std::fmod(i / (2.0 * fs), 1.0);
		const double tri = ph < 0.5 ? 2 * ph : 2 - 2 * ph;
		const float g = sc.cutoffToG((float)(20.0 * std::pow(1000.0, tri)));
		const float y = sc.process(2.f * rng.next(), gHp, 0.f, g, k);  // +-10 V
		if (!std::isfinite(y)) { ok = false; break; }
		worstOut = std::fmax(worstOut, std::fabs((double)y));
	}
	return ok && worstOut < 4.0;
}

static void test_softcore_bounded() {
	double w1 = 0, w2 = 0;
	bool ok1 = boundedRun(1, w1), ok2 = boundedRun(2, w2);
	char d[96];
	snprintf(d, sizeof d, "max |out| 1x %.3f, 2x %.3f (limit 4)", w1, w2);
	report(ok1 && ok2, "softcore_bounded", d);
}

// Review Focus 5: 1 V DC (0.2) plus a -20 dBFS sine at a resonant 1 kHz
// cutoff. Output DC < 0.05 V (0.01) and resonance within 1 dB of no DC.
static void test_softcore_dc_input() {
	const float fs = 48000.f;
	auto run = [&](float dc, double& gainDb, double& outDc) {
		mf20::SoftParams p;
		mf20::SoftCore sc;
		sc.setSampleRate(fs);
		sc.setParams(p);
		sc.reset();
		const float gHp = sc.cutoffToG(20.f), gLp = sc.cutoffToG(1000.f);
		const float k = mf20::softKnobToK(0.994f, true, p);  // +20 dB, Limit on
		const int n = 3 * (int)fs, m0 = 2 * (int)fs;
		double re = 0, im = 0, sum = 0;
		for (int i = 0; i < n; ++i) {
			const double w = 2 * kPi * 1000.0 * i / fs;
			const float y = sc.process(dc + 0.1f * (float)std::sin(w), gHp, 0.f, gLp, k);
			if (i >= m0) { re += y * std::cos(w); im += y * std::sin(w); sum += y; }
		}
		const int m = n - m0;
		gainDb = 20 * std::log10(2 * std::sqrt(re * re + im * im) / m / 0.1);
		outDc = sum / m;
	};
	double g0, d0, g1, d1;
	run(0.f, g0, d0);
	run(0.2f, g1, d1);
	char d[128];
	snprintf(d, sizeof d, "gain %.2f dB vs %.2f dB without DC, out DC %.4f", g1, g0, d1);
	report(std::fabs(d1) < 0.01 && std::fabs(g1 - g0) < 1.0, "softcore_dc_input", d);
}

// Review Focus 1: 16 voices, +-10 V audio, cutoff swept by audio-rate CV at
// maximum resonance (Limit off): finite, bounded, and not stuck (the output
// decays once the input stops and the resonance drops below oscillation).
static void test_softcore_poly_hot_cv() {
	const float fs = 48000.f;
	constexpr int kVoices = 16;
	mf20::SoftParams p;
	mf20::SoftCore sc[kVoices];
	for (auto& c : sc) { c.setSampleRate(fs); c.setParams(p); c.reset(); }
	const float kMax = mf20::softKnobToK(1.f, false, p);
	const float kLow = mf20::softKnobToK(0.3f, false, p);
	Lcg rng(99);
	const int n = 2 * (int)fs, tail = (int)fs / 2;
	bool finite = true;
	double worst = 0, tailMax = 0;
	for (int i = 0; i < n + tail; ++i) {
		for (int v = 0; v < kVoices; ++v) {
			const bool on = i < n;
			// Audio-rate CV: 50..1650 Hz per voice, +-5 octaves around 1 kHz.
			const double cv = std::sin(2 * kPi * (50.0 + 100.0 * v) * i / fs);
			const float g = sc[v].cutoffToG((float)(1000.0 * std::exp2(5.0 * cv)));
			const float x = on ? 2.f * rng.next() : 0.f;
			const float y = sc[v].process(x, sc[v].cutoffToG(20.f), 0.f, g, on ? kMax : kLow);
			if (!std::isfinite(y)) finite = false;
			worst = std::fmax(worst, std::fabs((double)y));
			if (i >= n + tail - (int)fs / 10) tailMax = std::fmax(tailMax, std::fabs((double)y));
		}
	}
	char d[128];
	snprintf(d, sizeof d, "finite %d, max |out| %.3f, last 0.1 s max %.3g", finite, worst, tailMax);
	report(finite && worst < 4.0 && tailMax < 1e-3, "softcore_poly_hot_cv", d);
}

int main() {
	printf("== SoftCore ==\n");
	test_softcore_linear_lp();
	test_softcore_hp_shape();
	test_softcore_shelf();
	test_softcore_knob_to_k();
	test_softcore_nan_and_denormals();
	test_softsat_shape();
	test_softcore_small_signal_k15();
	test_softcore_bounded();
	test_softcore_dc_input();
	test_softcore_poly_hot_cv();
	printf("%d passed, %d failed\n", sPassed, sFailed);
	return sFailed > 0 ? 1 : 0;
}
