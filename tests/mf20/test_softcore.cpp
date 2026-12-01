/**
 * test_softcore.cpp: linear-skeleton tests for mf20::SoftCore (run by tests/run.sh).
 */

#include "../../src/mf20/SoftCore.hpp"
#include <cmath>
#include <cstdio>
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

int main() {
	printf("== SoftCore ==\n");
	test_softcore_linear_lp();
	test_softcore_hp_shape();
	test_softcore_shelf();
	test_softcore_knob_to_k();
	test_softcore_nan_and_denormals();
	printf("%d passed, %d failed\n", sPassed, sFailed);
	return sFailed > 0 ? 1 : 0;
}
