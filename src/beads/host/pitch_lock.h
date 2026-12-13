// Particules' "Lock pitch" quantizer, hooked into Beads through
// beads::PitchLock: it snaps each grain's pitch (in semitones, after the
// knob, CV and randomization are combined) to the nearest allowed interval.
//
// Modes: Off, Octaves, Octaves + 5ths, then five 12-tone scales, which are
// taken relative to a root (0 = C). A grain at 0 semitones plays the
// recording at its own pitch, which counts as C.
//
// A Cuckoo beside Particules can narrow a mode to a chord: a few of the
// mode's notes, picked by a seed and voiced over a window of semitones.

#pragma once

#include <cmath>
#include <cstdint>

#include "beads/dsp/granular_player.h"

namespace robotboy_beads {

enum PitchLockMode {
  kPitchOff = 0,
  kPitchOctaves,
  kPitchOctavesFifths,
  kPitchChromatic,
  kPitchMajor,
  kPitchMinor,
  kPitchMajorPentatonic,
  kPitchMinorPentatonic,
};

// A scale mode's degrees in semitones above the root, without the unison
// and ending with the octave (12). nullptr (count 0) for the other modes.
inline const int* ScaleSemitones(int mode, uint32_t* count) {
  static const int kChromatic[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  static const int kMajor[] = {2, 4, 5, 7, 9, 11, 12};
  static const int kMinor[] = {2, 3, 5, 7, 8, 10, 12};
  static const int kMajorPentatonic[] = {2, 4, 7, 9, 12};
  static const int kMinorPentatonic[] = {3, 5, 7, 10, 12};
  switch (mode) {
    case kPitchChromatic: *count = 12; return kChromatic;
    case kPitchMajor: *count = 7; return kMajor;
    case kPitchMinor: *count = 7; return kMinor;
    case kPitchMajorPentatonic: *count = 5; return kMajorPentatonic;
    case kPitchMinorPentatonic: *count = 5; return kMinorPentatonic;
    default: *count = 0; return nullptr;
  }
}

class ScalePitchLock : public beads::PitchLock {
 public:
  void Set(int mode, int root) {
    mode_ = mode;
    root_ = ((root % 12) + 12) % 12;
    chord_count_ = 0;
    for (bool& a : allowed_) a = false;
    allowed_[0] = true;
    if (mode == kPitchOctavesFifths) {
      allowed_[7] = true;
    } else if (mode >= kPitchChromatic) {
      uint32_t count = 0;
      const int* degrees = ScaleSemitones(mode, &count);
      for (uint32_t i = 0; degrees && i < count; ++i) {
        allowed_[degrees[i] % 12] = true;
      }
    }
  }

  // Narrows the mode set by Set() to a chord: kChordSize of its pitch
  // classes (fewer if it has fewer), picked by seed, at every octave inside
  // [lo, hi] semitones. A window holding none of them gets the one nearest
  // its middle. Call after Set(); Set() clears it.
  static constexpr int kChordSize = 3;
  void SetChord(uint32_t seed, int lo, int hi) {
    chord_count_ = 0;
    if (mode_ == kPitchOff) return;
    // The mode's pitch classes, then a shuffle by seed (splitmix32-ish)
    int classes[12];
    int n = 0;
    for (int pc = 0; pc < 12; ++pc) {
      if (allowed_[(pc - Root() + 12) % 12]) classes[n++] = pc;
    }
    uint32_t x = seed;
    auto next = [&x]() {
      x += 0x9e3779b9u;
      uint32_t z = x;
      z = (z ^ (z >> 16)) * 0x85ebca6bu;
      z = (z ^ (z >> 13)) * 0xc2b2ae35u;
      return z ^ (z >> 16);
    };
    for (int i = n - 1; i > 0; --i) {
      const int j = int(next() % uint32_t(i + 1));
      const int t = classes[i];
      classes[i] = classes[j];
      classes[j] = t;
    }
    bool chosen[12] = {false};
    for (int i = 0; i < n && i < kChordSize; ++i) chosen[classes[i]] = true;
    if (hi < lo) hi = lo;
    if (lo < kChordMin) lo = kChordMin;
    if (hi > kChordMax) hi = kChordMax;
    for (int note = lo; note <= hi; ++note) {
      if (chosen[((note % 12) + 12) % 12]) chord_[chord_count_++] = note;
    }
    if (chord_count_ == 0) {
      const float mid = 0.5f * float(lo + hi);
      int best = 0;
      float best_distance = 1e9f;
      for (int note = kChordMin; note <= kChordMax; ++note) {
        if (!chosen[((note % 12) + 12) % 12]) continue;
        const float distance = std::fabs(float(note) - mid);
        if (distance < best_distance) {
          best_distance = distance;
          best = note;
        }
      }
      chord_[chord_count_++] = best;
    }
  }

  void ClearChord() { chord_count_ = 0; }

  // For a readout: the chord's sounding pitch classes as bits (bit 0 = C),
  // 0 without a chord, and the lowest note's pitch class in *lowest.
  uint16_t ChordClasses(int* lowest) const {
    uint16_t mask = 0;
    for (int i = 0; i < chord_count_; ++i) mask |= uint16_t(1u << (((chord_[i] % 12) + 12) % 12));
    *lowest = chord_count_ ? ((chord_[0] % 12) + 12) % 12 : 0;
    return mask;
  }

  // Octaves and Octaves + 5ths always refer to the recording's own pitch;
  // only the scale modes use the root.
  bool active() const { return mode_ != kPitchOff; }

  const beads::PitchLock* hook() const { return active() ? this : nullptr; }

  float Quantize(float semitones) const override {
    if (!std::isfinite(semitones)) return 0.0f;
    if (chord_count_ > 0) {
      // The nearest chord note (ties go downward)
      float best = float(chord_[0]);
      for (int i = 1; i < chord_count_; ++i) {
        if (std::fabs(float(chord_[i]) - semitones) < std::fabs(best - semitones)) {
          best = float(chord_[i]);
        }
      }
      return best;
    }
    const int root = Root();
    // The nearest allowed value is within 12 semitones; scan both ways from
    // the rounded pitch and keep the closest (ties go downward).
    const int center = int(std::lround(semitones));
    float best = float(center);
    float best_distance = 1e9f;
    for (int offset = -12; offset <= 12; ++offset) {
      const int candidate = center + offset;
      const int degree = (((candidate - root) % 12) + 12) % 12;
      if (!allowed_[degree]) continue;
      const float distance = std::fabs(float(candidate) - semitones);
      if (distance < best_distance) {
        best_distance = distance;
        best = float(candidate);
      }
    }
    return best;
  }

 private:
  static constexpr int kChordMin = -48, kChordMax = 48;
  int Root() const { return mode_ >= kPitchChromatic ? root_ : 0; }

  int mode_ = kPitchOff;
  int root_ = 0;
  bool allowed_[12] = {true};
  int chord_[kChordMax - kChordMin + 1] = {};
  int chord_count_ = 0;
};

}  // namespace robotboy_beads
