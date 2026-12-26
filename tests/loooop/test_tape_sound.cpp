// TapeSound: DRIVE and WEAR.
#include "../../src/loooop/TapeSound.hpp"
#include <cstdio>
#include <vector>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const char* name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name);
	failures += !ok;
}

struct Rng {
	uint32_t s = 1;
	float bipolar() { s = s * 1664525u + 1013904223u; return float(int32_t(s)) / 2147483648.f; }
	float uniform() { return 0.5f + 0.5f * bipolar(); }
};

struct Stereo { std::vector<float> l, r; };
template <typename In, typename Set>
static Stereo render(TapeSound& t, int samples, In in, Set set) {
	Stereo out;
	for (int i = 0; i < samples; i++) {
		if (i % TapeSound::kInterval == 0)
			t.control(set(i));
		float l, r;
		in(i, l, r);
		if (t.active())
			t.process(l, r);
		out.l.push_back(l);
		out.r.push_back(r);
	}
	return out;
}
static double rms(const std::vector<float>& v, size_t from) {
	double sum = 0;
	for (size_t i = from; i < v.size(); i++) sum += double(v[i]) * v[i];
	return std::sqrt(sum / double(v.size() - from));
}
static double mean(const std::vector<float>& v, size_t from) {
	double sum = 0;
	for (size_t i = from; i < v.size(); i++) sum += v[i];
	return sum / double(v.size() - from);
}
static double db(double a) { return 20.0 * std::log10(a + 1e-12); }
static TapeSoundSettings with(float drive, float wear, float speed = 1.f, float gain = 1.f, bool hiss = true) {
	return {drive, wear, speed, gain, hiss};
}

// A loop of plucked chords and noise hits, 5 V peaks or so
static void music(int i, float& l, float& r) {
	const float t = float(i % 24000) / 48000.f, env = std::exp(-5.f * t), hit = std::exp(-40.f * t);
	static Rng rng;
	if (i == 0) rng = Rng{};
	float s = 0.f;
	for (float hz : {110.f, 164.8f, 220.f, 277.2f})
		for (int k = 1; k <= 5; k++)
			s += std::sin(6.2831853f * hz * float(k) * float(i) / 48000.f) / float(k * k);
	l = 0.28f * s * env + 0.4f * hit * rng.bipolar();
	r = 0.25f * s * env + 0.4f * hit * rng.bipolar();
}
static void silence(int, float& l, float& r) { l = r = 0.f; }

static void testOff() {
	TapeSound t;
	bool ever = false;
	Rng rng;
	for (int i = 0; i < 2000; i++) {
		t.control(with(0.0028f * rng.uniform(), 0.0028f * rng.uniform()));
		ever |= t.active();
	}
	check(!ever, "noise at zero leaves both effects off");
}

static void testHover() {
	// Crossing zero slowly with noise: on at most once
	TapeSound t;
	Rng rng;
	int changes = 0;
	bool was = false;
	for (int i = 0; i < 6000; i++) {
		t.control(with(0.012f * float(i) / 6000.f + 0.0015f * rng.uniform(), 0.f));
		for (int k = 0; k < TapeSound::kInterval && t.active(); k++) { float l = 0.f, r = 0.f; t.process(l, r); }
		changes += t.active() != was;
		was = t.active();
	}
	check(changes == 1, "a knob leaving zero switches it on once");
}

static void testBounded() {
	bool ok = true;
	for (float rate : {44100.f, 48000.f, 96000.f, 192000.f}) {
		TapeSound t;
		t.setSampleRate(rate);
		Rng rng;
		const Stereo out = render(t, 400000, [&](int i, float& l, float& r) {
			const float size = (i / 50000) % 2 ? 4.f : 1.f;
			l = size * ((i / 7000) % 3 == 0 ? rng.bipolar() : std::sin(float(i) * (0.001f + 0.4f * float(i % 90000) / 90000.f)));
			r = size * (((i / 97) & 1) ? 1.f : -1.f);
		}, [&](int i) {
			return with(rng.uniform() * 1.2f, rng.uniform() * 1.2f, -16.f + 32.f * rng.uniform(), rng.uniform());
		});
		for (size_t i = 0; i < out.l.size(); i++)
			ok &= std::isfinite(out.l[i]) && std::isfinite(out.r[i]) && std::fabs(out.l[i]) < 12.f && std::fabs(out.r[i]) < 12.f;
	}
	check(ok, "stays finite and bounded with everything moving");
}

static void testRateChange() {
	TapeSound t;
	render(t, 5000, music, [](int) { return with(1.f, 1.f); });
	t.setSampleRate(96000.f);
	check(!t.active(), "a new sample rate starts it afresh");
	const Stereo out = render(t, 40000, music, [](int) { return with(1.f, 1.f); });
	check(rms(out.l, 10000) > 0.01, "and it comes back");
}

static void testLoudness() {
	double lo = 1e9, hi = -1e9;
	std::vector<float> plain;
	TapeSound off;
	const double clean = db(rms(render(off, 192000, music, [](int) { return with(0.f, 0.f); }).l, 48000));
	for (int k = 0; k <= 20; k++) {
		TapeSound t;
		const Stereo out = render(t, 192000, music, [&](int) { return with(float(k) / 20.f, 0.f); });
		const double level = db(rms(out.l, 48000)) - clean;
		std::printf("      drive %.2f: %+.2f dB, mean %.4f\n", k / 20.0, level, mean(out.l, 48000));
		lo = std::min(lo, level);
		hi = std::max(hi, level);
	}
	check(hi < 1.0 && lo > -1.0, "loudness stays within 1 dB of clean across DRIVE");
}

static void testNoDc() {
	bool ok = true;
	for (float d : {0.2f, 0.6f, 1.f}) {
		TapeSound t;
		// Lopsided: tall narrow peaks one way
		const Stereo out = render(t, 192000, [](int i, float& l, float& r) {
			const float s = std::sin(6.2831853f * 220.f * float(i) / 48000.f);
			l = r = s * s * s * s * std::max(s, 0.f) * 1.5f - 0.2546f;
		}, [&](int) { return with(d, 0.f); });
		ok &= std::fabs(mean(out.l, 96000)) < 0.01;
	}
	check(ok, "no DC offset from a lopsided input");
}

static void testImage() {
	// A loud left ducks the right by the same gain: compare the quiet side's
	// level with and without it. The quiet side is small enough to stay linear.
	auto quiet = [](float loud) {
		TapeSound t;
		const Stereo out = render(t, 96000, [&](int i, float& l, float& r) {
			l = loud * std::sin(6.2831853f * 200.f * float(i) / 48000.f);
			r = 0.05f * std::sin(6.2831853f * 500.f * float(i) / 48000.f);
		}, [](int) { return with(0.8f, 0.f); });
		return db(rms(out.r, 48000));
	};
	check(quiet(0.05f) - quiet(1.f) > 4.0, "both sides share one compressor gain");
}

static void testHiss() {
	auto hiss = [](TapeSoundSettings s) {
		TapeSound t;
		return render(t, 96000, silence, [&](int) { return s; });
	};
	const Stereo on = hiss(with(0.f, 0.8f));
	std::printf("      hiss at 80%%: %.1f dB re 5 V\n", db(rms(on.l, 48000)));
	check(rms(on.l, 48000) > 1e-4, "WEAR hisses");
	double cross = 0;
	for (size_t i = 48000; i < on.l.size(); i++) cross += double(on.l[i]) * on.r[i];
	cross /= double(on.l.size() - 48000) * rms(on.l, 48000) * rms(on.r, 48000);
	check(std::fabs(cross) < 0.1, "differently on each side");
	check(rms(hiss(with(0.f, 0.2f)).l, 48000) == 0.0, "not near the bottom of the knob");
	check(rms(hiss(with(0.f, 1.f, 0.f, 0.f)).l, 48000) < 1e-6, "not with the tape stopped");
	check(rms(hiss(with(1.f, 1.f, 1.f, 1.f, false)).l, 48000) == 0.0, "not with hiss off");
}

static double tone(float hz, TapeSoundSettings s) {
	TapeSound t;
	const Stereo out = render(t, 192000, [&](int i, float& l, float& r) {
		l = r = 0.3f * std::sin(6.2831853f * hz * float(i) / 48000.f);
	}, [&](int) { return s; });
	return db(rms(out.l, 48000)) - db(0.3 / std::sqrt(2.0));
}

static void testTone() {
	for (float w : {0.1f, 0.3f, 0.6f, 1.f})
		std::printf("      wear %.1f: 90 Hz %+.1f, 1k %+.1f, 5k %+.1f, 10k %+.1f dB\n", w,
			tone(90.f, with(0.f, w, 1.f, 1.f, false)), tone(1000.f, with(0.f, w, 1.f, 1.f, false)),
			tone(5000.f, with(0.f, w, 1.f, 1.f, false)), tone(10000.f, with(0.f, w, 1.f, 1.f, false)));
	auto high = [](float w, float speed) { return tone(5000.f, with(0.f, w, speed, 1.f, false)); };
	check(high(0.3f, 1.f) > high(0.6f, 1.f) + 1.0 && high(0.6f, 1.f) > high(1.f, 1.f) + 3.0, "more WEAR is duller");
	check(high(0.5f, 0.5f) + 2.0 < high(0.5f, 1.f) && high(0.5f, 1.f) + 1.0 < high(0.5f, 2.f), "slower tape is duller, faster brighter");
	check(std::fabs(high(0.5f, -1.f) - high(0.5f, 1.f)) < 1.0, "backward sounds like forward");
	check(tone(90.f, with(0.f, 0.4f)) > tone(1000.f, with(0.f, 0.4f)) + 1.0, "the lows have a bump");
}

// The quietest 10 ms of a steady tone, and how much of the time it's under -6 dB
static void dips(float w, double& deepest, double& share) {
	TapeSound t;
	const int n = 48000 * 40;
	const Stereo out = render(t, n, [](int i, float& l, float& r) {
		l = r = 0.4f * std::sin(6.2831853f * 400.f * float(i) / 48000.f);
	}, [&](int) { return with(0.f, w, 1.f, 1.f, false); });
	deepest = 0;
	int low = 0, longest = 0, run = 0, windows = 0;
	for (int i = 48000; i + 480 <= n; i += 480, windows++) {
		double e = 0;
		for (int k = 0; k < 480; k++) e += double(out.l[size_t(i + k)]) * out.l[size_t(i + k)];
		const double level = db(std::sqrt(e / 480)) - db(0.4 / std::sqrt(2.0));
		deepest = std::min(deepest, level);
		run = level < -6.0 ? run + 1 : 0;
		low += run > 0;
		longest = std::max(longest, run);
	}
	share = double(low) / windows;
	std::printf("      wear %.2f: deepest %.1f dB, below -6 dB %.1f%% of the time, longest %d ms\n", w, deepest, 100.0 * share, longest * 10);
}

static void testDropouts() {
	double deep, share;
	dips(0.5f, deep, share);
	check(share == 0.0, "no dropouts at half");
	dips(0.75f, deep, share);
	const double some = share;
	dips(1.f, deep, share);
	check(share > some && share > 0.03 && deep < -9.0, "plenty at the top");
	check(share < 0.4, "but it still plays most of the time");
}

static void testEasesOff() {
	TapeSound t;
	// A tone whose samples never differ by more than this
	const float step = 0.5f * 6.2831853f * 200.f / 48000.f;
	const Stereo out = render(t, 48000, [](int i, float& l, float& r) {
		l = r = 0.5f * std::sin(6.2831853f * 200.f * float(i) / 48000.f);
	}, [](int i) { return i < 9600 || i >= 24000 ? with(0.f, 0.f) : with(0.7f, 0.5f, 1.f, 1.f, false); });
	float jump = 0.f;
	for (size_t i = 1; i < out.l.size(); i++) jump = std::max(jump, std::fabs(out.l[i] - out.l[i - 1]));
	check(jump < 2.5f * step, "comes and goes without a step");
	check(!t.active(), "and costs nothing once it's gone");
	check(out.l.back() == 0.5f * std::sin(6.2831853f * 200.f * 47999.f / 48000.f), "leaving the loop untouched");
}

int main() {
	testOff();
	testHover();
	testBounded();
	testRateChange();
	testLoudness();
	testNoDc();
	testImage();
	testHiss();
	testTone();
	testDropouts();
	testEasesOff();
	std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures != 0;
}
