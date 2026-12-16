#pragma once
#include <atomic>
#include "plugin.hpp"
#include "descartes/Fills.hpp"
#include "shared/Published.hpp"

// Comte: an expander for Descartes. Placed next to it, on either side, it
// draws the bar Descartes will play (see ComteDisplay in Comte.cpp) and has
// a FREEZE and a MUTE button and input for each of its rows. Descartes finds
// it with dynamic_cast, publishes a snapshot while one shows it, and reads
// wantedFreeze and wantedMutes.

// What Descartes publishes for Comte
struct ComteSnapshot {
	descartes::Preview preview = {};
	int8_t playStep = -1;   // the step most recently evaluated; -1 none
	bool euclidean = false;
	bool frozen = false;    // FREEZE on (pending unfreezes included)
	bool frozenLit = false; // FREEZE's button light: blinks during a pending unfreeze
	uint8_t channelsHeld = 0;  // FREEZE per channel, a bit per row
	uint8_t channelsMuted = 0;
	// What actually played this bar (Engine::played): bit k of playedMask set
	// once step k has played
	descartes::Preview played = {};
	uint32_t playedMask = 0;
	descartes::FillView fill;   // this bar's fill, playing or on its way
};

// The side of Descartes that Comte reads. A separate base, so Comte needn't
// see the Descartes module itself.
struct ComteSource {
	Published<ComteSnapshot> snapshot;
	// FREEZE per channel as the engine has it, a bit per row, for the button
	// lights; releasing ones wait for the bar
	std::atomic<uint8_t> channelsHeld{0};
	std::atomic<uint8_t> channelsReleasing{0};
	virtual ~ComteSource() = default;
};

extern int comteDefaultScheme;   // "Make default" (VCV), kept in settings.json

struct Comte : Module, MenuUndoFilter {
	// Row order: descartes::StepOutput's trigger bits
	static constexpr int kRows = descartes::kNumChannels;
	enum ParamId { ENUMS(FREEZE_PARAM, kRows), ENUMS(MUTE_PARAM, kRows), PARAMS_LEN };
	enum InputId { ENUMS(FREEZE_INPUT, kRows), ENUMS(MUTE_INPUT, kRows), INPUTS_LEN };
	enum LightId { ENUMS(FREEZE_LIGHT, kRows), ENUMS(MUTE_LIGHT, kRows), LIGHTS_LEN };
	static constexpr int kLightDivision = 128;

	Comte();
	void process(const ProcessArgs& args) override;
	// Menu undo leaves the FREEZE and MUTE buttons as they are
	void filterMenuUndoJson(json_t* moduleJ) override { json_object_del(moduleJ, "params"); }

	// The rows whose button is on or gate is high; -1 until the first
	// process(), so a loading patch isn't read as "none".
	std::atomic<int> wantedFreeze{-1};
	// "FREEZE inputs take": gates, or triggers that flip the buttons
	std::atomic<bool> triggerInputs{false};
	std::atomic<int> wantedMutes{0};
	// "MUTE inputs take": triggers that flip the buttons, or gates
	std::atomic<bool> muteGates{false};
	dsp::SchmittTrigger freezeTriggers[kRows], muteTriggers[kRows];
	dsp::ClockDivider lightDivider;
	float blink = 0.f;   // seconds, for the releasing blink
	// "Keep played steps": the play cursor's step and those before it show
	// what Descartes output on them once played, the rest the preview
	// (descartes::keptStep). Saved with the patch.
	std::atomic<bool> keepPlayed{false};
	std::atomic<int> colorScheme;   // index into lucarne::kSchemes; saved with the patch by id
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;
	// The module it shows: Descartes on the left, else on the right, else
	// null. Called from the audio and UI threads.
	ComteSource* source() const;
};
