/**
 * test_amp_drive.cpp — src/onbetap/amp_drive.hpp (post-filter Amp drive)
 *
 *   g++ -std=c++20 -O2 -I../src -o test_amp_drive test_amp_drive.cpp && ./test_amp_drive
 */
#include "../../src/onbetap/amp_drive.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static constexpr float kTwoPi = 6.28318530717959f;

// Knob 0: the stage is skipped, output is the input bit for bit (including
// loud signals, denormals and signed zero).
static void test_zero_is_bit_exact() {
	onbetap::AmpDrive a;
	a.setGain01(0.f);
	const float xs[] = {0.f, -0.f, 1e-40f, -1e-40f, 0.123456f, -3.3f, 9.f, 11.7f, -25.f, 1e6f};
	for (float x : xs) {
		float y = a.process(x);
		CHECK(std::memcmp(&x, &y, sizeof x) == 0);
	}
	// After being turned up and back to 0 (with smoothing), it returns to an
	// exact passthrough once the gain has settled.
	onbetap::AmpDrive b;
	b.setAlpha(0.01f);
	b.setGain01(1.f);
	for (int i = 0; i < 4000; i++) b.process(0.f);
	b.setGain01(0.f);
	for (int i = 0; i < 20000; i++) b.process(0.f);
	for (float x : xs) {
		float y = b.process(x);
		CHECK(std::memcmp(&x, &y, sizeof x) == 0);
	}
}

static float peakGainDb(float knob, float amp) {
	onbetap::AmpDrive a;
	a.setGain01(knob);
	float pin = 0.f, pout = 0.f;
	for (int i = 0; i < 4800; i++) {
		float x = amp * std::sin(kTwoPi * 100.f * i / 48000.f);
		float y = a.process(x);
		pin = std::max(pin, std::fabs(x));
		pout = std::max(pout, std::fabs(y));
	}
	return 20.f * std::log10(pout / pin);
}

static void test_full_small_signal_gain() {
	float db = peakGainDb(1.f, 0.001f);
	std::printf("  Amp drive 1, 1 mV sine: %+.3f dB\n", db);
	CHECK(std::fabs(db - 19.f) <= 0.5f);
	// Monotonic in the knob for small signals.
	float prev = -1.f;
	for (float k = 0.1f; k <= 1.001f; k += 0.1f) {
		float d = peakGainDb(k, 0.001f);
		CHECK(d > prev);
		prev = d;
	}
}

static void test_full_5v_bounded() {
	onbetap::AmpDrive a;
	a.setGain01(1.f);
	float peak = 0.f;
	for (int i = 0; i < 48000; i++) {
		float y = a.process(5.f * std::sin(kTwoPi * 100.f * i / 48000.f));
		CHECK(std::isfinite(y));
		peak = std::max(peak, std::fabs(y));
	}
	std::printf("  Amp drive 1, 5 V sine: peak %.3f V\n", peak);
	CHECK(peak <= 11.7f + 1e-5f);   // + float rounding at the tanhish clamp
	// Symmetric.
	CHECK(a.process(4.f) == -a.process(-4.f));
}

int main() {
	test_zero_is_bit_exact();
	test_full_small_signal_gain();
	test_full_5v_bounded();
	if (failures) {
		std::printf("test_amp_drive: %d FAILED\n", failures);
		return 1;
	}
	std::printf("test_amp_drive: all passed\n");
	return 0;
}
