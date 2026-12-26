#pragma once
#include "plugin.hpp"
#include "loooop/TapeMachine.hpp"

// Tape: a tape machine's transport for Loooop and Löp, on either side of one.
// It multiplies the speed of every playhead by the tape's: play and pause with
// inertia, three speeds each way (four when superfast), and wow. The transport
// is loooop::TapeTransport; the looper follows it, and plays the clunk of its
// buttons, through TapeLink (LooperModule::updateTape).
struct Tape : Module, loooop::TapeLink {
	// The order MetaModule maps knobs in (unreleased: no saved patches to keep)
	enum ParamId {
		SPEED_PARAM,   // an index into the tape speeds
		PLAY_PARAM,
		REVERSE_PARAM,
		WOW_PARAM,
		INERTIA_PARAM,
		CLICK_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		SELECT_INPUT,
		MOD_INPUT,
		PLAY_INPUT,
		REVERSE_INPUT,
		WOW_INPUT,
		INERTIA_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUTPUTS_LEN };
	enum LightId { PLAY_LIGHT, LIGHTS_LEN };

	static constexpr int kControlInterval = 32;   // samples between control blocks
	static constexpr float kMaxSpeed = 16.f;      // the loopers' limit
	static constexpr float kReelTurns = 0.5f;     // reel turns per second at normal speed

	loooop::TapeTransport transport;
	loooop::NumberSelector selector{loooop::kTapeSpeeds};
	dsp::BooleanTrigger playButton, reverseButton;
	dsp::SchmittTrigger playTrigger, reverseTrigger;
	int countdown = 0;
	bool selectPatched = false;
	float wowPhase = 0.f;
	int unserved = 0;
	// Seconds after the module starts during which no jack counts, so
	// voltages already there as a patch opens don't change the transport (as
	// Mockingbird's settleTime)
	float settleTime = 0.25f;

	// Menu, saved with the patch
	std::atomic<bool> superfast{false};   // SPEED has 4x at each end
	std::atomic<bool> playGate{false};    // PLAY's jack takes a gate, not triggers
	std::atomic<int> selectRange{loooop::kSelectSemitones};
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
	void setSuperfast(bool on);
	void onReset(const ResetEvent& e) override;
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;

private:
	void control(const ProcessArgs& args, bool settling);
	void clunk();
	void reverse();
};
