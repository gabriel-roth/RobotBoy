// Copyright 2011 Emilie Gillet.
//
// Author: Emilie Gillet (emilie.o.gillet@gmail.com)
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
// -----------------------------------------------------------------------------
// Descartes (Robot Boy) test oracle: grids/pattern_generator.{h,cc} and
// avrlib/random.h, avrlib/op.h (portable versions), transcribed as closely as
// C++ allows. Changes: static members become instance members, PROGMEM reads
// become plain reads, EEPROM settings and factory testing are dropped. Options
// are fixed to what Descartes uses: no swing, no output clock. See
// src/descartes/NOTICE.md.

#pragma once

#include <cstdint>
#include <cstring>

#include "descartes/GridsResources.hpp"

namespace firmware_ref {

using descartes::grids::drum_map;
using descartes::grids::lut_res_euclidean;

// avrlib/op.h, portable versions.
static inline uint8_t U8Mix(uint8_t a, uint8_t b, uint8_t balance) {
  return (a * (255 - balance) + b * balance) >> 8;
}

static inline uint8_t U8U8MulShift8(uint8_t a, uint8_t b) {
  return a * b >> 8;
}

static inline uint16_t U8U8Mul(uint8_t a, uint8_t b) {
  return a * b;
}

// avrlib/random.h, with instance state.
class Random {
 public:
  void Update() {
    // Galois LFSR with feedback polynomial = x^16 + x^14 + x^13 + x^11.
    // Period: 65535.
    rng_state_ = (rng_state_ >> 1) ^ (-(rng_state_ & 1) & 0xb400);
  }

  inline uint16_t state() { return rng_state_; }

  inline void Seed(uint16_t seed) {
    rng_state_ = seed;
  }

  inline uint8_t state_msb() {
    return static_cast<uint8_t>(rng_state_ >> 8);
  }

  inline uint8_t GetByte() {
    Update();
    return state_msb();
  }

 private:
  uint16_t rng_state_ = 0x21;
};

const uint8_t kNumParts = 3;
const uint8_t kPulsesPerStep = 3;  // 24 ppqn ; 8 steps per quarter note.
const uint8_t kStepsPerPattern = 32;

struct DrumsSettings {
  uint8_t x;
  uint8_t y;
  uint8_t randomness;
};

struct PatternGeneratorSettings {
  union Options {
    DrumsSettings drums;
    uint8_t euclidean_length[kNumParts];
  } options;
  uint8_t density[kNumParts];
};

enum OutputMode {
  OUTPUT_MODE_EUCLIDEAN,
  OUTPUT_MODE_DRUMS
};

enum OutputBits {
  OUTPUT_BIT_COMMON = 0x08,
  OUTPUT_BIT_CLOCK = 0x10,
  OUTPUT_BIT_RESET = 0x20
};

struct Options {
  OutputMode output_mode = OUTPUT_MODE_DRUMS;
  bool output_clock = false;
  bool swing = false;
};

class PatternGenerator {
 public:
  void Seed(uint16_t seed) { Random_.Seed(seed); }

  inline void Reset() {
    step_ = 0;
    pulse_ = 0;
    memset(euclidean_step_, 0, sizeof(euclidean_step_));
  }

  inline void TickClock(uint8_t num_pulses) {
    Evaluate();
    beat_ = (step_ & 0x7) == 0;
    first_beat_ = step_ == 0;

    pulse_ += num_pulses;

    // Wrap into ppqn steps.
    while (pulse_ >= kPulsesPerStep) {
      pulse_ -= kPulsesPerStep;
      if (!(step_ & 1)) {
        for (uint8_t i = 0; i < kNumParts; ++i) {
          ++euclidean_step_[i];
        }
      }
      ++step_;
    }

    // Wrap into step sequence steps.
    if (step_ >= kStepsPerPattern) {
      step_ -= kStepsPerPattern;
    }
  }

  inline uint8_t state() { return state_; }
  inline uint8_t step() { return step_; }
  inline uint8_t pulse() { return pulse_; }

  inline bool output_clock() { return options_.output_clock; }
  void set_output_mode(uint8_t value) {
    options_.output_mode = static_cast<OutputMode>(value);
  }

  inline PatternGeneratorSettings* mutable_settings() {
    return &settings_;
  }

 private:
  uint8_t ReadDrumMap(uint8_t step, uint8_t instrument, uint8_t x, uint8_t y) {
    uint8_t i = x >> 6;
    uint8_t j = y >> 6;
    const uint8_t* a_map = drum_map[i][j];
    const uint8_t* b_map = drum_map[i + 1][j];
    const uint8_t* c_map = drum_map[i][j + 1];
    const uint8_t* d_map = drum_map[i + 1][j + 1];
    uint8_t offset = (instrument * kStepsPerPattern) + step;
    uint8_t a = a_map[offset];
    uint8_t b = b_map[offset];
    uint8_t c = c_map[offset];
    uint8_t d = d_map[offset];
    return U8Mix(U8Mix(a, b, x << 2), U8Mix(c, d, x << 2), y << 2);
  }

  void EvaluateDrums() {
    // At the beginning of a pattern, decide on perturbation levels.
    if (step_ == 0) {
      for (uint8_t i = 0; i < kNumParts; ++i) {
        uint8_t randomness = options_.swing
            ? 0 : settings_.options.drums.randomness >> 2;
        part_perturbation_[i] = U8U8MulShift8(Random_.GetByte(), randomness);
      }
    }

    uint8_t instrument_mask = 1;
    uint8_t x = settings_.options.drums.x;
    uint8_t y = settings_.options.drums.y;
    uint8_t accent_bits = 0;
    for (uint8_t i = 0; i < kNumParts; ++i) {
      uint8_t level = ReadDrumMap(step_, i, x, y);
      if (level < 255 - part_perturbation_[i]) {
        level += part_perturbation_[i];
      } else {
        // The sequencer from Anushri uses a weird clipping rule here. Comment
        // this line to reproduce its behavior.
        level = 255;
      }
      uint8_t threshold = ~settings_.density[i];
      if (level > threshold) {
        if (level > 192) {
          accent_bits |= instrument_mask;
        }
        state_ |= instrument_mask;
      }
      instrument_mask <<= 1;
    }
    if (output_clock()) {
      state_ |= accent_bits ? OUTPUT_BIT_COMMON : 0;
      state_ |= step_ == 0 ? OUTPUT_BIT_RESET : 0;
    } else {
      state_ |= accent_bits << 3;
    }
  }

  void EvaluateEuclidean() {
    // Refresh only on sixteenth notes.
    if (step_ & 1) {
      return;
    }

    // Euclidean pattern generation
    uint8_t instrument_mask = 1;
    uint8_t reset_bits = 0;
    for (uint8_t i = 0; i < kNumParts; ++i) {
      uint8_t length = (settings_.options.euclidean_length[i] >> 3) + 1;
      uint8_t density = settings_.density[i] >> 3;
      uint16_t address = U8U8Mul(length - 1, 32) + density;
      while (euclidean_step_[i] >= length) {
        euclidean_step_[i] -= length;
      }
      uint32_t step_mask = 1L << static_cast<uint32_t>(euclidean_step_[i]);
      uint32_t pattern_bits = lut_res_euclidean[address];
      if (pattern_bits & step_mask) {
        state_ |= instrument_mask;
      }
      if (euclidean_step_[i] == 0) {
        reset_bits |= instrument_mask;
      }
      instrument_mask <<= 1;
    }

    if (output_clock()) {
      state_ |= reset_bits ? OUTPUT_BIT_COMMON : 0;
      state_ |= (reset_bits == 0x07) ? OUTPUT_BIT_RESET : 0;
    } else {
      state_ |= reset_bits << 3;
    }
  }

  void Evaluate() {
    state_ = 0;
    pulse_duration_counter_ = 0;

    Random_.Update();
    // Highest bits: clock and random bit.
    state_ |= 0x40;
    state_ |= Random_.state() & 0x80;

    if (output_clock()) {
      state_ |= OUTPUT_BIT_CLOCK;
    }

    // Refresh only at step changes.
    if (pulse_ != 0) {
      return;
    }

    if (options_.output_mode == OUTPUT_MODE_EUCLIDEAN) {
      EvaluateEuclidean();
    } else {
      EvaluateDrums();
    }
  }

  Random Random_;
  Options options_;

  uint8_t pulse_ = 0;
  uint8_t step_ = 0;
  uint8_t euclidean_step_[kNumParts] = {};
  bool first_beat_ = false;
  bool beat_ = false;

  uint8_t state_ = 0;
  uint8_t part_perturbation_[kNumParts] = {};

  uint8_t pulse_duration_counter_ = 0;

  PatternGeneratorSettings settings_ = {};
};

}  // namespace firmware_ref
