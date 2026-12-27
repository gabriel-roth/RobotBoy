#pragma once
#include "plugin.hpp"
#include "loooop/ReelsFiles.hpp"
#include "shapes/ScreenMessage.hpp"
#ifdef METAMODULE
#include "shared/ModuleThread.hpp"
#else
#include <thread>
#endif

// Reels: a bank of WAV files for Loooop and Löp, on either side of one. The
// looper plays a slot's audio straight from memory (LoopSlot.hpp). The parts:
// ReelsFiles loads and saves on a background thread, ReelsDeck chooses the slot
// on the audio thread, and ReelsServer, in the looper, does as ReelsDeck asks.
struct Reels : Module, loooop::ReelsLink, MenuUndoFilter {
	// The buttons, those with jacks first, then the knob
	enum ParamId {
		TAKE_PARAM,
		PREV_PARAM,
		NEXT_PARAM,
		RANDOM_PARAM,
		SAVE_PARAM,
		LOAD_PARAM,
		CLEAR_PARAM,
		SELECT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		TAKE_INPUT,
		PREV_INPUT,
		NEXT_INPUT,
		RANDOM_INPUT,
		SAVE_INPUT,
		SELECT_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	// The limits, for all the slots of all the Reels in the patch: minutes of
	// 16-bit stereo at 48 kHz, or twice as many of mono. MetaModule's is
	// provisional: it has 290 MB for everything.
#ifdef METAMODULE
	static constexpr size_t kMinutes = 8;
#else
	static constexpr size_t kMinutes = 60;
#endif
	static constexpr size_t kMemory = kMinutes * 60 * 48000 * 4;

	static constexpr int kSlots = loooop::kReelsSlots;
	static constexpr int kButtons = CLEAR_PARAM + 1;    // the first params, all buttons
	static constexpr int kTriggers = SAVE_INPUT + 1;    // the first inputs, for the first buttons
	static constexpr int kControlInterval = 32;         // samples between button and knob reads

	std::atomic<int> arrive{int(LoopEngine::Arrive::Restart)};   // LoopEngine::Arrive
	std::atomic<float> rate{0.f};
	std::atomic<bool> attached{false};    // to a looper that answers
	shapes::ScreenMessage<40> message;

	loooop::SlotBoard board;
	loooop::ReelsDeck deck{board};
	loooop::ReelsFiles files;

	// The UI to the audio thread: a slot clicked, -1 for TAKE
	static constexpr int kNothing = -2;
	std::atomic<int> clicked{kNothing};
	// For the file dialogs: a slot, or one of these
	enum { NO_DIALOG = -1, FOLDER_DIALOG = -2, FIRST_EMPTY = -3 };
	std::atomic<int> dialogRequest{NO_DIALOG};

	// SELECT shows the number of the slot it points at
	struct SelectQuantity : ParamQuantity {
		uint32_t filled() { return static_cast<Reels*>(module)->board.filled.load(std::memory_order_relaxed); }
		float getDisplayValue() override {
			const uint32_t slots = filled();
			return std::max(loooop::nthSlot(slots, (int) std::round(loooop::slotAt(slots, getValue()))), 0) + 1.f;
		}
		// An empty slot's number gets the next one with a file
		void setDisplayValue(float number) override {
			const uint32_t slots = filled();
			const int slot = clamp((int) std::round(number) - 1, 0, kSlots - 1), last = loooop::countSlots(slots) - 1;
			const int before = loooop::countSlots(slots & ((1u << slot) - 1u));
			setValue(last > 0 ? float(std::min(before, last)) / last : 0.f);
		}
	};

	Reels();
	~Reels() override;
	void process(const ProcessArgs& args) override;
	void processBypass(const ProcessArgs& args) override;
	void onReset(const ResetEvent& e) override;
	json_t* dataToJson() override;
	void dataFromJson(json_t* rootJ) override;
	void filterMenuUndoJson(json_t* moduleJ) override;
#ifndef METAMODULE
	void onAdd(const AddEvent& e) override;
	void onSave(const SaveEvent& e) override;
#endif

	void say(const std::string& text) { message.set(text, system::getTime() + 3.0); }
	// Puts a file in a slot, or empties it with "", with an undo step
	void setSlot(int i, const std::string& path);
	// Where a file dialog starts
	std::string browseFolder() const;

private:
	dsp::BooleanTrigger buttons[kButtons];
	dsp::SchmittTrigger triggers[kTriggers];
	loooop::NumberSelector selector{0};
	uint32_t selectSlots = 0;   // the slots SELECT covers, a bit each
	int countdown = 0;
	int unserved = 0;
	// Seconds after the module starts during which nothing counts as a
	// trigger or a turn of SELECT (as Frames')
	float settleTime = 0.25f;

	void press(int button);

#ifdef METAMODULE
	uint32_t restUntil = 0;   // the background thread's, in ms
	void filePass();
	ModuleThread worker{this, [this]() { filePass(); }};
#else
	// The recording that's in the patch's storage: whose it is, and which
	int64_t keptLooper = -1;
	uint32_t keptVersion = 0;
	std::string livePath() { return system::join(getPatchStorageDirectory(), "live.wav"); }
	void keepLive();

	std::atomic<bool> stopWorker{false};
	std::thread worker;
#endif
};
