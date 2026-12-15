// Descartes (Robot Boy): drum machine fills. Each rule rewrites the end of a
// bar from the pattern already playing (tools/descartes/fills_machine.py).
// Pure functions, Rack-free, no allocation; Transport decides when one plays
// and times its hits.
#pragma once

#include "DescartesEngine.hpp"

namespace descartes {

// Sparsest to busiest, the TYPE knob's order after Random
enum FillKind {
	kFillCut,
	kFillSwap,
	kFillThrees,
	kFillRepeat,
	kFillRush,
	kFillEcho,
	kFillGaps,
	kFillRatchet,
	kFillRoll,
	kFillDouble,
	kFillBuild,
	kNumFillKinds
};
extern const char* const kFillNames[kNumFillKinds];

// A bar in units of a sixth of a 32nd, two to a 24 PPQN tick: fine enough for
// three and four hits to a sixteenth, evenly.
constexpr int kUnitsPerStep = 6;
constexpr int kUnitsPer16th = 12;
constexpr int kUnitsPerBeat = 48;
constexpr int kUnitsPerBar = 192;

// One byte a unit, StepOutput's trigger and accent bits
struct FillPattern {
	uint8_t triggers[kUnitsPerBar] = {};
	uint8_t accents[kUnitsPerBar] = {};
};

// The bar as played without a fill. `sixteenths`: the clock never reaches the
// odd 32nds (4 PPQN), so leave them out.
void fillSource(const Preview& bar, bool sixteenths, FillPattern& out);
// Rewrites the last `beats` (1-4) of the bar in `g` as a fill
void buildFill(int kind, int beats, FillPattern& g);

}  // namespace descartes
