#pragma once
#include "plugin.hpp"
#include "descartes/DescartesEngine.hpp"
#include "shared/Published.hpp"

// Calque: a display-only expander for Descartes. Placed next to it, on either
// side, it draws the bar Descartes will play (see CalqueDisplay in
// Calque.cpp). Descartes finds it with dynamic_cast and publishes a snapshot
// while one shows it.

// What Descartes publishes for Calque. Frames are Rack engine frames
// (ProcessArgs::frame), so the display can place the cursor between steps.
struct CalqueSnapshot {
	descartes::Preview preview = {};
	int8_t playStep = -1;        // the step most recently evaluated; -1 none
	bool euclidean = false;
	int64_t lastStepFrame = 0;   // when playStep was evaluated
	int64_t stepInterval = 0;    // frames between the last two evaluated steps; 0 unknown
	uint8_t stepDelta = 1;       // steps between them: 1, or 2 at 4 PPQN
};

// The side of Descartes that Calque reads. A separate base, so Calque needn't
// see the Descartes module itself.
struct CalqueSource {
	Published<CalqueSnapshot> snapshot;
	virtual ~CalqueSource() = default;
};

struct Calque : Module {
	enum ParamId { ZOOM_PARAM, PARAMS_LEN };

	Calque();
	// The module it shows: Descartes on the left, else on the right, else
	// null. Called from the audio and UI threads.
	CalqueSource* source() const;
};
