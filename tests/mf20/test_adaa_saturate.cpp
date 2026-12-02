/**
 * test_adaa_saturate.cpp: tests for mf20::AdaaSaturate (run by tests/run.sh).
 */

#include "../../src/mf20/adaa_saturate.hpp"
#include "../../src/shared/dsp_utils.hpp"
#include <cmath>
#include <cstdio>
#include <utility>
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

static void test_adaa_matches_integral() {
	const float k = 8.f + 3.f * 3.7f;
	const float centers[] = {8.f, -8.f, k, -k, 0.f};
	std::vector<std::pair<float, float>> pairs;
	for (float c : centers)
		for (float lo : {-3.f, -0.5f, -0.01f}) for (float hi : {0.01f, 0.5f, 3.f}) {
			pairs.push_back({c + lo, c + hi});
			pairs.push_back({c + hi, c + lo});
		}
	pairs.push_back({8.5f, 12.f}); pairs.push_back({-9.f, -11.f}); pairs.push_back({-30.f, 30.f});
	double worst = 0.0;
	for (auto& pr : pairs) {
		double p = pr.first, v = pr.second;
		const int n = 10000;
		double h = (v - p) / n, sum = 0.0;
		for (int i = 0; i <= n; ++i) {
			double w = (i == 0 || i == n) ? 1.0 : (i & 1) ? 4.0 : 2.0;
			sum += w * (double)robotboy::outputSaturate((float)(p + i * h));
		}
		double ref = sum * h / 3.0 / (v - p);
		mf20::AdaaSaturate s;
		s.reset();
		s.process(pr.first);
		worst = std::fmax(worst, std::fabs((double)s.process(pr.second) - ref));
	}
	char buf[64];
	snprintf(buf, sizeof buf, "worst %.3g V", worst);
	report(worst < 1e-4, "adaa_matches_integral", buf);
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
	test_adaa_matches_integral();
	test_adaa_bounded();
	test_adaa_alias();
	printf("%d passed, %d failed\n", sPassed, sFailed);
	return sFailed > 0 ? 1 : 0;
}
