// Copyright 2012 Emilie Gillet.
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
// Descartes (Robot Boy): the Grids drum map and Euclidean table
// (grids/resources.h, grids/pattern_generator.cc). See NOTICE.md.

#pragma once

#include <cstdint>

namespace descartes {
namespace grids {

// drum_map[i][j]: the node at map column i (X), row j (Y); each node is
// 3 parts x 32 steps of levels.
extern const uint8_t* const drum_map[5][5];
// Euclidean patterns: (length - 1) * 32 + density, bit n = step n.
extern const uint32_t lut_res_euclidean[1024];

}  // namespace grids
}  // namespace descartes
