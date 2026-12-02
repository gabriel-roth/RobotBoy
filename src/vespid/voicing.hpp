#pragma once
// voicing.hpp — Vespid Character (voicing) mapping. Rack-free.
//
// Classic characters reproduce the original voicings bit-for-bit; the new
// ones carry their own ModeConfig and fPole so they can be tuned separately.

#include "WaspFilter.hpp"

namespace wasp {

enum class Character { British = 0, German = 1, BritishClassic = 2, GermanClassic = 3 };

// Inverter bandwidth (Hz) feeding the kC2eff self-oscillation term.
// German 50 kHz: eager self-oscillation. British 60 kHz: its free-run
// threshold sits at ~55-60 kHz (fitted_constants.md), so 60 keeps the
// no-self-oscillation promise.
constexpr float kFPoleGerman = 50000.f;
constexpr float kFPoleBritish = 60000.f;
constexpr float kFPoleGermanNew = 50000.f;
constexpr float kFPoleBritishNew = 60000.f;

inline bool isClassic(Character c) { return c == Character::BritishClassic || c == Character::GermanClassic; }
inline bool isGerman(Character c) { return c == Character::German || c == Character::GermanClassic; }

// JSON "voicing": 0 = classic, 1 = new; British/German comes from "german".
// nullptr (key absent: a pre-voicing patch) or any other value = classic.
inline Character characterFromJson(bool german, const int* voicing) {
	bool isNew = voicing && *voicing == 1;
	if (isNew)
		return german ? Character::German : Character::British;
	return german ? Character::GermanClassic : Character::BritishClassic;
}

inline int voicingToJson(Character c) { return isClassic(c) ? 0 : 1; }

// Menu order: British, German, British classic, German classic (= enum order).
inline int characterToMenuIndex(Character c) { return int(c); }
inline Character characterFromMenuIndex(int i) {
	return (i >= 0 && i <= 3) ? Character(i) : Character::British;
}

inline const ModeConfig& modeFor(Character c) {
	switch (c) {
		case Character::British: return kBritishNew;
		case Character::German: return kGermanNew;
		case Character::BritishClassic: return kBritish;
		default: return kGerman;
	}
}

inline float fPoleFor(Character c) {
	switch (c) {
		case Character::British: return kFPoleBritishNew;
		case Character::German: return kFPoleGermanNew;
		case Character::BritishClassic: return kFPoleBritish;
		default: return kFPoleGerman;
	}
}

} // namespace wasp
