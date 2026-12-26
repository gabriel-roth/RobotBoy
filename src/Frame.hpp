#pragma once
#include "plugin.hpp"
#include "loooop/Keyframes.hpp"

// Frame: a keyframer for Loooop and Löp, on either side of one. A keyframe
// holds all of the looper's playhead knobs. SAVE adds one; FIRST, PREV, NEXT,
// RANDOM and SELECT recall one, which moves the looper's knobs, over GLIDE's
// time if it's up, and restarts its running playheads if it isn't. UPDATE
// stores the knobs in the current keyframe, RESET goes back to it, DELETE
// removes it. The looper does the work (LooperModule::processKeyframes); the
// two talk through KeyframeLink.
struct Frame : Module, loooop::KeyframeLink {
	// In panel order (unreleased: no saved patches to keep)
	enum ParamId {
		FIRST_PARAM,
		PREV_PARAM,
		NEXT_PARAM,
		RANDOM_PARAM,
		SAVE_PARAM,
		UPDATE_PARAM,
		RESET_PARAM,
		DELETE_PARAM,
		SELECT_PARAM,
		GLIDE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		FIRST_INPUT,
		PREV_INPUT,
		NEXT_INPUT,
		RANDOM_INPUT,
		SAVE_INPUT,
		UPDATE_INPUT,
		RESET_INPUT,
		SELECT_INPUT,
		GLIDE_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	static constexpr int kButtons = DELETE_PARAM + 1;     // the first params, all buttons
	static constexpr int kTriggers = RESET_INPUT + 1;     // the first inputs, for the first buttons
	static constexpr int kControlInterval = 32;           // samples between button and knob reads
	static constexpr float kMaxGlide = 10.f;              // seconds

	loooop::KeyframeBank bank;
	loooop::NumberSelector selector{loooop::KeyframeBank::kMax};
	dsp::BooleanTrigger buttons[kButtons];
	dsp::SchmittTrigger triggers[kTriggers];
	int countdown = 0;
	// Seconds after the module starts during which nothing counts as a
	// trigger or a turn of SELECT, so voltages already there as a patch opens
	// don't change its keyframe (as Mockingbird's settleTime)
	float settleTime = 0.25f;

	// GLIDE's time in seconds: fine control over the short ones
	static float glideAt(float knob) { return kMaxGlide * knob * knob * knob; }
	struct GlideQuantity : ParamQuantity {
		float getDisplayValue() override { return glideAt(getValue()); }
		void setDisplayValue(float s) override { setValue(std::cbrt(clamp(s, 0.f, kMaxGlide) / kMaxGlide)); }
	};

	Frame();
	void process(const ProcessArgs& args) override;
	void onReset(const ResetEvent& e) override;
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;

	// Attached to a looper that has sent its knobs
	bool attached() const {
		return host.load(std::memory_order_relaxed) && nowHeads.load(std::memory_order_relaxed) > 0;
	}

private:
	void findHost();
	void recallCurrent();
	void press(int button);
};
