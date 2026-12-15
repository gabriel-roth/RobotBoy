#pragma once
#include <atomic>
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
	// What actually played this bar (Engine::played): bit k of playedMask set
	// once step k has played
	descartes::Preview played = {};
	uint32_t playedMask = 0;
};

// The side of Descartes that Calque reads. A separate base, so Calque needn't
// see the Descartes module itself.
struct CalqueSource {
	Published<CalqueSnapshot> snapshot;
	virtual ~CalqueSource() = default;
};

extern int calqueDefaultScheme;   // "Make default", kept in settings.json

struct Calque : Module {
	Calque();
	// "Keep played steps": the play cursor's step and those before it show
	// what Descartes output on them once played, the rest the preview
	// (descartes::keptStep). Saved with the patch.
	std::atomic<bool> keepPlayed{false};
	std::atomic<int> colorScheme;   // index into lucarne::kSchemes; saved with the patch by id
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;
	// The module it shows: Descartes on the left, else on the right, else
	// null. Called from the audio and UI threads.
	CalqueSource* source() const;
};
