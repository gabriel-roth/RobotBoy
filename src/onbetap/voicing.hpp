#pragma once
// voicing.hpp — Onbetap voicing (classic / new) JSON and menu mapping.
// Rack-free.
//
// Classic is the DSP Onbetap shipped with, kept bit-identical for old
// patches; new is the Filtomika-matched voicing. New instances get new.

namespace onbetap {

constexpr bool kDefaultVoicingNew = true;

// JSON "voicing": 0 = classic, 1 = new. nullptr (key absent: a patch from
// before the voicings) or any other value = classic.
inline bool voicingFromJson(const int* voicing) { return voicing && *voicing == 1; }
inline int voicingToJson(bool isNew) { return isNew ? 1 : 0; }

// Menu order: "New", "Classic".
inline int voicingToMenuIndex(bool isNew) { return isNew ? 0 : 1; }
inline bool voicingFromMenuIndex(int i) { return i == 0; }

} // namespace onbetap
