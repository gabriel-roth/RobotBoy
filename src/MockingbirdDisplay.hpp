#pragma once
#include "plugin.hpp"
#include "MockingbirdChick.hpp"
#include "ShapeGenerator.hpp"
#include "shapes/StepSequence.hpp"
#include "shapes/StepView.hpp"

#include <cstdint>
#include <string>

// Mockingbird's display (MockingbirdDisplay.cpp) and what it reads from the module

enum class ClockSource { Trigger, Clock, Detect };

// Footer characters a message can use
static constexpr size_t kMessageChars = 24;

// What the display and the history read, written by the audio thread
struct MockingbirdSnapshot {
	shapes::StepSequence seq;
	uint32_t serial = 0;  // changeSerial when published
	uint32_t sourcesSerial = 0;
	int playhead = 0;
	int selection = 0;
	// Chick cursors on the steps they edit (-1 none), how many Chicks are
	// attached, and the latest Chick edit for the readout
	int cursorSteps[chick::kCursors] = {};
	int chickCount = 0;
	uint32_t chickEditSerial = 0;
	int chickEditCursor = -1;
	shapes::EditMode editMode = shapes::EditMode::Chromatic;
	ClockSource clockSource = ClockSource::Detect;  // the default; the module browser preview shows it
	int length = 0;  // steps played (1..count), 0 when empty
	int direction = 0;  // shapes::Direction after DIR CV
	float playBpm = 120.f;  // TEMPO
	float trigBpm = 0.f;  // measured from CLOCK in's pulses, 0 none
	bool recording = false;
	bool analysing = false;
	bool triggerConnected = false;
	bool haveUndo = false;
	bool haveSources = false;
	int logCount = 0;  // events so far while recording
	// While recording, the display's window on the log: the newest events,
	// from log index recFirst (values still settling may change)
	int recFirst = 0;
	int recShown = 0;
	float recValues[shapes::kViewSteps] = {};
	// The loop the live analysis found last, one cycle: the display flashes
	// it each time flashSerial changes
	uint32_t flashSerial = 0;
	int flashLoop = 0;
	int liveLoop = 0;  // the loop confirmed so far while recording (0 none)
	int flashCount = 0;
	float flashValues[shapes::kMaxSteps] = {};
};

// The TEMPO at which a take plays at its recorded rate: its refBpm, else
// (0: a Detect take) its tempo, else 120. Rounded and clamped
// like TEMPO itself, so the scale is exactly 1 until TEMPO is turned.
inline double mockingbirdReferenceBpm(const shapes::StepSequence& seq) {
	double r = std::isfinite(seq.refBpm) && seq.refBpm > 0.0 ? seq.refBpm
	           : std::isfinite(seq.tempoBpm) && seq.tempoBpm > 0.0 ? seq.tempoBpm
	                                                              : 120.0;
	return shapeui::bpmOf((float) r);
}

// The module as the display sees it
struct MockingbirdView {
	virtual ~MockingbirdView() = default;
	// False when every try met a write in progress (out is left as it was)
	virtual bool readSnapshot(MockingbirdSnapshot& out) = 0;
	// The Range setting's ends, when the display doesn't rescale to the steps
	virtual bool fixedScale(float& lo, float& hi) = 0;
	virtual bool colorBlindOn() const = 0;
	// The footer message, if one is showing; out holds kMessageChars + 1
	virtual bool readMessage(char* out, double now) = 0;
	// The saved sequence the steps match, "" none
	virtual std::string sequenceTitle() = 0;
	// Goes up each time ADD is refused
	virtual uint32_t alertCount() = 0;
};

// The display, for the module browser when view is null
widget::Widget* createMockingbirdDisplay(math::Vec pos, MockingbirdView* view);
