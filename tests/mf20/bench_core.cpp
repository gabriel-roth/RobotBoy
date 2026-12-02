/**
 * bench_core.cpp: CPU baseline for the MF-20 core rework. NOT run by tests/run.sh.
 *
 * Measures, per host sample, for the three things the new core is budgeted
 * against: MF-20 OTA, MF-20 K35 (one stereo voice = four filter calls, HP->LP
 * x L/R, as in MF20Filter.cpp processSide/process) and one Vespid stereo voice
 * (4x oversampled, engine.hpp Channel L+R, as in Vespid.cpp processVoice).
 *
 * 1. Host ns/sample (Apple Silicon, the VCV desktop flags):
 *      g++ -std=c++20 -O3 -funsafe-math-optimizations -I../../src \
 *          -o /tmp/bench_core bench_core.cpp && /tmp/bench_core
 *    (run from tests/mf20; use clang++ on the Mac to match the Rack build)
 *
 * 2. Cortex-A7 static op counts (MetaModule SDK release flags plus
 *    -funsafe-math-optimizations, as in metamodule/CMakeLists.txt):
 *      arm-none-eabi-g++ -std=c++20 -O3 -fno-exceptions -fno-math-errno \
 *          -funsafe-math-optimizations -mcpu=cortex-a7 -mfpu=neon-vfpv4 \
 *          -mfloat-abi=hard -mtune=cortex-a7 -mno-unaligned-access \
 *          -mvectorize-with-neon-quad -ffold-simple-inlines \
 *          -D_GNU_SOURCE -DM_PI=3.14159265358979323846 -DBENCH_ARM_PROBE \
 *          -I../../src -c -o bench_core_a7.o bench_core.cpp
 *      arm-none-eabi-objdump -d -C bench_core_a7.o   # count vdiv / vsqrt / bl per symbol
 *    (bare arm-none-eabi-g++ has no M_PI, hence the define; the real build
 *    gets it from the Rack compatibility headers.)
 *
 * Each probe symbol below (probe_*) is noinline so objdump attributes the
 * inlined filter code to it. Divides executed per sample are read from the
 * disassembly: unconditional ones plus the one the branchy solver takes.
 */
#include "../../src/mf20/engine.hpp"
#include "../../src/mf20/SoftCore.hpp"
#include "../../src/vespid/engine.hpp"

#define NOINLINE __attribute__((noinline))

// ── Probes ─────────────────────────────────────────────────────────────────

// One MF-20 filter call (the module calls this four times per stereo voice).
NOINLINE mf20::MF20Filter::Out probe_mf20_filter(mf20::MF20Filter& f, float in, float g, float res) {
	return f.processVCVG(in, g, res);
}

// Mirrors MF20Filter::processSide + the per-voice smoothers in process().
struct Mf20Host {
	mf20::VoiceEngine eng;
	robotboy::OnePoleSmoother driveSqrtSlew{1.f}, clipThreshSlew{1.f}, fbThreshSlew{1.f};
	float driveSqrt = 1.f, clipThresh = 1.f, fbThresh = 1.f, dither = 1e-9f;
	bool ota = true;
};

static float otaPreGain(const Mf20Host& h, float x) {
	if (!h.ota) return x;
	float d = x * h.driveSqrt;
	return (d > 5.f) ? 5.f + 0.25f * (d - 5.f) : (d < -5.f) ? -5.f + 0.25f * (d + 5.f) : d;
}

static float processSide(Mf20Host& h, mf20::MF20Filter& hp, mf20::MF20Filter& lp, float in,
                         float gHp, float gLp, float hpRes, float lpRes) {
	hp.setDriveCharacter(h.clipThresh, h.driveSqrt);
	lp.setDriveCharacter(h.clipThresh, h.driveSqrt);
	hp.setFbThreshold(h.fbThresh);
	lp.setFbThreshold(h.fbThresh);
	float x = otaPreGain(h, in + h.dither);
	auto hpStage = hp.processVCVG(x, gHp, hpRes);
	return robotboy::outputSaturate(lp.processVCVG(hpStage.hp, gLp, lpRes).lp);
}

// One stereo voice, one host sample (both sides connected).
NOINLINE void probe_mf20_voice(Mf20Host& h, float inL, float inR, float* out) {
	h.dither = -h.dither;
	h.driveSqrt = h.driveSqrtSlew.process(1.f);
	h.clipThresh = h.clipThreshSlew.process(1.f);
	h.fbThresh = h.fbThreshSlew.process(1.f);
	auto& e = h.eng;
	float gLp = e.lpGSlew.process(e.lpGTarget);
	float gHp = e.hpGSlew.process(e.hpGTarget);
	float lpRes = mf20::resTaper(e.lpResSlew.process(e.lpResTarget));
	float hpRes = mf20::resTaper(e.hpResSlew.process(e.hpResTarget));
	out[0] = processSide(h, e.hpFilter, e.lpFilter, inL, gHp, gLp, hpRes, lpRes);
	out[1] = processSide(h, e.hpFilterR, e.lpFilterR, inR, gHp, gLp, hpRes, lpRes);
}

// One SoftCore stereo voice (L and R cores, HP->LP->clip at 2x, post), one host sample.
NOINLINE void probe_soft_voice(mf20::SoftCore& l, mf20::SoftCore& r, float inL, float inR,
                               float gHp, float kHp, float gLp, float kLp, float* out) {
	out[0] = l.process(inL, gHp, kHp, gLp, kLp);
	out[1] = r.process(inR, gHp, kHp, gLp, kLp);
}

// Same voice with the core at 4x and 8x (SoftParams::oversample); separate symbols for objdump.
NOINLINE void probe_soft_voice_os4(mf20::SoftCore& l, mf20::SoftCore& r, float inL, float inR,
                                   float gHp, float kHp, float gLp, float kLp, float* out) {
	out[0] = l.process(inL, gHp, kHp, gLp, kLp);
	out[1] = r.process(inR, gHp, kHp, gLp, kLp);
}
NOINLINE void probe_soft_voice_os8(mf20::SoftCore& l, mf20::SoftCore& r, float inL, float inR,
                                   float gHp, float kHp, float gLp, float kLp, float* out) {
	out[0] = l.process(inL, gHp, kHp, gLp, kLp);
	out[1] = r.process(inR, gHp, kHp, gLp, kLp);
}

// Mirrors Vespid::processVoice (smoothers + two Channels). mask: outputs selected.
NOINLINE void probe_vespid_voice(wasp::VoiceEngine& eng, float inL, float inR, int mask,
                                 float m, float makeup, float* out) {
	float g = eng.gSlew.process(eng.gTarget);
	float kC2 = eng.kC2Slew.process(eng.kC2Target);
	float drive = eng.driveSlew.process(eng.driveTarget);
	eng.rhoSlew.process(eng.rhoTarget);
	wasp::H1Coeffs h1{eng.beta0Slew.process(eng.beta0Target), eng.beta1Slew.process(eng.beta1Target),
	                  eng.alpha1Slew.process(eng.alpha1Target)};
	auto oL = eng.l.process(inL * drive + 1e-9f, g, h1, kC2, mask, m, makeup);
	auto oR = eng.r.process(inR * drive + 1e-9f, g, h1, kC2, mask, m, makeup);
	out[0] = oL.lp + oL.bp + oL.hp + oL.mix;
	out[1] = oR.lp + oR.bp + oR.hp + oR.mix;
}

// Just the WaspFilter core (called 4x per channel per host sample).
NOINLINE wasp::WaspFilter::Out probe_wasp_core(wasp::WaspFilter& f, float in, float g,
                                               const wasp::H1Coeffs& h1, float kC2) {
	return f.process(in, g, h1, kC2);
}

#ifndef BENCH_ARM_PROBE
#include <chrono>
#include <initializer_list>
#include <cmath>
#include <cstdio>
#include <vector>

static std::vector<float> makeInput(int n) {
	std::vector<float> x(n);
	for (int i = 0; i < n; i++) {
		float t = i / 48000.f;
		x[i] = 1.5f * std::sin(6.2831853f * 220.f * t) + 1.0f * std::sin(6.2831853f * 1.5f * 220.f * t + 1.f)
		     + 0.6f * std::sin(6.2831853f * 3.7f * 220.f * t + 2.f);
	}
	return x;
}

template <class F> static double timeIt(int n, F&& f) {
	auto t0 = std::chrono::steady_clock::now();
	f();
	auto t1 = std::chrono::steady_clock::now();
	return std::chrono::duration<double, std::nano>(t1 - t0).count() / n;
}

int main() {
	const int N = 4 * 1000 * 1000;
	const auto x = makeInput(1 << 16);
	const int M = (int)x.size() - 1;
	float sink = 0.f;

	for (int k35 = 0; k35 < 2; k35++) {
		Mf20Host h;
		h.ota = !k35;
		auto mode = k35 ? mf20::MF20Filter::Mode::K35 : mf20::MF20Filter::Mode::OTA;
		for (auto* f : {&h.eng.lpFilter, &h.eng.hpFilter, &h.eng.lpFilterR, &h.eng.hpFilterR}) f->setMode(mode);
		h.eng.lpGTarget = mf20::MF20Filter::cutoffToG(1000.f, 48000.f);
		h.eng.hpGTarget = mf20::MF20Filter::cutoffToG(120.f, 48000.f);
		h.eng.lpGSlew.reset(h.eng.lpGTarget);
		h.eng.hpGSlew.reset(h.eng.hpGTarget);
		h.eng.lpResTarget = 0.7f;
		h.eng.lpResSlew.reset(0.7f);
		float o[2];
		for (int i = 0; i < 100000; i++) probe_mf20_voice(h, x[i & M], x[(i + 7) & M], o);
		double ns = timeIt(N, [&] { for (int i = 0; i < N; i++) { probe_mf20_voice(h, x[i & M], x[(i + 7) & M], o); sink += o[0]; } });
		printf("MF-20 %s stereo voice (4 filter calls): %.1f ns/host sample\n", k35 ? "K35" : "OTA", ns);
		mf20::MF20Filter f; f.setMode(mode);
		double ns1 = timeIt(N, [&] { for (int i = 0; i < N; i++) sink += probe_mf20_filter(f, x[i & M], 0.0491f, 0.7f).lp; });
		printf("MF-20 %s one filter call: %.1f ns\n", k35 ? "K35" : "OTA", ns1);
	}

	for (int os : {2, 4, 8}) {
		mf20::SoftCore l, r;
		mf20::SoftParams sp;
		sp.oversample = os;
		for (auto* c : {&l, &r}) { c->setSampleRate(48000.f); c->setParams(sp); c->reset(); }
		const float gLp = l.cutoffToG(1000.f), gHp = l.cutoffToG(120.f);
		const float kLp = mf20::softKnobToK(0.9f, false, sp), kHp = 0.f;
		float o[2];
		auto probe = os == 4 ? probe_soft_voice_os4 : os == 8 ? probe_soft_voice_os8 : probe_soft_voice;
		for (int i = 0; i < 100000; i++) probe(l, r, x[i & M], x[(i + 7) & M], gHp, kHp, gLp, kLp, o);
		double ns = timeIt(N, [&] { for (int i = 0; i < N; i++) { probe(l, r, x[i & M], x[(i + 7) & M], gHp, kHp, gLp, kLp, o); sink += o[0]; } });
		printf("MF-20 SoftCore stereo voice (%dx, HP->LP, k=%.3f): %.1f ns/host sample\n", os, kLp, ns);
	}

	for (int mask : std::initializer_list<int>{wasp::kOutLp, wasp::kOutLp | wasp::kOutBp | wasp::kOutHp | wasp::kOutMix}) {
		wasp::VoiceEngine eng;
		eng.setSampleRate(48000.f);
		eng.l.filt.setMode(wasp::kBritish);
		eng.r.filt.setMode(wasp::kBritish);
		const float fcInt = 1000.f * wasp::kBritish.wcComp;
		eng.gTarget = std::tan(3.14159265f * fcInt / eng.fsInt);
		const float wci = 6.2831853f * fcInt;
		eng.kC2Target = 27e3f * 100e-12f * wci - wasp::kBritish.kR2 * wci / (6.2831853f * 80000.f);
		auto h1 = wasp::computeH1(0.5f, eng.fsInt);
		eng.beta0Target = h1.beta0; eng.beta1Target = h1.beta1; eng.alpha1Target = h1.alpha1;
		eng.gSlew.reset(eng.gTarget); eng.kC2Slew.reset(eng.kC2Target);
		eng.beta0Slew.reset(h1.beta0); eng.beta1Slew.reset(h1.beta1); eng.alpha1Slew.reset(h1.alpha1);
		eng.driveSlew.reset(eng.driveTarget = 1.f);
		float o[2];
		for (int i = 0; i < 100000; i++) probe_vespid_voice(eng, x[i & M], x[(i + 7) & M], mask, 0.f, 2.5f, o);
		double ns = timeIt(N, [&] { for (int i = 0; i < N; i++) { probe_vespid_voice(eng, x[i & M], x[(i + 7) & M], mask, 0.f, 2.5f, o); sink += o[0]; } });
		printf("Vespid stereo voice, 4x oversampled, mask=%d: %.1f ns/host sample\n", mask, ns);
	}
	printf("(sink %g)\n", sink);
}
#endif
