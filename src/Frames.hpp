#pragma once
#include "plugin.hpp"
#include "BeadsExpander.hpp"
#include "loooop/Keyframes.hpp"

// Frames: a keyframer for Loooop and Löp, on either side of one. A keyframe
// holds all of the looper's playhead knobs. NEW adds one; FIRST, PREV, NEXT
// and SELECT recall one, which moves the looper's knobs, over GLIDE's
// time if it's up, and restarts its running playheads. SAVE stores the knobs in
// the current keyframe, DELETE removes it. The looper does the
// work (LooperModule::recallKeyframe); the two talk through KeyframeLink.
//
// Each kind of module has its own list of keyframes. Beside another kind they
// stay out of sight, saved with the patch, until Frames is back.
//
// Beside Particules or Retours it does the same for that module's knobs, and
// draws the grains or echoes they make (GrainPortrait.hpp, EchoPortrait.hpp).
// Particules.md mentions it; with Retours it's an easter egg, in no manual.
struct Frames : Module, loooop::KeyframeLink, BeadsExpander {
	using Keyframe = loooop::Keyframe;

	// The buttons in panel order, then the knobs
	enum ParamId {
		FIRST_PARAM,
		PREV_PARAM,
		NEXT_PARAM,
		NEW_PARAM,
		SAVE_PARAM,
		DELETE_PARAM,
		GLIDE_PARAM,
		SELECT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		FIRST_INPUT,
		PREV_INPUT,
		NEXT_INPUT,
		NEW_INPUT,
		SAVE_INPUT,
		GLIDE_INPUT,
		SELECT_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	static constexpr int kButtons = DELETE_PARAM + 1;     // the first params, all buttons
	static constexpr int kTriggers = SAVE_INPUT + 1;     // the first inputs, for the first buttons
	static constexpr int kControlInterval = 32;           // samples between button and knob reads
	static constexpr float kMaxGlide = 10.f;              // seconds

	loooop::KeyframeBanks banks;   // the one in use is for the kind of module it's beside
	loooop::NumberSelector selector{0};
	int selectCount = 0;   // the keyframes SELECT covers
	dsp::BooleanTrigger buttons[kButtons];
	dsp::SchmittTrigger triggers[kTriggers];
	int countdown = 0;
	int recallWait = 0;   // samples until the knobs are sure to show the last recall

#ifndef METAMODULE
	// A keyframe the DELETE or SAVE button removed or changed, for Rack's undo.
	// MetaModule has none.
	struct Edit {
		bool deleted = false;   // else changed
		int index = 0;
		Keyframe frame;         // before
		Keyframe knobs;         // as they were at the press
		bool redo = false;      // in replays: do it again, rather than undo it
	};
	dsp::RingBuffer<Edit, 16> edits;     // from the audio thread, for the widget to add to the history
	dsp::RingBuffer<Edit, 64> replays;   // from the history, for the audio thread to carry out
	void replayEdits();
	void processBypass(const ProcessArgs& args) override;
#endif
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

	// SELECT shows the number of the keyframe it points at
	struct SelectQuantity : ParamQuantity {
		const loooop::KeyframeBank& bank() { return static_cast<Frames*>(module)->banks.active(); }
		float getDisplayValue() override { return std::round(bank().at(getValue())) + 1.f; }
		void setDisplayValue(float number) override {
			const int last = bank().count() - 1;
			setValue(last > 0 ? (number - 1.f) / last : 0.f);
		}
	};

	Frames();
	void process(const ProcessArgs& args) override;
	void onReset(const ResetEvent& e) override;
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;

	// Attached to a looper, Particules or Retours that has sent its knobs,
	// with that kind's keyframes in use
	bool attached() const {
		return (host.load(std::memory_order_relaxed) || beadsHost.load(std::memory_order_relaxed))
			&& banks.serves(nowHeads.load(std::memory_order_relaxed));
	}

private:
	void findHost();
	void moveKnobs(const Keyframe& f);
	void recallCurrent();
	void press(int button, bool byHand);
	void noteEdit(bool deleted, const Keyframe& knobs);
};
