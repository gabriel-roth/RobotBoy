#pragma once
#include "plugin.hpp"
#include "loooop/TapeMachine.hpp"

// Tape: a tape machine's transport for Loooop and Löp, on either side of one.
// It multiplies the speed of every playhead by the tape's: play and pause with
// inertia, three speeds each way (four when superfast), wow, and SCRUB to pull it by
// hand. The transport is loooop::TapeTransport; the looper follows it, and plays the clunk of its
// buttons, through TapeLink (LooperModule::updateTape). DRIVE and WEAR color the looper's mix like
// tape: the looper runs that too (loooop::TapeSound), so no audio passes between the modules.
struct Tape : Module, loooop::TapeLink {
	// The order MetaModule maps knobs in (unreleased: no saved patches to keep)
	enum ParamId {
		SPEED_PARAM,   // an index into the tape speeds
		PLAY_PARAM,
		REVERSE_PARAM,
		SCRUB_PARAM,
		DRIVE_PARAM,
		WEAR_PARAM,
		WOW_PARAM,
		INERTIA_PARAM,
		CLICK_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		SCRUB_INPUT,
		SPEED_INPUT,
		PLAY_INPUT,
		REVERSE_INPUT,
		DRIVE_INPUT,
		WEAR_INPUT,
		WOW_INPUT,
		INERTIA_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUTPUTS_LEN };
	enum LightId { PLAY_LIGHT, LIGHTS_LEN };

	static constexpr int kControlInterval = 32;   // samples between control blocks
	static constexpr float kMaxSpeed = 16.f;      // the loopers' limit

	loooop::TapeTransport transport;
	loooop::TapeScrub scrub;
	loooop::NumberSelector selector{loooop::kTapeSpeeds};
	dsp::BooleanTrigger playButton, reverseButton;
	dsp::SchmittTrigger playTrigger, reverseTrigger;
	int countdown = 0;
	bool speedPatched = false, scrubPatched = false;
	float wowPhase = 0.f;
	int unserved = 0;
	// Seconds after the module starts during which no jack counts, so
	// voltages already there as a patch opens don't change the transport (as
	// Mockingbird's settleTime)
	float settleTime = 0.25f;

	// Menu, saved with the patch
	std::atomic<bool> superfast{false};   // SPEED has 4x at each end
	std::atomic<bool> playGate{false};    // PLAY's jack takes a gate, not triggers
	std::atomic<int> speedRange{loooop::kSpeedSemitones};
	std::atomic<int> wowRate{1};          // index into kWowRates
	std::atomic<bool> tapeHiss{true};     // WEAR brings hiss with it
	static constexpr float kWowRates[3] = {0.5f, 1.f, 2.f};   // Hz

	bool attached = false;   // to a looper that answers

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
