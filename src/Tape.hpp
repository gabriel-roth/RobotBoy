#pragma once
#include "plugin.hpp"
#include "loooop/TapeMachine.hpp"

// Tape: a tape machine's transport for Loooop and Löp, on either side of one.
// It multiplies the speed of every playhead by the tape's: play and pause with
// inertia, three speeds each way, and wow. SPEED OUT carries the tape speed
// for other modules, so it works on its own too. The transport is
// loooop::TapeTransport; the looper follows it through TapeLink
// (LooperModule::updateTape).
struct Tape : Module, loooop::TapeLink {
	// The order MetaModule maps knobs in: transport first (unreleased: no
	// saved patches to keep)
	enum ParamId {
		PLAY_PARAM,
		REVERSE_PARAM,
		WOW_PARAM,
		INERTIA_PARAM,
		ENUMS(SPEED_PARAM, loooop::kTapeSpeeds),
		PARAMS_LEN
	};
	enum InputId {
		PLAY_INPUT,
		REVERSE_INPUT,
		WOW_INPUT,
		INERTIA_INPUT,
		HOLD_INPUT,
		PREV_INPUT,
		NEXT_INPUT,
		RANDOM_INPUT,
		SELECT_INPUT,
		SPEED_INPUT,
		INPUTS_LEN
	};
	enum OutputId { SPEED_OUTPUT, PLAYING_OUTPUT, CLICK_OUTPUT, OUTPUTS_LEN };
	enum LightId { PLAY_LIGHT, ENUMS(SPEED_LIGHT, loooop::kTapeSpeeds), LIGHTS_LEN };

	static constexpr int kControlInterval = 32;   // samples between control blocks
	static constexpr float kMaxSpeed = 16.f;      // the loopers' limit
	static constexpr float kReelTurns = 0.5f;     // reel turns per second at normal speed

	loooop::TapeTransport transport;
	loooop::NumberSelector selector{loooop::kTapeSpeeds};
	loooop::TapeClick click;
	dsp::BooleanTrigger playButton, reverseButton, speedButtons[loooop::kTapeSpeeds];
	dsp::SchmittTrigger playTrigger, reverseTrigger, prevTrigger, nextTrigger, randomTrigger, holdGate;
	int countdown = 0;
	bool selectPatched = false;
	float wowPhase = 0.f;
	float speedOut = 5.f, speedOutStep = 0.f;   // volts, ramped between control blocks
	int unserved = 0;
	// Seconds after the module starts during which no jack counts, so
	// voltages already there as a patch opens don't change the transport (as
	// Mockingbird's settleTime)
	float settleTime = 0.25f;

	// Menu, saved with the patch
	std::atomic<bool> superfast{false};   // the double speeds run at 4x
	std::atomic<int> wowRate{1};          // index into kWowRates
	static constexpr float kWowRates[3] = {0.5f, 1.f, 2.f};   // Hz

	// For the display
	std::atomic<bool> attached{false};
	std::atomic<float> shownSpeed{1.f};
	std::atomic<float> reelTurn{0.f};     // 0..1

	// A hand on the reel (VCV): the widget adds up how far it has pulled the
	// tape, in seconds of tape, and the tape follows
	std::atomic<bool> handOn{false};
	std::atomic<float> handTape{0.f};
	bool handWasOn = false;
	float handFollowed = 0.f;

	Tape();
	void process(const ProcessArgs& args) override;
	void processBypass(const ProcessArgs& args) override;
	void onReset(const ResetEvent& e) override;
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;

private:
	void control(const ProcessArgs& args, bool settling);
	void clunk(float sampleRate);
};
