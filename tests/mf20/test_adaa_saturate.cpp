/**
 * test_adaa_saturate.cpp: tests for mf20::AdaaSaturate (run by tests/run.sh).
 */

#include "../../src/mf20/adaa_saturate.hpp"
#include "../../src/shared/dsp_utils.hpp"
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

static void test_adaa_matches_static_dc() {
	double worst = 0.0;
	for (int i = -40; i <= 40; ++i) {
		float v = 0.5f * (float)i;
		mf20::AdaaSaturate s;
		s.reset();
		s.process(v);
		float y = s.process(v);
		worst = std::fmax(worst, std::fabs((double)y - (double)robotboy::outputSaturate(v)));
	}
	char buf[64];
	snprintf(buf, sizeof buf, "worst %.3g V", worst);
	report(worst < 1e-4, "adaa_matches_static_dc", buf);
}

static void test_adaa_bounded() {
	mf20::AdaaSaturate s;
	s.reset();
	float peak = 0.f;
	for (int i = 0; i < 4000; ++i) {
		float v = ((i / 7) & 1) ? 40.f : -40.f;
		peak = std::fmax(peak, std::fabs(s.process(v)));
	}
	report(peak <= 11.7f + 1e-4f, "adaa_bounded");
}

// Strongest non-harmonic bin (below 20 kHz) of a 4.1 kHz, 14 V sine, in dB re 1 V.
template <class Fn>
static double worstAliasDb(Fn fn) {
	const int N = 4800;  // 410 cycles exactly; bins are 10 Hz
	const double fs = 48000.0, f0 = 4100.0;
	std::vector<double> y(N);
	for (int i = 0; i < 3000; ++i) fn(14.f * (float)std::sin(2 * kPi * f0 * i / fs));
	for (int i = 0; i < N; ++i)
		y[i] = fn(14.f * (float)std::sin(2 * kPi * f0 * (i + 3000) / fs));
	double worst = 0.0;
	for (int k = 1; k <= 2000; ++k) {
		if (k % 410 == 0) continue;
		double re = 0, im = 0;
		for (int n = 0; n < N; ++n) {
			double a = 2 * kPi * (double)((long long)k * n % N) / N;
			re += y[n] * std::cos(a);
			im -= y[n] * std::sin(a);
		}
		worst = std::fmax(worst, std::sqrt(re * re + im * im) * 2.0 / N);
	}
	return 20.0 * std::log10(worst + 1e-12);
}

static void test_adaa_alias() {
	double plain = worstAliasDb([](float v) { return robotboy::outputSaturate(v); });
	mf20::AdaaSaturate s;
	s.reset();
	double adaa = worstAliasDb([&](float v) { return s.process(v); });
	printf("    alias plain %.1f dB, adaa %.1f dB, improvement %.1f dB\n", plain, adaa, plain - adaa);
	report(plain - adaa >= 12.0, "adaa_alias");
}

int main() {
	test_adaa_matches_static_dc();
	test_adaa_bounded();
	test_adaa_alias();
	printf("%d passed, %d failed\n", sPassed, sFailed);
	return sFailed > 0 ? 1 : 0;
}
