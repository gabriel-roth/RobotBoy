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

// The fills FREEZE holds: the main one's, and each channel's own part of the
// one it was frozen in. Saved with the patch.
struct FrozenFills {
	int start = -1;   // unit; -1 = none
	int kind = 0;
	FillPattern fill;
	int channelStart[kNumChannels] = {-1, -1, -1, -1, -1, -1, -1};
	FillPattern channels;
};

// This bar with its fill
struct FillView {
	int start = -1;      // `bar` is what plays from this unit on; -1 = no fill
	int fillStart = -1;  // the fill's own; -1 = only frozen channels have one
	int kind = -1;
	FillPattern bar;
};

// One sample's inputs
struct TransportIn {
	bool clockRise = false, clockFall = false;
	bool resetRise = false;
	bool clockPatched = true;  // false: the internal clock runs
	bool run = true;           // false: no clock, internal or external, steps
	float bpm = 120.f;         // internal clock
	float swing = 0.f;         // 0-1
};

// The bar as played without a fill. `sixteenths`: the clock never reaches the
// odd 32nds (4 PPQN), so leave them out.
void fillSource(const Preview& bar, bool sixteenths, FillPattern& out);
// Rewrites the last `beats` (1-4) of the bar in `g` as a fill
void buildFill(int kind, int beats, FillPattern& g);

}  // namespace descartes
