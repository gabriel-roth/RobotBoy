/**
 * test_vespid_voicing.cpp — src/vespid/voicing.hpp (Character mapping)
 *
 *   g++ -std=c++20 -O2 -I../src -o test_vespid_voicing test_vespid_voicing.cpp && ./test_vespid_voicing
 */
#include "../../src/vespid/voicing.hpp"
#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

using wasp::Character;

static void test_json_mapping() {
	const int v0 = 0, v1 = 1, v2 = 2, vneg = -1;
	CHECK(wasp::characterFromJson(true, nullptr) == Character::GermanClassic);
	CHECK(wasp::characterFromJson(false, nullptr) == Character::BritishClassic);
	CHECK(wasp::characterFromJson(true, &v0) == Character::GermanClassic);
	CHECK(wasp::characterFromJson(false, &v0) == Character::BritishClassic);
	CHECK(wasp::characterFromJson(true, &v1) == Character::German);
	CHECK(wasp::characterFromJson(false, &v1) == Character::British);
	CHECK(wasp::characterFromJson(true, &v2) == Character::GermanClassic);
	CHECK(wasp::characterFromJson(false, &vneg) == Character::BritishClassic);
	// round trip through the (german, voicing) pair
	for (int i = 0; i < 4; i++) {
		Character c = Character(i);
		int v = wasp::voicingToJson(c);
		CHECK(wasp::characterFromJson(wasp::isGerman(c), &v) == c);
	}
	CHECK(wasp::voicingToJson(Character::British) == 1);
	CHECK(wasp::voicingToJson(Character::GermanClassic) == 0);
}

// Legacy patches: older keys ("doepfer", "screaming") are folded into the
// "german" flag by Vespid::dataFromJson; none carries "voicing", so each
// lands on the classic voicing of the right character.
static void test_legacy_patches_open_classic() {
	CHECK(wasp::characterFromJson(false, nullptr) == Character::BritishClassic);
	CHECK(wasp::characterFromJson(true, nullptr) == Character::GermanClassic);
	CHECK(wasp::isClassic(wasp::characterFromJson(false, nullptr)));
	CHECK(wasp::isClassic(wasp::characterFromJson(true, nullptr)));
	CHECK(wasp::isGerman(wasp::characterFromJson(true, nullptr)));
	CHECK(!wasp::isGerman(wasp::characterFromJson(false, nullptr)));
}

static void test_menu_roundtrip() {
	for (int i = 0; i < 4; i++)
		CHECK(wasp::characterToMenuIndex(wasp::characterFromMenuIndex(i)) == i);
	CHECK(wasp::characterFromMenuIndex(0) == Character::British);
	CHECK(wasp::characterFromMenuIndex(1) == Character::German);
	CHECK(wasp::characterFromMenuIndex(2) == Character::BritishClassic);
	CHECK(wasp::characterFromMenuIndex(3) == Character::GermanClassic);
	CHECK(wasp::characterFromMenuIndex(77) == Character::British);
}

static void test_flags() {
	CHECK(!wasp::isClassic(Character::British));
	CHECK(!wasp::isClassic(Character::German));
	CHECK(wasp::isClassic(Character::BritishClassic));
	CHECK(wasp::isClassic(Character::GermanClassic));
	CHECK(!wasp::isGerman(Character::British));
	CHECK(wasp::isGerman(Character::German));
	CHECK(!wasp::isGerman(Character::BritishClassic));
	CHECK(wasp::isGerman(Character::GermanClassic));
}

static void test_mode_for() {
	CHECK(&wasp::modeFor(Character::BritishClassic) == &wasp::kBritish);
	CHECK(&wasp::modeFor(Character::GermanClassic) == &wasp::kGerman);
	CHECK(&wasp::modeFor(Character::British) == &wasp::kBritishNew);
	CHECK(&wasp::modeFor(Character::German) == &wasp::kGermanNew);
	CHECK(wasp::fPoleFor(Character::BritishClassic) == wasp::kFPoleBritish);
	CHECK(wasp::fPoleFor(Character::GermanClassic) == wasp::kFPoleGerman);
	CHECK(wasp::fPoleFor(Character::British) == wasp::kFPoleBritishNew);
	CHECK(wasp::fPoleFor(Character::German) == wasp::kFPoleGermanNew);
}

int main() {
	test_json_mapping();
	test_legacy_patches_open_classic();
	test_menu_roundtrip();
	test_flags();
	test_mode_for();
	if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
	std::printf("all voicing tests passed\n");
	return 0;
}
