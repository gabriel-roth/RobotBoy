#pragma once
#include "plugin.hpp"
#include "descartes/DescartesEngine.hpp"
#include "shared/Published.hpp"

// Calque: a display-only expander for Descartes. Placed next to it, on either
// side, it draws the bar Descartes will play (see CalqueDisplay in
// Calque.cpp). Descartes finds it with dynamic_cast and publishes a snapshot
// while one shows it.

// What Descartes publishes for Calque
struct CalqueSnapshot {
	descartes::Preview preview = {};
	int8_t playStep = -1;   // the step most recently evaluated; -1 none
	bool euclidean = false;
	bool frozen = false;    // FREEZE on (pending unfreezes included)
};

// The side of Descartes that Calque reads. A separate base, so Calque needn't
// see the Descartes module itself.
struct CalqueSource {
	Published<CalqueSnapshot> snapshot;
	virtual ~CalqueSource() = default;
};

struct Calque : Module {
	Calque();
	// The module it shows: Descartes on the left, else on the right, else
	// null. Called from the audio and UI threads.
	CalqueSource* source() const;
};
