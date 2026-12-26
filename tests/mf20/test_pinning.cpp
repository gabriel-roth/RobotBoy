/**
 * test_pinning.cpp: bit-exact pins for the MF20Filter OTA and K35 cores.
 *
 * FNV-1a over the float bits of a 1 s render (seeded noise + 220 Hz saw, +-5 V)
 * through processVCVG, for every combination of mode x res x drive x g.
 * Hashes were captured on unmodified code; any change to the core's numerics
 * in these modes fails here. Define PIN_CAPTURE to print a fresh table.
 */

#include "../pinned.hpp"
#include "../../src/mf20/MF20Filter.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static int g_failures = 0;

static std::uint64_t fnv1aFloats(const std::vector<float>& v) {
	std::uint64_t h = 14695981039346656037ull;
	for (float f : v) {
		std::uint32_t bits;
		std::memcpy(&bits, &f, sizeof(bits));
		for (int b = 0; b < 4; ++b) {
			h ^= static_cast<std::uint64_t>((bits >> (b * 8)) & 0xFFu);
			h *= 1099511628211ull;
		}
	}
	return h;
}

// Input: half seeded white noise (LCG, no std distributions) + half 220 Hz
// saw, 48 kHz, 1 s, +-5 V peak.
static std::vector<float> makeInput() {
	std::vector<float> x(48000);
	std::uint32_t lcg = 0xC0FFEEu;
	for (int i = 0; i < 48000; ++i) {
		lcg = lcg * 1664525u + 1013904223u;
		float noise = static_cast<float>(lcg >> 8) * (1.f / 16777216.f) * 2.f - 1.f;
		float phase = std::fmod(220.f * static_cast<float>(i) / 48000.f, 1.f);
		float saw = 2.f * phase - 1.f;
		x[i] = 5.f * (0.5f * noise + 0.5f * saw);
	}
	return x;
}

struct Pin {
	int mode;           // 0 OTA, 1 K35
	float res, drive, g;
	std::uint64_t expected;
};

static std::uint64_t render(const Pin& p, const std::vector<float>& x) {
	mf20::MF20Filter f;
	f.setMode(p.mode ? mf20::MF20Filter::Mode::K35 : mf20::MF20Filter::Mode::OTA);
	f.setDriveCharacter(1.f / std::sqrt(p.drive), std::sqrt(p.drive));
	std::vector<float> out;
	out.reserve(x.size() * 3);
	for (float s : x) {
		auto o = f.processVCVG(s, p.g, p.res);
		out.push_back(o.lp);
		out.push_back(o.bp);
		out.push_back(o.hp);
	}
	return fnv1aFloats(out);
}

static const Pin kPins[] = {
	{0, 0, 1, 0.02, 0x77e050012c17712dull},
	{0, 0, 1, 0.2, 0x4b023ff5df0c6b16ull},
	{0, 0, 1, 1.5, 0xd536b2eab9409a06ull},
	{0, 0, 8, 0.02, 0x77e050012c17712dull},
	{0, 0, 8, 0.2, 0x4b023ff5df0c6b16ull},
	{0, 0, 8, 1.5, 0xd536b2eab9409a06ull},
	{0, 0.75, 1, 0.02, 0xe0da3ec055182ac8ull},
	{0, 0.75, 1, 0.2, 0xf686eca421d6203cull},
	{0, 0.75, 1, 1.5, 0xd7cfd49185bd0d85ull},
	{0, 0.75, 8, 0.02, 0xac65ef4c58b0117aull},
	{0, 0.75, 8, 0.2, 0xa725feafd198be3bull},
	{0, 0.75, 8, 1.5, 0x8758c1a8022729fdull},
	{0, 1.025, 1, 0.02, 0x1195b71846233d8bull},
	{0, 1.025, 1, 0.2, 0x636e39e4bc424fa0ull},
	{0, 1.025, 1, 1.5, 0xbeb7046f2f114630ull},
	{0, 1.025, 8, 0.02, 0xd640f486e36b4276ull},
	{0, 1.025, 8, 0.2, 0x07953a4add3ebd8full},
	{0, 1.025, 8, 1.5, 0x8c3439e9cfd3da7dull},
	{1, 0, 1, 0.02, 0xd588dce6d7549385ull},
	{1, 0, 1, 0.2, 0x196bfe7cf8f7864cull},
	{1, 0, 1, 1.5, 0x83c8eaf72dd2ced8ull},
	{1, 0, 8, 0.02, 0x456005520f635563ull},
	{1, 0, 8, 0.2, 0x8ebffd76a9875483ull},
	{1, 0, 8, 1.5, 0x75b1cc7f0a9bf329ull},
	{1, 0.75, 1, 0.02, 0x79ddb36c43c23369ull},
	{1, 0.75, 1, 0.2, 0x2fc5a64685404ebbull},
	{1, 0.75, 1, 1.5, 0x0001f69d081e0770ull},
	{1, 0.75, 8, 0.02, 0x3788c43ec0b876f5ull},
	{1, 0.75, 8, 0.2, 0x49da88e40b3335b4ull},
	{1, 0.75, 8, 1.5, 0xf1f30dfef04dda92ull},
	{1, 1.025, 1, 0.02, 0x02cfd7914031b55bull},
	{1, 1.025, 1, 0.2, 0xef37f5001bd4018eull},
	{1, 1.025, 1, 1.5, 0x586f6ad9d6ca3864ull},
	{1, 1.025, 8, 0.02, 0xa0379f33dc65561eull},
	{1, 1.025, 8, 0.2, 0xaa128e44d6967f39ull},
	{1, 1.025, 8, 1.5, 0xcc4089ef12b89161ull},
};

int main() {
#ifndef PIN_CAPTURE
	if (!kPinnedHashesApply) {
		std::printf("skipped: pinned hashes (Apple Silicon only)\n");
		return 0;
	}
#endif
	const std::vector<float> x = makeInput();
	for (const Pin& p : kPins) {
		std::uint64_t got = render(p, x);
		char name[96];
		std::snprintf(name, sizeof name, "%s res=%g drive=%g g=%g",
		              p.mode ? "K35" : "OTA", p.res, p.drive, p.g);
#ifdef PIN_CAPTURE
		std::printf("\t{%d, %g, %g, %g, 0x%016llxull},\n", p.mode, p.res, p.drive, p.g,
		            (unsigned long long)got);
#else
		if (got != p.expected) {
			std::printf("FAIL: %s got 0x%016llx expected 0x%016llx\n", name,
			            (unsigned long long)got, (unsigned long long)p.expected);
			++g_failures;
		}
#endif
	}
#ifndef PIN_CAPTURE
	std::printf("%s: %zu core pins\n", g_failures ? "FAIL" : "ok", sizeof(kPins) / sizeof(kPins[0]));
#endif
	return g_failures ? 1 : 0;
}
