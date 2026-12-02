#pragma once
// MF-20 filter revisions and their saved-patch (JSON) mapping. Pure and
// Rack-free so the tests can cover it without the Rack SDK.

namespace mf20 {

// The values are the saved `_filterMode` numbers. 0 and 1 are the two
// original models (so existing patches open on the same filter); 2 and 3
// run the SoftCore filter, without and with its Dirty character.
enum class Revision { OTAClassic = 0, K35Classic = 1, OTA = 2, K35 = 3 };

inline constexpr Revision kDefaultRevision = Revision::OTA;
inline constexpr bool kDefaultLimit = true;

inline constexpr bool isSoftRevision(Revision r) { return r == Revision::OTA || r == Revision::K35; }

inline int revisionToJson(Revision r) { return (int)r; }

// Unknown values load as OTA classic, like a missing key.
inline Revision revisionFromJson(int v) {
	return (v >= 0 && v <= 3) ? (Revision)v : Revision::OTAClassic;
}

// `v` is the stored value, or null when the key is absent (patches from
// before the revisions existed: OTA classic).
inline Revision revisionFromJsonOptional(const int* v) {
	return v ? revisionFromJson(*v) : Revision::OTAClassic;
}

// `_limit`: absent means on.
inline bool limitFromJsonOptional(const int* v) { return v ? *v != 0 : kDefaultLimit; }

// Menu order: OTA, Korg35, OTA classic, Korg35 classic.
inline Revision revisionFromMenuIndex(int i) {
	switch (i) {
		case 0: return Revision::OTA;
		case 1: return Revision::K35;
		case 3: return Revision::K35Classic;
		default: return Revision::OTAClassic;
	}
}

inline int revisionToMenuIndex(Revision r) {
	switch (r) {
		case Revision::OTA: return 0;
		case Revision::K35: return 1;
		case Revision::OTAClassic: return 2;
		default: return 3;
	}
}

// Quality of the new revisions (`_quality`): the internal rate of the filter
// core and whether the output saturator is anti-aliased. Absent or unknown
// loads as Standard.
enum class Quality { Standard = 0, High = 1, Ultra = 2 };

inline constexpr Quality kDefaultQuality = Quality::Standard;

inline int qualityToJson(Quality q) { return (int)q; }

inline Quality qualityFromJsonOptional(const int* v) {
	return (v && *v >= 0 && *v <= 2) ? (Quality)*v : kDefaultQuality;
}

inline int qualityOversample(Quality q) {
	switch (q) {
		case Quality::High: return 4;
		case Quality::Ultra: return 8;
		default: return 2;
	}
}

inline bool qualityAdaa(Quality q) { return q != Quality::Standard; }

} // namespace mf20
