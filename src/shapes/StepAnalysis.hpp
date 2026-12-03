#pragma once
#include "StepDetector.hpp"
#include "StepSequence.hpp"

namespace shapes {

// Steps the expansion can produce before it stops
constexpr int kMaxExpanded = 1024;

// The source's clock grid, fitted as pairs of steps: an on-beat step lasting
// swing of the pair, then an off-beat step lasting the rest.
struct GridFit {
	bool found = false;
	double stepSeconds = 0;  // half the pair
	double swing = 0.5;  // 0.5 straight, up to 0.75
	double origin = 0;  // time of an on-beat
};

// Grid step index nearest t: even indices are on-beats
long gridIndex(const GridFit& g, double t);

// Fits the grid the event times sit on. endTime is when recording stopped.
GridFit fitGrid(const EventLog& log, double endTime);

enum class AnalysisStatus { Ok, NoClock, NotStepped };

// Result of analysing a recording. Large: the caller preallocates it.
struct Analysis {
	AnalysisStatus status = AnalysisStatus::NotStepped;
	GridFit grid;
	StepSequence trimmed;  // one loop cycle, or everything when no loop was found
	StepSequence untrimmed;  // all expanded steps
	StepSequence raw;  // one step per event, measured durations
	int loopLength = 0;  // 0: no loop found
	int loopStart = 0;  // the expanded step where the repeats begin
	bool truncated = false;  // a cap cut steps of trimmed

	// Expanded steps, before trimming and the kMaxSteps cap
	int expandedCount = 0;
	float expandedValues[kMaxExpanded] = {};
	float expandedDurations[kMaxExpanded] = {};
};

// Turns a recording into step sequences. Runs off the audio thread; allocates nothing.
void analyze(const EventLog& log, double endTime, Analysis& out);

// Shortest repeat in v: returns its length L and sets start to where it
// begins, or returns 0. See the definition for the rules.
int findLoop(const float* v, int n, int& start);

}  // namespace shapes
