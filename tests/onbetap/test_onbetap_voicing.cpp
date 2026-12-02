/**
 * test_onbetap_voicing.cpp — src/onbetap/voicing.hpp (JSON + menu mapping)
 *
 *   g++ -std=c++20 -O2 -I../src -o test_onbetap_voicing test_onbetap_voicing.cpp && ./test_onbetap_voicing
 */
#include "../../src/onbetap/voicing.hpp"
#include <cstdio>
#include <initializer_list>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static void test_json_mapping() {
	const int v0 = 0, v1 = 1, v2 = 2, vneg = -1;
	// Absent key = a patch from before the voicings: classic.
	CHECK(!onbetap::voicingFromJson(nullptr));
	CHECK(!onbetap::voicingFromJson(&v0));
	CHECK(onbetap::voicingFromJson(&v1));
	CHECK(!onbetap::voicingFromJson(&v2));
	CHECK(!onbetap::voicingFromJson(&vneg));
	CHECK(onbetap::voicingToJson(true) == 1);
	CHECK(onbetap::voicingToJson(false) == 0);
	for (bool isNew : {false, true}) {
		int v = onbetap::voicingToJson(isNew);
		CHECK(onbetap::voicingFromJson(&v) == isNew);
	}
}

static void test_menu_mapping() {
	// Menu order: "New", "Classic".
	CHECK(onbetap::voicingToMenuIndex(true) == 0);
	CHECK(onbetap::voicingToMenuIndex(false) == 1);
	CHECK(onbetap::voicingFromMenuIndex(0));
	CHECK(!onbetap::voicingFromMenuIndex(1));
	CHECK(onbetap::kDefaultVoicingNew);
}

int main() {
	test_json_mapping();
	test_menu_mapping();
	if (failures) {
		std::printf("test_onbetap_voicing: %d FAILED\n", failures);
		return 1;
	}
	std::printf("test_onbetap_voicing: all passed\n");
	return 0;
}
