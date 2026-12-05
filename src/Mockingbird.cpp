#include "plugin.hpp"
#include "FolderAccess.hpp"
#include "MockingbirdChick.hpp"
#include "shapes/OneShot.hpp"
#include "ShapeGenerator.hpp"
#include "shapes/LyrebirdPaths.hpp"
#include "shapes/OutputStage.hpp"
#include "shapes/ScreenMessage.hpp"
#include "shapes/SequenceFiles.hpp"
#include "shapes/StepAnalysis.hpp"
#include "shapes/StepDetector.hpp"
#include "shapes/StepPlayer.hpp"
#include "shapes/StepSequence.hpp"
#include "shapes/StepView.hpp"
#include "shapes/TriggerTempo.hpp"
#include "shapes/Timebase.hpp"

#include <osdialog.h>
#ifdef METAMODULE
#include "filesystem/async_filebrowser.hh"
#include "threads/async_thread.hh"
#else
#include <chrono>
#include <thread>
#endif

#include <atomic>
#include <vector>

// Gives a spinning thread's core away where there are threads to give it to
static inline void spinYield() {
#ifndef METAMODULE
	std::this_thread::yield();
#endif
}

// Color-blind mode, for every Mockingbird: kept in Rack's settings.json (VCV;
// MetaModule has none, so there each module saves its own)
bool mockingbirdColorBlind = false;
// How much the display's scale sticks while values change (shapes::stickyRange's
// slack; 1 would rescale at every change)
static constexpr float kScaleSlack = 1.5f;
// Mockingbird's display: a run of this many steps edited by one Chick gets a bracket
static constexpr int kRunSteps = 4;

// Mockingbird: records stepped CV and plays it back as an editable step
// sequencer.

static constexpr float kMessageSeconds = 3.f;
// Footer characters a message can use
static constexpr size_t kMessageChars = 24;
// Samples between control-rate updates (editing, lights)
static constexpr int kControlBlock = 32;
// An edit hold ends once EDIT has been still this long
static constexpr double kHoldSeconds = 0.5;
// EDIT moves smaller than this are jitter, not turns. MetaModule's knobs and
// CV are noisier, and a Continuous step would drift with them.
#ifdef METAMODULE
static constexpr double kMoveThreshold = 0.005;
#else
static constexpr double kMoveThreshold = 0.002;
#endif
// Edits coalesce into one history step once nothing has changed for this long
static constexpr double kHistorySeconds = 0.5;
// After EDIT is set without a turn, moves this soon re-reference instead of
// editing, so the flag can be raised before the value lands
static constexpr double kRereferenceSeconds = 0.05;

static const int kStepsPerBarChoices[] = {1, 2, 3, 4, 6, 8, 12, 16};
// Detect threshold choices, in volts: 10 mV, 1/4, 1/2, 1 and 2 semitones
static const float kThresholds[] = {0.010f, 1.f / 48.f, 1.f / 24.f, 1.f / 12.f, 1.f / 6.f};
static constexpr int kDefaultThreshold = 3;
// Longest recording a patch may claim, in seconds
static constexpr double kMaxLogSeconds = 1e5;
// While recording, the log is analysed for a loop this often (recording time)
static constexpr double kLiveSeconds = 0.25;

// A value one thread writes and others read whole: readers retry while a
// write is under way.
template <typename T>
struct Published {
	std::atomic<uint32_t> version{0};
	T data;

	// Writer only: write data between begin() and end()
	void begin() {
		version.store(version.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
	}
	void end() {
		version.store(version.load(std::memory_order_relaxed) + 1, std::memory_order_release);
	}
	// False when every try met a write in progress
	bool read(T& out) const {
		for (int tries = 0; tries < 1000; tries++) {
			uint32_t v0 = version.load(std::memory_order_acquire);
			if (v0 & 1) {
				spinYield();
				continue;
			}
			out = data;
			std::atomic_thread_fence(std::memory_order_acquire);
			if (version.load(std::memory_order_relaxed) == v0)
				return true;
		}
		return false;
	}
};

// What a sequence was built from: one recording's log and the two other
// ways of reading it, for the rebuild items
struct Sources {
	shapes::StepSequence untrimmed, raw;
	shapes::EventLog log;
	double logEnd = 0.0;
	bool have = false;
	uint32_t serial = 0;  // sourcesSerial when published
};

struct Take {
	shapes::StepSequence seq;
	Sources src;
};

// The same recording (the rebuilds are worked out from the log)
static bool sameSources(const Sources& a, const Sources& b) {
	if (a.have != b.have || a.log.count != b.log.count || a.logEnd != b.logEnd)
		return false;
	int n = clamp(a.log.count, 0, shapes::kMaxEvents);
	for (int i = 0; i < n; i++)
		if (a.log.times[i] != b.log.times[i] || a.log.values[i] != b.log.values[i])
			return false;
	return true;
}

// What clocks recording and playback: a TRIGGER cable, else the Detect
// menu setting picks change detection or the internal clock
enum class ClockSource { Trigger, Clock, Detect };

// One edit cursor: Mockingbird's own (SELECT and EDIT) or a Chick channel
// EDIT is absolute with pickup: the knob takes over its step once it passes
// through the step's value, and then sets it from where it is
struct EditCursor {
	shapes::Pickup pickup;
	// What the pickup is armed for: a new step, mode, or value set some other
	// way (a recording, a shift, undo) arms it afresh
	int armedStep = -1;
	float armedValue = 0.f;
	shapes::EditMode armedMode = shapes::EditMode::Chromatic;
	shapes::Range armedRange = shapes::Range::Bipolar10;
	double lastPos = 0.5;  // where the knob last wrote
	bool holding = false;  // has written since the last hold ended
	shapes::EditMode holdMode = shapes::EditMode::Chromatic;
	double still = 0.0;  // seconds the knob has been still while holding
	double pos = 0.5;  // EDIT plus CV / 10, last read
	double rereferenceLeft = 0.0;
	bool cvConnected = false;
	int step = -1;  // the step it edits (a Chick channel's), -1 none
};

// What the display and the history read, written by the audio thread
struct MockingbirdSnapshot {
	shapes::StepSequence seq;
	uint32_t serial = 0;  // changeSerial when published
	uint32_t sourcesSerial = 0;
	int playhead = 0;
	int selection = 0;
	// Chick cursors on the steps they edit (-1 none), how many Chicks are
	// attached, and the latest Chick edit for the readout
	int cursorSteps[chick::kCursors] = {};
	int chickCount = 0;
	uint32_t chickEditSerial = 0;
	int chickEditCursor = -1;
	shapes::EditMode editMode = shapes::EditMode::Chromatic;
	ClockSource clockSource = ClockSource::Detect;  // the default; the module browser preview shows it
	int length = 0;  // steps played (1..count), 0 when empty
	int direction = 0;  // shapes::Direction after DIR CV
	float playBpm = 120.f;  // TEMPO
	float trigBpm = 0.f;  // measured from TRIGGER's pulses, 0 none
	bool recording = false;
	bool analysing = false;
	bool triggerConnected = false;
	bool haveUndo = false;
	bool haveSources = false;
	int logCount = 0;  // events so far while recording
	// While recording, the display's window on the log: the newest events,
	// from log index recFirst (values still settling may change)
	int recFirst = 0;
	int recShown = 0;
	float recValues[shapes::kViewSteps] = {};
	// The loop the live analysis found last, one cycle: the display flashes
	// it each time flashSerial changes
	uint32_t flashSerial = 0;
	int flashLoop = 0;
	int liveLoop = 0;  // the loop confirmed so far while recording (0 none)
	int flashCount = 0;
	float flashValues[shapes::kMaxSteps] = {};
};

// Analysis results for the footer, posted by the audio thread and turned
// into text by the UI
// Full: the raw log filled while recording. Capped: the result was cut to kMaxSteps.
// TooLong: ADD (DOUBLE_PARAM) would pass the maximum length.
enum class StatusCode { None, NotStepped, Full, Capped, NoClock, Loop, Grid, TooLong };

struct Mockingbird : Module, MenuUndoFilter {
	enum ParamId {
		TEMPO_PARAM,
		UNUSED_DETECT_PARAM,  // was the DETECT button, now a menu setting; kept so the IDs after it don't move
		RECORD_PARAM,
		RESET_PARAM,
		DIR_PARAM,
		LENGTH_PARAM,
		SELECT_PARAM,
		EDIT_PARAM,
		STEP_TRIG_PARAM,
		SHIFT_LEFT_PARAM,
		SHIFT_RIGHT_PARAM,
		SEQ_PREV_PARAM,
		SEQ_SAVE_PARAM,
		SEQ_NEXT_PARAM,
		SEQ_DELETE_PARAM,
		DOUBLE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CV_INPUT,
		TRIG_INPUT,
		RECORD_INPUT,
		RESET_INPUT,
		DIR_INPUT,
		STEP_INPUT,
		LENGTH_INPUT,
		SELECT_INPUT,
		EDIT_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		TRIG_OUTPUT,
		MAIN_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		UNUSED_DETECT_LIGHT,
		RECORD_LIGHT,
		ENUMS(DIR_LIGHT, 3),
		LIGHTS_LEN
	};

	enum class Buttons { Latch, Press };

	// Context menu settings, saved with the patch
	Buttons recordButtons = Buttons::Latch;
	shapes::EditMode editModeSetting = shapes::EditMode::Chromatic;
	bool detectLoops = true;  // trim a recording to one loop when it repeats
	bool stopAtLoop = false;  // the first loop found while recording stops it
	// One-shot on Reset: RESET plays one pass, then OUT holds idleOutput
	bool oneShot = false;
	// STEP CV: each clock plays the addressed step (on) or the step follows the CV at once (off)
	bool stepWaits = true;
	shapes::IdleOutput idleOutput = shapes::IdleOutput::Zero;
	// Without a TRIGGER cable: change detection (on) or TEMPO's clock (off)
	bool detectSetting = true;
	int stepsPerBar = 16;
	int thresholdIndex = kDefaultThreshold;  // into kThresholds
	shapes::SlewTolerance slew = shapes::SlewTolerance::Short;
	// DIR's mode (shapes::Direction), stepped by each press; saved with the patch
	int dirIndex = 0;
	// STEP CV's step as last read (-1 unpatched), for its hysteresis
	int stepAddress = -1;
	// The display's playback scale follows the values (sticky); off, it's fixed at +-10 V
	bool rescaleDisplay = true;
	// EDIT's travel in Continuous and Chromatic (Matching spans the set), for
	// Mockingbird's EDIT and every Chick's. +-10 V by default, as before the setting returned.
	shapes::Range editRange = shapes::Range::Bipolar10;

	// Audio thread: the sequence, its sources, and the menu Undo slot
	Take cur, undoSlot, swapTemp;
	bool haveUndo = false;
	shapes::EventLog log;
	shapes::StepDetector detector;
	shapes::StepPlayer player;
	shapes::Timebase timebase;
	shapes::ClockTicker ticker;
	shapes::StepSchmitt trigSchmitt, recGate, resetGate;
	shapes::TriggerTempo trigTempo;  // the display's tempo with TRIGGER patched
	shapes::Trigger trigOut;
	dsp::BooleanTrigger dirButton;
	bool recording = false;
	// The clock source at the RECORD press, for the whole take
	ClockSource recSource = ClockSource::Clock;
	bool recPrev = false, resetPrev = false;
	bool recFull = false;
	double recTime = 0.0;  // seconds since recording started
	// Recording has stopped and its analysis isn't back yet
	bool analysing = false;
	bool handOffPending = false;
	double handOffEnd = 0.0;
	bool playerResetPending = false;
	// LENGTH: the steps played (0 when empty), and the count it was worked out for
	int playLength = 0;
	int lengthCount = -1;
	// Editing
	int selection = 0;
	int lastCount = -1;
	shapes::EditMode lastMode = shapes::EditMode::Chromatic;
	// Mockingbird's own cursor (SELECT and EDIT), then the Chicks' channels
	EditCursor mainCursor;
	EditCursor chickCursors[chick::kCursors];
	MockingbirdChick* chicks[chick::kMaxChicks] = {};
	int chickCount = 0;
	// Which cursor edits each step: 0 Mockingbird's, 1 + i Chick cursor i, -1 none.
	// The earlier Chick cursor wins; Mockingbird's own comes last.
	int8_t owner[shapes::kMaxSteps] = {};
	// A Chick channel's latest edit, for the display's readout
	uint32_t chickEditSerial = 0;
	int chickEditCursor = -1;
	dsp::BooleanTrigger leftButton, rightButton, doubleButton, stepTrigButton;
	int controlCount = 0;
	int sincePublish = 0;
	bool changed = true;

	// Audio thread to worker: a recording to analyse (0 idle, 1 asked, 2 done)
	std::atomic<int> requestState{0};
	shapes::EventLog requestLog;
	double requestEnd = 0.0;
	shapes::Analysis analysis;
	// Audio thread to worker: the log so far, to look for a loop while
	// recording (0 idle, 1 asked, 2 done). A slot of its own, so a live job
	// never touches the final one's inputs; the worker takes the final one first.
	std::atomic<int> liveState{0};
	shapes::EventLog liveLog;
	double liveEnd = 0.0;
	shapes::Analysis liveAnalysis;
	// Audio thread: the take a live job belongs to, the take now, when the
	// next live job is due, the log's size at the last one, and the loop
	// last flashed in this take
	uint32_t liveTake = 0, takeSerial = 0;
	double liveNext = 0.0;
	int liveCount = 0;
	int flashedLoop = 0;
	// Audio thread: a live loop waiting to be confirmed (0 none), and the
	// expanded step count when it was first found
	int candidateLoop = 0;
	int candidateSteps = 0;
	// Audio thread: the flash's loop, published with the snapshot
	uint32_t flashSerial = 0;
	int flashLoop = 0;
	shapes::StepSequence flashSeq;
#ifdef METAMODULE
	// MetaModule has no std::thread: an AsyncThread does the analysis and the
	// file work (the widget's step() does the files on VCV). It runs in an
	// interrupt, so it never waits on another thread.
	MetaModule::AsyncThread worker{this, [this]() {
		workOnce();
		serviceSequences();
	}};
#else
	std::atomic<bool> stopWorker{false};
	std::thread worker;
#endif

	// UI to audio thread: a sequence (edits), or a whole take (history steps
	// that change the recording, patch load). 0 empty, 1 being written, 2
	// ready, 3 being taken.
	std::atomic<int> pendingState{0};
	Take pending;
	bool pendingHasTake = false;
	bool pendingClearsUndo = false;  // a patch load starts without a menu Undo
	bool pendingSavesUndo = false;  // a sequence load keeps what it replaced for the menu Undo
	// UI to audio thread: EDIT is being set without a turn (Initialize, a
	// typed value, a patch or undo restoring the module)
	std::atomic<bool> rereference{false};
	// A value typed into EDIT's menu, in volts, for the selected step
	// (chick::kNoTyped: none)
	std::atomic<float> typedVolts{chick::kNoTyped};
	// Menu requests: Undo, and the rebuilds (1 untrimmed, 2 raw)
	std::atomic<bool> undoRequest{false};
	std::atomic<int> rebuildRequest{0};

	// Audio thread to UI
	std::atomic<uint32_t> changeSerial{0};
	Published<MockingbirdSnapshot> snapshot;
	Published<Sources> sources;
	uint32_t sourcesSerial = 0;
	std::atomic<uint32_t> statusSerial{0};
	std::atomic<int> statusCode{0}, statusLoop{0}, statusSwing{50};
	// Bumped when ADD is refused: the display flashes
	std::atomic<uint32_t> alertSerial{0};
	// ADD or a sequence load turned LENGTH to full: where it was before,
	// so undoing that history step turns it back. The first in a run counts.
	std::atomic<bool> lengthNoted{false};
	std::atomic<float> lengthBefore{1.f};

	// Turns LENGTH to full as part of a sequence change (either thread)
	void lengthToFull() {
		float before = params[LENGTH_PARAM].getValue();
		bool expected = false;
		if (lengthNoted.compare_exchange_strong(expected, true))
			lengthBefore.store(before);
		params[LENGTH_PARAM].setValue(1.f);
	}

	// UI thread: the state of the last history step (its sources shared with
	// the steps that have the same recording), and the analysis of a patch's
	// recording
	shapes::StepSequence committed;
	std::shared_ptr<const Sources> committedSources = std::make_shared<Sources>();
	uint32_t committedSourcesSerial = 0;
	shapes::Analysis loadAnalysis;
	Take loadTake;
	Take historyTake;

	// Footer message: the UI writes it, the display reads it
	shapes::ScreenMessage<kMessageChars> message;

	// Saved sequences. The widget's step() (VCV) or the worker (MetaModule)
	// does all the file work; process() reaches it through the requests.
	// The folder of the last Save as; empty means the default. Saved with the patch.
	shapes::SharedPath<1023> seqFolder;
	// The file last loaded or saved, by stem; saved with the patch
	shapes::SharedPath<255> currentSeq;
	// The file the sequence matches, for the display; "" for none
	shapes::SharedPath<255> seqTitle;
	// SEQUENCE presses, from process()
	std::atomic<int> seqStepRequest{0}, seqSaveRequest{0}, seqDeleteRequest{0};
	dsp::BooleanTrigger seqPrevTrigger, seqNextTrigger, seqSaveTrigger, seqDeleteTrigger;
	// The folder may have changed (a patch load, Save as)
	std::atomic<bool> seqRescan{true};
	// UI thread only: the folder's sequences, by name
	struct SeqEntry {
		std::string name, file;
		shapes::StepSequence seq;
	};
	std::vector<SeqEntry> seqEntries;
	std::string seqDir;
	std::string seqDeleteArmed;
	double seqDeleteArmedUntil = 0.0;
	// What seqTitle was last worked out for
	uint32_t titleSerial = ~0u;
	int titleLength = -1;
	bool titleStale = true;
	// A load: the whole take, with no recording
	Take seqLoadTake;
	// The status serial last turned into a message (the thread doing the file work)
	uint32_t seenStatus = 0;
#ifdef METAMODULE
	// Menu to file thread: open the Save as browser
	std::atomic<bool> saveAsRequest{false};
	// GUI context to file thread: the browser's choice (0 none, 1 being
	// written, 2 ready)
	std::atomic<int> dialogState{0};
	std::string dialogPath;
	// No settings.json here: each module keeps Color-blind mode in the patch
	bool colorBlind = false;
	bool colorBlindOn() const {
		return colorBlind;
	}
#else
	bool colorBlindOn() const {
		return mockingbirdColorBlind;
	}
#endif

	// LENGTH and SELECT show steps, not knob travel: the steps in use (CV
	// included), out of the sequence's length. A typed number picks that step.
	struct StepsQuantity : ParamQuantity {
		int count() {
			Mockingbird* m = dynamic_cast<Mockingbird*>(module);
			return m ? m->cur.seq.count : 0;
		}
		std::string getDisplayValueString() override {
			Mockingbird* m = dynamic_cast<Mockingbird*>(module);
			int n = count();
			if (!m || n <= 0)
				return "no steps";
			if (paramId == LENGTH_PARAM)
				return string::f("%d of %d steps", clamp(m->playLength, 1, n), n);
			return string::f("step %d of %d", clamp(m->selection, 0, n - 1) + 1, n);
		}
		void setDisplayValueString(std::string s) override {
			int n = count();
			char* end = nullptr;
			long v = std::strtol(s.c_str(), &end, 10);
			if (n <= 0 || end == s.c_str())
				return;
			setValue(n > 1 ? clamp((float) (v - 1) / (n - 1), 0.f, 1.f) : 1.f);
		}
	};

	// DIR's tooltip names the direction playing (the button's choice plus its CV)
	struct DirQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			static const char* const names[] = {"Forward", "Ping-pong", "Random", "Reverse"};
			Mockingbird* m = dynamic_cast<Mockingbird*>(module);
			return m ? names[m->direction()] : "";
		}
		// The tooltip is the direction alone, not "Direction: ..."
		std::string getString() override {
			return getDisplayValueString();
		}
	};

	// EDIT set from its context menu or by a double click (reset) isn't a turn.
	// Its tooltip shows the volts it points at, and takes typed volts.
	struct EditQuantity : ParamQuantity {
		void flag() {
			if (Mockingbird* m = dynamic_cast<Mockingbird*>(module))
				m->rereference.store(true);
		}
		std::string getDisplayValueString() override {
			std::string out;
			if (mockingbirdEditText(module, getValue(), out))
				return out;
			return ParamQuantity::getDisplayValueString();
		}
		void setDisplayValueString(std::string text) override {
			flag();
			double knob;
			char* end = nullptr;
			float v = std::strtof(text.c_str(), &end);
			if (end != text.c_str() && mockingbirdKnobForVolts(module, v, knob)) {
				setValue((float) knob);
				if (Mockingbird* m = dynamic_cast<Mockingbird*>(module))
					m->typedVolts.store(clamp(v, -10.f, 10.f));
			}
			else
				ParamQuantity::setDisplayValueString(text);
			flag();
		}
		void reset() override {
			flag();
			ParamQuantity::reset();
			flag();
		}
	};

	Mockingbird() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		shapeui::configBpm(this, TEMPO_PARAM);
		configButton<LitButtonQuantity<>>(RECORD_PARAM, "Record")->text = [this]() {
			return std::string("Record: ") + (lights[RECORD_LIGHT].getBrightness() > 0.f ? "Recording" : "Stopped");
		};
		configButton(RESET_PARAM, "Reset");
		configButton<DirQuantity>(DIR_PARAM, "Direction");
		configParam<StepsQuantity>(LENGTH_PARAM, 0.f, 1.f, 1.f, "Length")->randomizeEnabled = false;
		// Randomizing either would pick or rewrite a step
		configParam<StepsQuantity>(SELECT_PARAM, 0.f, 1.f, 0.f, "Select")->randomizeEnabled = false;
		configParam<EditQuantity>(EDIT_PARAM, 0.f, 1.f, 0.5f, "Edit")->randomizeEnabled = false;
		configButton(STEP_TRIG_PARAM, "Step trigger");
		configButton(SHIFT_LEFT_PARAM, "Shift left");
		configButton(SHIFT_RIGHT_PARAM, "Shift right");
		configButton(SEQ_PREV_PARAM, "Previous sequence");
		configButton(SEQ_SAVE_PARAM, "Save sequence");
		configButton(SEQ_NEXT_PARAM, "Next sequence");
		configButton(SEQ_DELETE_PARAM, "Delete saved sequence");
		configButton(DOUBLE_PARAM, "Add");
		configInput(CV_INPUT, "CV");
		configInput(TRIG_INPUT, "Trigger in");
		configInput(RECORD_INPUT, "Record gate");
		configInput(RESET_INPUT, "Reset");
		configInput(DIR_INPUT, "Direction CV");
		configInput(STEP_INPUT, "Step CV");
		configInput(LENGTH_INPUT, "Length CV");
		configInput(SELECT_INPUT, "Select CV");
		configInput(EDIT_INPUT, "Edit CV");
		configOutput(TRIG_OUTPUT, "Trigger out");
		configOutput(MAIN_OUTPUT, "Main");
		// No tooltips for the lights inside buttons: hovering one shows the
		// button's, which names its setting
		// A new module starts with eight 0 V steps to edit; a patch's own
		// sequence replaces them on load
		seenStatus = statusSerial.load();
		cur.seq = shapes::defaultSequence();
		committed = cur.seq;
		player.seed(random::u32());
#ifdef METAMODULE
		worker.start();
#else
		worker = std::thread([this]() {
			while (!stopWorker.load()) {
				workOnce();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		});
#endif
	}

	~Mockingbird() {
#ifdef METAMODULE
		worker.stop();
#else
		stopWorker.store(true);
		if (worker.joinable())
			worker.join();
#endif
	}

	// Worker: analyses each recording handed to it, and the log so far while
	// recording. Touches only the two request slots, their analyses and the
	// atomics. A finished recording goes first.
	void workOnce() {
		if (requestState.load(std::memory_order_acquire) == 1) {
			shapes::analyze(requestLog, requestEnd, analysis);
			requestState.store(2, std::memory_order_release);
		}
		else if (liveState.load(std::memory_order_acquire) == 1) {
			shapes::analyze(liveLog, liveEnd, liveAnalysis);
			liveState.store(2, std::memory_order_release);
		}
	}

	// Settings go back to their defaults; the sequence is content, so it stays
	void onReset(const ResetEvent& e) override {
		// EDIT goes back to the middle: not a turn
		rereference.store(true);
		Module::onReset(e);
		rereference.store(true);
		recordButtons = Buttons::Latch;
		editModeSetting = shapes::EditMode::Chromatic;
		detectLoops = true;
		stopAtLoop = false;
		oneShot = false;
		stepWaits = true;
		idleOutput = shapes::IdleOutput::Zero;
		detectSetting = true;
		stepsPerBar = 16;
		thresholdIndex = kDefaultThreshold;
		slew = shapes::SlewTolerance::Short;
		dirIndex = 0;
		rescaleDisplay = true;
		editRange = shapes::Range::Bipolar10;
	}

	float cv(int input) {
		return (float) shapes::sanitize(inputs[input].getVoltage(), 0.0);
	}

	bool button(int param) {
		return params[param].getValue() > 0.5f;
	}

	shapes::EditMode editMode() {
		return (shapes::EditMode) clamp((int) editModeSetting, 0, 2);
	}

	// EDIT's travel in Continuous and Chromatic (Matching spans the set)
	double editLo() {
		return shapes::centreVolts(editRange) - shapes::halfSpan(editRange);
	}
	double editHi() {
		return shapes::centreVolts(editRange) + shapes::halfSpan(editRange);
	}

	// UI thread: the sequence as last published, for Matching's set
	const shapes::StepSequence& uiSequence() {
		snapshot.read(uiSnapshot);
		return uiSnapshot.seq;
	}

	ClockSource clockSource(bool trigConnected) {
		if (trigConnected)
			return ClockSource::Trigger;
		return detectSetting ? ClockSource::Detect : ClockSource::Clock;
	}

	// DIR's mode plus floor(V / 2.5) from its CV, wrapped
	int direction() {
		float v = clamp(cv(DIR_INPUT), -10.f, 10.f);
		return ((dirIndex + (int) std::floor(v / 2.5f)) % 4 + 4) % 4;
	}

	// Knob plus CV / 10, clamped to the knob's travel
	float position(int param, int input) {
		return clamp(params[param].getValue() + cv(input) / 10.f, 0.f, 1.f);
	}

	// EDIT's position: the knob plus CV / 10, unclamped
	double editPosition() {
		return params[EDIT_PARAM].getValue() + cv(EDIT_INPUT) / 10.0;
	}

	// LENGTH across the steps, with hysteresis; a new count maps afresh
	void updateLength() {
		int n = cur.seq.count;
		if (n <= 0) {
			playLength = 0;
			lengthCount = n;
			return;
		}
		double pos = position(LENGTH_PARAM, LENGTH_INPUT) * (n - 1);
		if (n != lengthCount || std::fabs(pos - (playLength - 1)) > 0.8)
			playLength = clamp((int) std::lround(pos), 0, n - 1) + 1;
		playLength = clamp(playLength, 1, n);
		lengthCount = n;
	}

	void process(const ProcessArgs& args) override {
		takePending();
		takeAnalysis();
		takeLive();
		takeMenuRequests();

		float in = clamp(cv(CV_INPUT), -10.f, 10.f);
		bool trigConnected = inputs[TRIG_INPUT].isConnected();
		bool trigHigh = trigSchmitt.process(cv(TRIG_INPUT));
		if (trigConnected)
			trigTempo.process(trigHigh, args.sampleTime);
		else if (trigTempo.seenEdge)
			trigTempo.reset();
		double bpm = shapeui::bpmOf(params[TEMPO_PARAM].getValue());
		ClockSource source = clockSource(trigConnected);
		if (dirButton.process(button(DIR_PARAM)))
			dirIndex = (dirIndex + 1) % 4;
		// SEQUENCE: the widget does the file work
		if (seqPrevTrigger.process(button(SEQ_PREV_PARAM)))
			seqStepRequest.fetch_sub(1);
		if (seqNextTrigger.process(button(SEQ_NEXT_PARAM)))
			seqStepRequest.fetch_add(1);
		if (seqSaveTrigger.process(button(SEQ_SAVE_PARAM)))
			seqSaveRequest.fetch_add(1);
		if (seqDeleteTrigger.process(button(SEQ_DELETE_PARAM)))
			seqDeleteRequest.fetch_add(1);
		int dir = direction();

		// RECORD: a press or rising gate starts; Latch stops on the next, Press on release
		// Gates first, so each Schmitt sees every sample
		bool recLevel = recGate.process(cv(RECORD_INPUT)) || button(RECORD_PARAM);
		bool recRise = recLevel && !recPrev;
		bool recFall = !recLevel && recPrev;
		recPrev = recLevel;
		bool resetLevel = resetGate.process(cv(RESET_INPUT)) || button(RESET_PARAM);
		bool resetEvent = resetLevel && !resetPrev;
		resetPrev = resetLevel;

		// Restarts are decided first, so the ticker processes once per sample.
		// A new recording waits for the last one's analysis (a few ms).
		bool recStart = !recording && recRise && !analysing;
		if (recording && (recordButtons == Buttons::Latch ? recRise : recFall))
			stopRecording(recTime);
		bool playReset = !recStart && !recording && !analysing && (resetEvent || playerResetPending);
		// The ticker restarts with the recording or the player: its first
		// tick, this sample, goes with it, so step 1 lasts a whole step
		if (recStart || playReset)
			ticker.reset();
		bool tick = ticker.process(timebase, bpm, stepsPerBar, args.sampleTime);

		if (recStart) {
			recSource = source;
			configureDetector();
			detector.start(log, in, recSource != ClockSource::Detect);
			recording = true;
			recFull = false;
			recTime = 0.0;
			// Live results from an older take are dropped, and this take flashes afresh
			takeSerial++;
			liveNext = kLiveSeconds;
			liveCount = 0;
			flashedLoop = 0;
			candidateLoop = 0;
			candidateSteps = 0;
			// Its first sample, so a trigger already high (or the first tick) is logged at 0
			recordSample(in, trigHigh, tick);
			changed = true;
		}
		else if (recording) {
			configureDetector();
			recTime += args.sampleTime;
			recordSample(in, trigHigh, tick);
			if (detector.full()) {
				recFull = true;
				stopRecording(recTime);
			}
		}
		handOff();
		handOffLive();

		if (cur.seq.count != lengthCount)
			updateLength();

		const shapes::StepSequence& seq = cur.seq;
		bool busy = recording || analysing;
		float out = in;
		if (!busy) {
			if (playReset) {
				// A new sequence shows step 1 at once, even with TRIG where a reset waits for a trigger
				if (playerResetPending)
					player.rewind();
				resetEvent = true;
				playerResetPending = false;
			}
			shapes::PlayerInput pin;
			pin.triggerConnected = trigConnected;
			pin.triggerHigh = trigHigh;
			pin.resetEvent = resetEvent;
			pin.internalTick = tick;
			pin.sampleTime = args.sampleTime;
			pin.direction = (shapes::Direction) dir;
			pin.length = playLength;
			pin.oneShot = oneShot;
			// STEP CV picks the step each clock plays; DIRECTION, RESET and one-shot step aside
			if (inputs[STEP_INPUT].isConnected())
				stepAddress = shapes::addressStep(cv(STEP_INPUT), playLength, stepAddress);
			else
				stepAddress = -1;
			pin.address = stepAddress;
			pin.addressWaits = stepWaits;
			switch (source) {
				case ClockSource::Trigger: pin.clock = shapes::ClockMode::Trigger; break;
				case ClockSource::Clock: pin.clock = shapes::ClockMode::Internal; break;
				case ClockSource::Detect:
					pin.clock = shapes::ClockMode::Recorded;
					// TEMPO scales the recorded durations against the take's reference
					// tempo, so an untouched TEMPO plays the take at its recorded rate
					pin.durationScale = referenceBpm(seq) / bpm;
					break;
			}
			shapes::StepPlayer::Out po = player.process(seq, pin);
			if (!seq.empty()) {
				int step = clamp(po.step, 0, seq.count - 1);
				// A finished one-shot holds the pass's first (step 1) or last value, or 0 V
				int held = po.stopped && idleOutput == shapes::IdleOutput::First ? 0 : step;
				out = clamp((float) shapes::sanitize(seq.values[held], 0.0), -10.f, 10.f);
				if (po.stopped && idleOutput == shapes::IdleOutput::Zero)
					out = 0.f;
				// A step with its trigger off still moves OUT
				if (po.advanced && !seq.trigOff[step])
					trigOut.fire();
			}
		}
		outputs[MAIN_OUTPUT].setVoltage(out);
		outputs[TRIG_OUTPUT].setVoltage(trigOut.process(args.sampleTime));

		if (++controlCount >= kControlBlock) {
			controlCount = 0;
			linkChicks();
			updateLength();
			// ADD does nothing while recording: the recording replaces the sequence
			if (doubleButton.process(button(DOUBLE_PARAM)) && !busy)
				doubleSequence();
			if (!busy)
				edit(kControlBlock * (double) args.sampleTime);
			else {
				// Moves while recording never become edits, and no hold carries over
				mainCursor.pos = editPosition();
				mainCursor.cvConnected = inputs[EDIT_INPUT].isConnected();
				mainCursor.pickup.disarm();
				mainCursor.still = 0.0;
				typedVolts.store(chick::kNoTyped);
				idleChicks(kControlBlock * (double) args.sampleTime);
			}
			lights[RECORD_LIGHT].setBrightness(recording ? 1.f : 0.f);
			setDirLight(dir);
			if (changed || ++sincePublish * kControlBlock >= shapeui::kPublishInterval) {
				publish(trigConnected, recording ? recSource : source, dir, (float) bpm);
				changed = false;
				sincePublish = 0;
			}
		}
	}

	// The TEMPO at which a take plays at its recorded rate: its refBpm, else
	// (a patch from before refBpm) its tempo, else 120. Rounded and clamped
	// like TEMPO itself, so the scale is exactly 1 until TEMPO is turned.
	static double referenceBpm(const shapes::StepSequence& seq) {
		double r = std::isfinite(seq.refBpm) && seq.refBpm > 0.0 ? seq.refBpm
		           : std::isfinite(seq.tempoBpm) && seq.tempoBpm > 0.0 ? seq.tempoBpm
		                                                              : 120.0;
		return shapeui::bpmOf((float) r);
	}

	void configureDetector() {
		detector.slew = slew;
		detector.unstepped = recSource == ClockSource::Detect ? shapes::Unstepped::Ignore : shapes::Unstepped::SampleOnClock;
		detector.threshold = kThresholds[clamp(thresholdIndex, 0, (int) LENGTHOF(kThresholds) - 1)];
	}

	// One recording sample. Trigger: each trigger; Clock: the internal tick
	// as a one-sample trigger; Detect: change detection.
	void recordSample(float in, bool trigHigh, bool tick) {
		double t = recTime;
		switch (recSource) {
			case ClockSource::Trigger: detector.process(log, t, in, true, trigHigh, tick); break;
			case ClockSource::Clock: detector.process(log, t, in, true, tick, tick); break;
			case ClockSource::Detect: detector.process(log, t, in, false, false, tick); break;
		}
	}

	// Forward green, Ping-pong yellow, Random white, Reverse blue
	void setDirLight(int dir) {
		static const float rgb[4][3] = {{0.f, 1.f, 0.f}, {1.f, 0.8f, 0.f}, {1.f, 1.f, 1.f}, {0.2f, 0.5f, 1.f}};
		for (int c = 0; c < 3; c++)
			lights[DIR_LIGHT + c].setBrightness(rgb[clamp(dir, 0, 3)][c]);
	}

	// The sequence changed: the history and the display need to know
	void bump() {
		changeSerial.fetch_add(1, std::memory_order_release);
		changed = true;
	}

	// ADD (DOUBLE_PARAM): the steps LENGTH plays, twice over, all of them playing. A
	// result past the maximum is refused with a flash and a message.
	void doubleSequence() {
		if (cur.seq.empty())
			return;
		if (!shapes::doubleSteps(cur.seq, playLength)) {
			postStatus(StatusCode::TooLong);
			alertSerial.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		endHolds();
		lengthToFull();
		sequenceReplaced(false);
	}

	void postStatus(StatusCode code, int loop = 0, int swingPct = 50) {
		statusCode.store((int) code, std::memory_order_relaxed);
		statusLoop.store(loop, std::memory_order_relaxed);
		statusSwing.store(swingPct, std::memory_order_relaxed);
		statusSerial.fetch_add(1, std::memory_order_release);
	}

	void stopRecording(double end) {
		detector.stop(log);
		recording = false;
		analysing = true;
		changed = true;
		if (log.count == 0) {
			// Trigger mode with no triggers: nothing to analyse
			analysing = false;
			playerResetPending = true;
			postStatus(StatusCode::NotStepped);
			return;
		}
		handOffPending = true;
		handOffEnd = end;
	}

	// The worker takes one recording at a time
	void handOff() {
		if (!handOffPending || requestState.load(std::memory_order_acquire) != 0)
			return;
		requestLog = log;
		requestEnd = handOffEnd;
		handOffPending = false;
		requestState.store(1, std::memory_order_release);
	}

	// While recording, every kLiveSeconds the log so far goes to the worker,
	// when it has grown and the worker's live slot is free
	void handOffLive() {
		if (!recording || !detectLoops || recTime < liveNext || log.count <= liveCount || log.count < 2)
			return;
		if (liveState.load(std::memory_order_acquire) != 0)
			return;
		// A trigger's value is captured a few ms after its edge; until then the
		// newest event holds the input at the edge (often the previous note),
		// which would break every repeat
		if (detector.capturingValue())
			return;
		// Only the events so far: the rest of the log is never read
		int n = clamp(log.count, 0, shapes::kMaxEvents);
		std::copy(log.times, log.times + n, liveLog.times);
		std::copy(log.values, log.values + n, liveLog.values);
		liveLog.count = n;
		liveEnd = recTime;
		liveTake = takeSerial;
		liveCount = log.count;
		liveNext = recTime + kLiveSeconds;
		liveState.store(1, std::memory_order_release);
	}

	// A live result: a new confirmed loop flashes, and the first may stop the
	// recording. Dropped when recording has stopped or it is an older take's.
	// While recording, a loop counts once its repeats cover at least this many steps
	static constexpr int kLiveMinRepeatSteps = 8;

	void takeLive() {
		if (liveState.load(std::memory_order_acquire) != 2)
			return;
		const shapes::Analysis& a = liveAnalysis;
		bool current = recording && liveTake == takeSerial && detectLoops;
		bool found = current && a.status == shapes::AnalysisStatus::Ok && a.loopLength > 0;
		// A short log matches almost anything (a held or alternating opening
		// looks like a loop of 1 or 2), so a loop counts once a later job finds
		// the same length after at least one more cycle. Another length starts over.
		bool confirmed = false;
		if (found) {
			if (a.loopLength != candidateLoop) {
				candidateLoop = a.loopLength;
				candidateSteps = a.expandedCount;
			}
			else
				confirmed = a.expandedCount - candidateSteps >= a.loopLength;
			// Very short loops need more passes: a held or alternating value is
			// a loop of 1 or 2 almost at once, so the repeats must reach 8 steps
			if (a.expandedCount - a.loopStart < kLiveMinRepeatSteps)
				confirmed = false;
		}
		if (confirmed && a.loopLength != flashedLoop) {
			bool first = flashedLoop == 0;
			flashedLoop = a.loopLength;
			flashSeq = a.trimmed;
			flashLoop = a.loopLength;
			flashSerial++;
			changed = true;
			// As a RECORD press would; in Press mode the release that follows
			// finds nothing recording, so it does nothing
			if (first && stopAtLoop)
				stopRecording(recTime);
		}
		liveState.store(0, std::memory_order_release);
	}

	void takeAnalysis() {
		if (requestState.load(std::memory_order_acquire) != 2)
			return;
		const shapes::Analysis& a = analysis;
		analysing = false;
		playerResetPending = true;
		changed = true;
		if (a.status == shapes::AnalysisStatus::NotStepped) {
			requestState.store(0, std::memory_order_release);
			postStatus(StatusCode::NotStepped);
			return;
		}
		saveUndo();
		cur.seq = detectLoops ? a.trimmed : a.untrimmed;
		// A new recording plays whole
		lengthToFull();
		cur.src.untrimmed = a.untrimmed;
		cur.src.raw = a.raw;
		cur.src.log = requestLog;
		cur.src.logEnd = requestEnd;
		cur.src.have = true;
		// A Detect take sets TEMPO to its own tempo; a Clock or Trigger take
		// keeps TEMPO. Either way that TEMPO is the take's reference, so Detect
		// playback starts at the recorded rate.
		if (recSource == ClockSource::Detect) {
			cur.seq.refBpm = 0.0;
			params[TEMPO_PARAM].setValue((float) referenceBpm(cur.seq));
		}
		cur.seq.refBpm = shapeui::bpmOf(params[TEMPO_PARAM].getValue());
		int swingPct = (int) std::lround(a.grid.swing * 100.0);
		if (recFull)
			postStatus(StatusCode::Full);
		else if (a.truncated)
			postStatus(StatusCode::Capped);
		else if (a.status == shapes::AnalysisStatus::NoClock)
			postStatus(StatusCode::NoClock);
		else if (detectLoops && a.loopLength > 0)
			postStatus(StatusCode::Loop, a.loopLength, swingPct);
		else
			postStatus(StatusCode::Grid, 0, swingPct);
		requestState.store(0, std::memory_order_release);
		sequenceReplaced(true);
	}

	void saveUndo() {
		undoSlot = cur;
		haveUndo = true;
	}

	// After the whole sequence changed: the player, selection and EDIT follow
	void sequenceReplaced(bool sources) {
		player.clampTo(cur.seq.count);
		lastCount = -1;
		referenceAll();
		if (sources)
			publishSources();
		bump();
	}

	// Before the bump, so a snapshot naming these sources finds them published
	void publishSources() {
		sourcesSerial++;
		sources.begin();
		sources.data = cur.src;
		sources.data.serial = sourcesSerial;
		sources.end();
	}

	void takePending() {
		int ready = 2;
		if (pendingState.load(std::memory_order_acquire) != 2 || !pendingState.compare_exchange_strong(ready, 3, std::memory_order_acq_rel))
			return;
		bool whole = pendingHasTake;
		if (whole) {
			// A loaded sequence: the menu Undo brings back what it replaced
			if (pendingSavesUndo)
				saveUndo();
			cur = pending;
			if (pendingClearsUndo)
				haveUndo = false;
		}
		else
			cur.seq = pending.seq;
		pendingState.store(0, std::memory_order_release);
		sequenceReplaced(whole);
	}

	// Ignored while a recording is under way: its result replaces the sequence
	void takeMenuRequests() {
		bool undo = undoRequest.exchange(false);
		int r = rebuildRequest.exchange(0);
		if (recording || analysing)
			return;
		if (undo && haveUndo) {
			swapTemp = cur;
			cur = undoSlot;
			undoSlot = swapTemp;
			sequenceReplaced(true);
		}
		if (r != 0 && cur.src.have) {
			saveUndo();
			double ref = cur.seq.refBpm;
			cur.seq = r == 1 ? cur.src.untrimmed : cur.src.raw;
			cur.seq.refBpm = ref;
			// The set goes back to the recorded values
			shapes::resetMatchingSet(cur.seq);
			sequenceReplaced(false);
		}
	}

	// An edit hold ends: the value it left joins the matching set
	void endHold(EditCursor& c, int step, double knob) {
		shapes::StepSequence& s = cur.seq;
		if (c.holding && c.holdMode != shapes::EditMode::Matching && step >= 0 && step < s.count)
			shapes::addToSet(s, s.values[step]);
		c.holding = false;
		c.lastPos = knob;
		c.still = 0.0;
	}

	void endHold(double knob) {
		endHold(mainCursor, selection, knob);
	}

	// Every cursor's hold ends where its knob is
	void endHolds() {
		endHold(mainCursor.pos);
		for (EditCursor& c : chickCursors)
			endHold(c, c.step, c.pos);
	}

	// Every cursor lets go: each has to pass through its step's value again
	void referenceAll() {
		mainCursor.pickup.disarm();
		mainCursor.still = 0.0;
		for (EditCursor& c : chickCursors) {
			c.pickup.disarm();
			c.still = 0.0;
		}
	}

	// A value typed into a cursor's EDIT: the step takes it as the knob would
	// (in the Range setting, on a semitone in Chromatic, the nearest set value in
	// Matching). The knob was moved there too, so it picks up from here.
	bool typeCursor(EditCursor& c, int step, float volts, shapes::EditMode mode) {
		shapes::StepSequence& s = cur.seq;
		if (step < 0 || step >= s.count || !std::isfinite(volts))
			return false;
		endHold(c, step, c.pos);
		float v = shapes::valueForKnob(s, shapes::knobForValue(s, volts, mode, editLo(), editHi()), mode, editLo(), editHi());
		shapes::setStep(s, step, v, mode);
		bump();
		return true;
	}

	// A cursor's EDIT: once it has passed through the step's value, the step
	// follows the knob. True when it wrote the step.
	bool turnCursor(EditCursor& c, int step, shapes::EditMode mode, double dt) {
		shapes::StepSequence& s = cur.seq;
		float value = s.values[step];
		double lo = editLo(), hi = editHi();
		shapes::Range range = editRange;
		if (step != c.armedStep || mode != c.armedMode || range != c.armedRange || value != c.armedValue) {
			endHold(c, c.armedStep, c.pos);
			c.pickup.disarm();
			c.armedStep = step;
			c.armedMode = mode;
			c.armedRange = range;
			c.armedValue = value;
		}
		if (!c.pickup.caught) {
			if (!c.pickup.update(c.pos, shapes::knobForValue(s, value, mode, lo, hi)))
				return false;
			// Caught: the knob owns the step from here
			c.lastPos = c.pos;
			c.holdMode = mode;
			float v = shapes::valueForKnob(s, c.pos, mode, lo, hi);
			if (v == value)
				return false;
			c.holding = true;
			s.values[step] = c.armedValue = v;
			bump();
			return true;
		}
		// Jitter under kMoveThreshold isn't a turn
		if (std::fabs(c.pos - c.lastPos) <= kMoveThreshold) {
			if (c.holding && (c.still += dt) >= kHoldSeconds)
				endHold(c, step, c.pos);
			return false;
		}
		c.lastPos = c.pos;
		c.still = 0.0;
		c.holdMode = mode;
		float v = shapes::valueForKnob(s, c.pos, mode, lo, hi);
		if (v == value)
			return false;
		c.holding = true;
		s.values[step] = c.armedValue = v;
		bump();
		return true;
	}

	// A Chick channel's EDIT: any move sets the step to where the knob points,
	// with no pickup. True when it wrote the step.
	bool jumpCursor(EditCursor& c, int step, shapes::EditMode mode, double dt) {
		shapes::StepSequence& s = cur.seq;
		// Jitter under kMoveThreshold isn't a turn
		if (std::fabs(c.pos - c.lastPos) <= kMoveThreshold) {
			if (c.holding && (c.still += dt) >= kHoldSeconds)
				endHold(c, step, c.pos);
			return false;
		}
		c.lastPos = c.pos;
		c.still = 0.0;
		c.holdMode = mode;
		float v = shapes::valueForKnob(s, c.pos, mode, editLo(), editHi());
		if (v == s.values[step])
			return false;
		c.holding = true;
		s.values[step] = v;
		bump();
		return true;
	}

	// VCV: a Chick channel's EDIT knob shows its step's value. When the knob
	// no longer points at it (SELECT, the 8 buttons, Mockingbird's EDIT, a
	// recording, SHIFT, Undo, Edit mode, Range, attaching), the knob moves
	// there; that move isn't an edit. Not while the knob is being turned
	// (Rack drags from the knob's value), nor with CV patched, where the knob
	// is an offset. Not on MetaModule: a mapped hardware knob would write
	// its own position straight back, and that would read as a turn.
	void mirrorChick(int i, shapes::EditMode mode) {
#ifndef METAMODULE
		EditCursor& c = chickCursors[i];
		MockingbirdChick* ch = chicks[i / chick::kChannels];
		if (!ch || c.step < 0 || c.cvConnected || c.holding || c.rereferenceLeft > 0.0)
			return;
		const shapes::StepSequence& s = cur.seq;
		float value = s.values[c.step];
		double lo = editLo(), hi = editHi();
		Param& p = ch->params[MockingbirdChick::editParam(i % chick::kChannels)];
		double knob = p.getValue();
		// Already pointing at the value (Chromatic and Matching map a range of
		// positions to each value): leave it
		if (std::fabs(shapes::valueForKnob(s, knob, mode, lo, hi) - value) <= 1e-5f)
			return;
		// Within jitter of where it belongs: leave it. That covers a slow drag
		// that hasn't yet passed kMoveThreshold (jumpCursor's test, so a drag
		// becomes a turn before it could be pulled back), and a value the knob
		// can't reach (past Range, off the semitones) once it's at the nearest
		double target = shapes::knobForValue(s, value, mode, lo, hi);
		if (std::fabs(knob - target) <= kMoveThreshold)
			return;
		p.setValue((float) target);
		c.pos = c.lastPos = target;
		c.still = 0.0;
#else
		(void) i;
		(void) mode;
#endif
	}

	// The Chicks to the right, each told its place and the sequence's length.
	// Every control block, recording or not, so they know they're attached.
	void linkChicks() {
		chickCount = 0;
		Module* m = rightExpander.module;
		for (int k = 0; k < chick::kMaxChicks; k++) {
			MockingbirdChick* c = dynamic_cast<MockingbirdChick*>(m);
			chicks[k] = c;
			if (!c) {
				for (int k2 = k + 1; k2 < chick::kMaxChicks; k2++)
					chicks[k2] = nullptr;
				break;
			}
			c->place.store(k, std::memory_order_relaxed);
			c->hostCount.store(cur.seq.count, std::memory_order_relaxed);
			c->heartbeat.fetch_add(1, std::memory_order_relaxed);
			chickCount = k + 1;
			m = c->rightExpander.module;
		}
	}

	// A Chick channel's EDIT plus CV / 10; a patch or unpatch, or a set
	// without a turn, re-references. Returns false when it mustn't edit.
	bool readChickCursor(int i, double dt) {
		EditCursor& c = chickCursors[i];
		MockingbirdChick* ch = chicks[i / chick::kChannels];
		int n = i % chick::kChannels;
		if (!ch) {
			c.cvConnected = false;
			return false;
		}
		Input& in = ch->inputs[MockingbirdChick::EDIT_INPUT + n];
		bool connected = in.isConnected();
		double v = connected ? shapes::sanitize(in.getVoltage(), 0.0) : 0.0;
		v *= ch->params[MockingbirdChick::attenParam(n)].getValue();
		c.pos = ch->params[MockingbirdChick::editParam(n)].getValue() + v / 10.0;
		bool cvChanged = connected != c.cvConnected;
		c.cvConnected = connected;
		if (ch->rereference[n].exchange(false))
			c.rereferenceLeft = kRereferenceSeconds;
		bool notTurned = c.rereferenceLeft > 0.0;
		c.rereferenceLeft -= dt;
		return !notTurned && !cvChanged;
	}

	// The step a Chick channel picks: Select plus 8 per Chick before its own;
	// -1 when off or past the end
	int chickStep(int i) {
		MockingbirdChick* ch = chicks[i / chick::kChannels];
		int n = i % chick::kChannels;
		if (!ch || !ch->on(n))
			return -1;
		int sel = clamp((int) std::lround(ch->params[MockingbirdChick::selectParam(n)].getValue()), 1, chick::kSelectSteps);
		int step = sel - 1 + chick::kChannels * (i / chick::kChannels);
		return step < cur.seq.count ? step : -1;
	}

	// The Chick cursors: each edits the step it owns
	void editChicks(shapes::EditMode mode, double dt) {
		for (int i = 0; i < chick::kCursors; i++) {
			EditCursor& c = chickCursors[i];
			bool mayTurn = readChickCursor(i, dt);
			int step = chickStep(i);
			int target = (step >= 0 && owner[step] == 1 + i) ? step : -1;
			if (target != c.step) {
				endHold(c, c.step, c.pos);
				c.step = target;
				changed = true;
			}
			MockingbirdChick* ch = chicks[i / chick::kChannels];
			float typed = ch ? ch->typedVolts[i % chick::kChannels].exchange(chick::kNoTyped) : chick::kNoTyped;
			if (chick::isTyped(typed) && typeCursor(c, c.step, typed, mode)) {
				chickEditCursor = i;
				chickEditSerial++;
			}
			if (c.step < 0 || !mayTurn) {
				endHold(c, c.step, c.pos);
				c.pickup.disarm();
			}
			else if (jumpCursor(c, c.step, mode, dt)) {
				chickEditCursor = i;
				chickEditSerial++;
			}
			mirrorChick(i, mode);
		}
	}

	// While there's nothing to edit: the Chick cursors follow their knobs
	void idleChicks(double dt) {
		for (int i = 0; i < chick::kCursors; i++) {
			EditCursor& c = chickCursors[i];
			readChickCursor(i, dt);
			if (MockingbirdChick* ch = chicks[i / chick::kChannels])
				ch->typedVolts[i % chick::kChannels].store(chick::kNoTyped);
			if (c.step >= 0)
				changed = true;
			c.step = -1;
			c.pickup.disarm();
			c.armedStep = -1;
			c.still = 0.0;
		}
	}

	// Control rate: SELECT, EDIT, the Chicks' cursors and the edit buttons
	void edit(double dt) {
		shapes::StepSequence& s = cur.seq;
		double editKnobPos = editPosition();
		mainCursor.pos = editKnobPos;
		// Patching or unpatching EDIT CV jumps the position: not an edit
		bool cvConnected = inputs[EDIT_INPUT].isConnected();
		bool cvChanged = cvConnected != mainCursor.cvConnected;
		mainCursor.cvConnected = cvConnected;
		// Any other move is a turn (a mouse, a MIDI mapping, MetaModule's
		// knob): moves under kMoveThreshold are jitter
		if (rereference.exchange(false))
			mainCursor.rereferenceLeft = kRereferenceSeconds;
		bool notTurned = mainCursor.rereferenceLeft > 0.0;
		mainCursor.rereferenceLeft -= dt;
		bool left = leftButton.process(button(SHIFT_LEFT_PARAM));
		bool right = rightButton.process(button(SHIFT_RIGHT_PARAM));
		bool stepTrig = stepTrigButton.process(button(STEP_TRIG_PARAM));
		if (s.empty()) {
			selection = 0;
			lastCount = 0;
			mainCursor.pickup.disarm();
			mainCursor.armedStep = -1;
			typedVolts.store(chick::kNoTyped);
			idleChicks(dt);
			return;
		}

		// SELECT across the steps, with hysteresis; a new length maps afresh
		double pos = position(SELECT_PARAM, SELECT_INPUT) * (s.count - 1);
		if (s.count != lastCount || std::fabs(pos - selection) > 0.8) {
			int sel = clamp((int) std::lround(pos), 0, s.count - 1);
			if (sel != selection || s.count != lastCount) {
				endHold(editKnobPos);
				selection = sel;
				changed = true;
			}
			lastCount = s.count;
		}
		selection = clamp(selection, 0, s.count - 1);

		shapes::EditMode mode = editMode();
		if (mode != lastMode) {
			endHolds();
			lastMode = mode;
			changed = true;
		}
		if (notTurned || cvChanged) {
			endHold(editKnobPos);
			mainCursor.pickup.disarm();
		}

		// Who edits each step: the first cursor on it, in order the first Chick's
		// channels 1-8, the second Chick's and so on, then Mockingbird's own (so a Chick's
		// channel 1 still works at its default step 1, where SELECT starts)
		std::fill(owner, owner + s.count, (int8_t) -1);
		for (int i = 0; i < chick::kCursors; i++) {
			int step = chickStep(i);
			if (step >= 0 && owner[step] < 0)
				owner[step] = (int8_t) (1 + i);
		}
		if (owner[selection] < 0)
			owner[selection] = 0;

		float typed = typedVolts.exchange(chick::kNoTyped);
		if (chick::isTyped(typed))
			typeCursor(mainCursor, selection, typed, mode);

		// EDIT, once it has passed through the step's value; a Chick on the step takes it instead
		if (owner[selection] == 0 && !notTurned && !cvChanged)
			turnCursor(mainCursor, selection, mode, dt);
		else
			endHold(editKnobPos);
		editChicks(mode, dt);

		if (left || right) {
			endHolds();
			shapes::rotate(s, left ? -1 : 1);
			bump();
		}
		// STEP TRIG: SELECT's step stops (or starts again) sending TRIG OUT
		if (stepTrig) {
			endHolds();
			shapes::toggleTrig(s, selection);
			bump();
		}
	}

	void publish(bool trigConnected, ClockSource source, int dir, float bpm) {
		snapshot.begin();
		MockingbirdSnapshot& p = snapshot.data;
		p.seq = cur.seq;
		p.serial = changeSerial.load(std::memory_order_relaxed);
		p.playhead = player.step();
		p.selection = selection;
		for (int i = 0; i < chick::kCursors; i++)
			p.cursorSteps[i] = chickCursors[i].step;
		p.chickCount = chickCount;
		p.chickEditSerial = chickEditSerial;
		p.chickEditCursor = chickEditCursor;
		p.editMode = editMode();
		p.clockSource = source;
		p.length = playLength;
		p.direction = dir;
		p.playBpm = bpm;
		p.trigBpm = (float) trigTempo.bpm(stepsPerBar);
		p.recording = recording;
		p.analysing = analysing;
		p.triggerConnected = trigConnected;
		p.haveUndo = haveUndo;
		p.haveSources = cur.src.have;
		p.sourcesSerial = sourcesSerial;
		p.logCount = recording ? log.count : 0;
		p.recFirst = shapes::recentStart(p.logCount);
		p.recShown = clamp(p.logCount - p.recFirst, 0, shapes::kViewSteps);
		for (int i = 0; i < p.recShown; i++)
			p.recValues[i] = log.values[p.recFirst + i];
		p.flashSerial = flashSerial;
		p.flashLoop = flashLoop;
		p.liveLoop = recording ? flashedLoop : 0;
		p.flashCount = clamp(flashSeq.count, 0, shapes::kMaxSteps);
		std::copy(flashSeq.values, flashSeq.values + p.flashCount, p.flashValues);
		snapshot.end();
	}

	// UI thread: hands a sequence, or a whole take, to the audio thread. A
	// post it hasn't taken yet is replaced (a take keeps its sources).
	void post(const shapes::StepSequence* seq, const Take* take, bool clearsUndo = false, bool savesUndo = false) {
		while (!tryPost(seq, take, clearsUndo, savesUndo))
			spinYield();
	}

	// post() without waiting: false while another thread is writing or the
	// audio thread is taking the slot. MetaModule's file thread runs in an
	// interrupt and must not wait on the thread it interrupted.
	bool tryPost(const shapes::StepSequence* seq, const Take* take, bool clearsUndo = false, bool savesUndo = false) {
		for (;;) {
			int s = pendingState.load(std::memory_order_acquire);
			if (s == 1 || s == 3)
				return false;
			if (!pendingState.compare_exchange_weak(s, 1, std::memory_order_acq_rel))
				continue;
			bool keep = s == 2 && pendingHasTake;
			if (take) {
				pending = *take;
				pendingHasTake = true;
				pendingClearsUndo = clearsUndo || (keep && pendingClearsUndo);
				pendingSavesUndo = !pendingClearsUndo && (savesUndo || (keep && pendingSavesUndo));
			}
			else {
				pending.seq = *seq;
				pendingHasTake = keep;
				pendingClearsUndo = keep && pendingClearsUndo;
				pendingSavesUndo = keep && pendingSavesUndo;
			}
			pendingState.store(2, std::memory_order_release);
			return true;
		}
	}

	// UI thread scratch, kept off the stack
	MockingbirdSnapshot uiSnapshot;
	Sources uiSources;

	// Menu undo snapshots leave the sequence out: undoing a settings change
	// restores the settings, never an older sequence
	void filterMenuUndoJson(json_t* moduleJ) override {
		json_t* dataJ = json_object_get(moduleJ, "data");
		if (!dataJ)
			return;
		for (const char* key : {"values", "durations", "set", "tempoBpm", "refBpm", "swing", "grid", "trigOff", "trigRow", "logTimes", "logValues", "logEnd"})
			json_object_del(dataJ, key);
		json_object_set_new(dataJ, "keepSequence", json_true());
	}

	static json_t* floatArray(const float* v, int n) {
		json_t* a = json_array();
		for (int i = 0; i < n; i++)
			json_array_append_new(a, json_real(v[i]));
		return a;
	}

	// The sequence's own data, as patches and sequence files hold it
	static void sequenceToJson(json_t* rootJ, const shapes::StepSequence& s) {
		int n = clamp(s.count, 0, shapes::kMaxSteps);
		json_object_set_new(rootJ, "values", floatArray(s.values, n));
		json_object_set_new(rootJ, "durations", floatArray(s.durations, n));
		json_object_set_new(rootJ, "set", floatArray(s.set, clamp(s.setCount, 0, shapes::kMaxSet)));
		json_object_set_new(rootJ, "tempoBpm", json_real(s.tempoBpm));
		json_object_set_new(rootJ, "refBpm", json_real(s.refBpm));
		json_object_set_new(rootJ, "swing", json_real(s.swing));
		json_object_set_new(rootJ, "grid", json_boolean(s.grid));
		// STEP TRIG: the steps whose trigger is off, by index (none: no key)
		json_t* offJ = json_array();
		for (int i = 0; i < n; i++)
			if (s.trigOff[i])
				json_array_append_new(offJ, json_integer(i));
		if (json_array_size(offJ) > 0)
			json_object_set_new(rootJ, "trigOff", offJ);
		else
			json_decref(offJ);
		json_object_set_new(rootJ, "trigRow", json_boolean(s.trigRow));
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "recordButtons", json_integer((int) recordButtons));
		json_object_set_new(rootJ, "editMode", json_integer((int) editModeSetting));
		json_object_set_new(rootJ, "detectLoops", json_boolean(detectLoops));
		json_object_set_new(rootJ, "rescaleDisplay", json_boolean(rescaleDisplay));
		json_object_set_new(rootJ, "editRange", json_integer((int) editRange));
		json_object_set_new(rootJ, "stopAtLoop", json_boolean(stopAtLoop));
		json_object_set_new(rootJ, "oneShot", json_boolean(oneShot));
		json_object_set_new(rootJ, "stepWaits", json_boolean(stepWaits));
		json_object_set_new(rootJ, "idleOutput", json_integer((int) idleOutput));
		json_object_set_new(rootJ, "detect", json_boolean(detectSetting));
#ifdef METAMODULE
		json_object_set_new(rootJ, "colorBlind", json_boolean(colorBlind));
#endif
		json_object_set_new(rootJ, "stepsPerBar", json_integer(stepsPerBar));
		json_object_set_new(rootJ, "threshold", json_integer(thresholdIndex));
		json_object_set_new(rootJ, "slew", json_integer((int) slew));
		json_object_set_new(rootJ, "dir", json_integer(dirIndex));

		// A post the audio thread hasn't taken yet is the latest state (a
		// patch loaded with the engine stopped, say); else the snapshot
		shapes::StepSequence& s = jsonSeq;
		s = shapes::StepSequence();
		const Sources* k = nullptr;
		// Claimed while copied, so another thread's post can't land mid-copy
		int ready = 2;
		if (pendingState.compare_exchange_strong(ready, 1, std::memory_order_acq_rel)) {
			s = pending.seq;
			if (pendingHasTake) {
				uiSources = pending.src;
				k = &uiSources;
			}
			pendingState.store(2, std::memory_order_release);
		}
		else if (snapshot.read(uiSnapshot))
			s = uiSnapshot.seq;
		if (!k && sources.read(uiSources))
			k = &uiSources;
		sequenceToJson(rootJ, s);
		json_object_set_new(rootJ, "sequenceFolder", json_string(seqFolder.get().c_str()));
		json_object_set_new(rootJ, "sequence", json_string(currentSeq.get().c_str()));
		if (k && k->have) {
			int c = clamp(k->log.count, 0, shapes::kMaxEvents);
			json_t* timesJ = json_array();
			for (int i = 0; i < c; i++)
				json_array_append_new(timesJ, json_real(k->log.times[i]));
			json_object_set_new(rootJ, "logTimes", timesJ);
			json_object_set_new(rootJ, "logValues", floatArray(k->log.values, c));
			json_object_set_new(rootJ, "logEnd", json_real(k->logEnd));
		}
		return rootJ;
	}
	shapes::StepSequence jsonSeq;

	static int intOf(json_t* rootJ, const char* key, int lo, int hi, int fallback) {
		json_t* j = json_object_get(rootJ, key);
		if (!j || !json_is_integer(j))
			return fallback;
		int v = (int) json_integer_value(j);
		return v >= lo && v <= hi ? v : fallback;
	}

	static double numberOf(json_t* rootJ, const char* key, double fallback) {
		json_t* j = json_object_get(rootJ, key);
		if (!j || !json_is_number(j))
			return fallback;
		double v = json_number_value(j);
		return std::isfinite(v) ? v : fallback;
	}

	// The numbers in an array, up to max; anything else stops it there
	static int readArray(json_t* rootJ, const char* key, double* out, int max) {
		json_t* a = json_object_get(rootJ, key);
		if (!a || !json_is_array(a))
			return 0;
		int n = std::min((int) json_array_size(a), max);
		for (int i = 0; i < n; i++) {
			json_t* j = json_array_get(a, i);
			if (!j || !json_is_number(j) || !std::isfinite(json_number_value(j)))
				return i;
			out[i] = json_number_value(j);
		}
		return n;
	}

	// Params restored from a patch, a preset or an undo step aren't turns
	void fromJson(json_t* rootJ) override {
		rereference.store(true);
		Module::fromJson(rootJ);
		rereference.store(true);
	}

	void dataFromJson(json_t* rootJ) override {
		recordButtons = (Buttons) intOf(rootJ, "recordButtons", 0, 1, 0);
		editModeSetting = (shapes::EditMode) intOf(rootJ, "editMode", 0, 2, (int) shapes::EditMode::Chromatic);
		json_t* loopsJ = json_object_get(rootJ, "detectLoops");
		detectLoops = loopsJ ? json_is_true(loopsJ) : true;
		json_t* rescaleJ = json_object_get(rootJ, "rescaleDisplay");
		rescaleDisplay = !rescaleJ || json_is_true(rescaleJ);
		// Missing (patches from before the setting returned): +-10 V, as they played
		editRange = (shapes::Range) intOf(rootJ, "editRange", 0, (int) shapes::Range::kNumRanges - 1, (int) shapes::Range::Bipolar10);
		json_t* stopJ = json_object_get(rootJ, "stopAtLoop");
		stopAtLoop = stopJ && json_is_true(stopJ);
		json_t* shotJ = json_object_get(rootJ, "oneShot");
		oneShot = shotJ && json_is_true(shotJ);
		json_t* waitsJ = json_object_get(rootJ, "stepWaits");
		stepWaits = !waitsJ || json_is_true(waitsJ);
		idleOutput = (shapes::IdleOutput) intOf(rootJ, "idleOutput", 0, 2, (int) shapes::IdleOutput::Zero);
		json_t* detectJ = json_object_get(rootJ, "detect");
		detectSetting = !detectJ || json_is_true(detectJ);
#ifdef METAMODULE
		colorBlind = json_is_true(json_object_get(rootJ, "colorBlind"));
#endif
		int spb = intOf(rootJ, "stepsPerBar", 1, 16, 16);
		stepsPerBar = 16;
		for (int c : kStepsPerBarChoices)
			if (c == spb)
				stepsPerBar = c;
		thresholdIndex = intOf(rootJ, "threshold", 0, (int) LENGTHOF(kThresholds) - 1, kDefaultThreshold);
		slew = (shapes::SlewTolerance) intOf(rootJ, "slew", 0, 2, 0);
		dirIndex = intOf(rootJ, "dir", 0, 3, 0);
		json_t* folderJ = json_object_get(rootJ, "sequenceFolder");
		seqFolder.set(folderJ && json_is_string(folderJ) ? json_string_value(folderJ) : "");
		json_t* seqJ = json_object_get(rootJ, "sequence");
		currentSeq.set(seqJ && json_is_string(seqJ) ? json_string_value(seqJ) : "");
		seqRescan.store(true);
		// A menu undo step: settings only
		json_t* j = json_object_get(rootJ, "keepSequence");
		if (j && json_is_true(j))
			return;

		Take& t = loadTake;
		t = Take();
		parseSequence(rootJ, t.seq);
		parseLog(rootJ, t.src);
		// The rebuild items' sequences come from the recording
		if (t.src.log.count > 0) {
			shapes::analyze(t.src.log, t.src.logEnd, loadAnalysis);
			if (loadAnalysis.status != shapes::AnalysisStatus::NotStepped) {
				t.src.untrimmed = loadAnalysis.untrimmed;
				t.src.raw = loadAnalysis.raw;
				t.src.have = true;
			}
		}
		// Loads aren't history steps of ours (Rack makes its own where they are)
		committed = t.seq;
		committedSources = std::make_shared<Sources>(t.src);
		post(nullptr, &t, true);
		rereference.store(true);
	}

	// Missing or bad data gives an empty sequence; longer arrays are cut to fit
	void parseSequence(json_t* rootJ, shapes::StepSequence& s) {
		std::vector<double> buf(shapes::kMaxSet);
		s = shapes::StepSequence();
		s.tempoBpm = std::clamp(numberOf(rootJ, "tempoBpm", 120.0), 1.0, 1000.0);
		// Missing (an older patch) or bad: 0, and playback falls back to tempoBpm
		double ref = numberOf(rootJ, "refBpm", 0.0);
		s.refBpm = ref > 0.0 ? shapeui::bpmOf((float) ref) : 0.0;
		s.swing = clamp((float) numberOf(rootJ, "swing", 0.5), 0.5f, 0.75f);
		json_t* gridJ = json_object_get(rootJ, "grid");
		s.grid = !gridJ || !json_is_false(gridJ);
		int n = readArray(rootJ, "values", buf.data(), shapes::kMaxSteps);
		for (int i = 0; i < n; i++)
			s.values[i] = clamp((float) buf[i], -10.f, 10.f);
		s.count = n;
		// A step at the stored tempo stands in for a missing duration
		float step = (float) (60.0 / (4.0 * s.tempoBpm));
		int d = readArray(rootJ, "durations", buf.data(), n);
		for (int i = 0; i < n; i++)
			s.durations[i] = i < d && buf[i] > 0.0 ? (float) std::min(buf[i], 3600.0) : step;
		// Re-added one by one, so the set is sorted and spaced as edits expect
		int m = readArray(rootJ, "set", buf.data(), shapes::kMaxSet);
		if (m == 0)
			shapes::resetMatchingSet(s);
		for (int i = 0; i < m; i++)
			shapes::addToSet(s, clamp((float) buf[i], -10.f, 10.f));
		// Missing (an older patch or file): every trigger on. Without trigRow the
		// dots show when a step's trigger is off.
		json_t* offJ = json_object_get(rootJ, "trigOff");
		size_t k;
		json_t* iJ;
		if (json_is_array(offJ))
			json_array_foreach(offJ, k, iJ) {
				if (json_is_integer(iJ) && json_integer_value(iJ) >= 0 && json_integer_value(iJ) < n)
					s.trigOff[json_integer_value(iJ)] = true;
			}
		json_t* rowJ = json_object_get(rootJ, "trigRow");
		s.trigRow = json_is_boolean(rowJ) ? json_is_true(rowJ) : shapes::anyTrigOff(s);
	}

	// A log whose times run backward is dropped; times are capped at a day-ish
	void parseLog(json_t* rootJ, Sources& t) {
		std::vector<double> times(shapes::kMaxEvents), values(shapes::kMaxEvents);
		int nt = readArray(rootJ, "logTimes", times.data(), shapes::kMaxEvents);
		int nv = readArray(rootJ, "logValues", values.data(), shapes::kMaxEvents);
		int n = std::min(nt, nv);
		double end = numberOf(rootJ, "logEnd", n > 0 ? times[n - 1] : 0.0);
		for (int i = 0; i < n; i++) {
			if (times[i] < 0.0 || (i > 0 && times[i] < times[i - 1]))
				return;
			times[i] = std::min(times[i], kMaxLogSeconds);
		}
		end = std::min(end, kMaxLogSeconds);
		if (n > 0 && end < times[n - 1])
			end = times[n - 1];
		for (int i = 0; i < n; i++) {
			t.log.times[i] = times[i];
			t.log.values[i] = clamp((float) values[i], -10.f, 10.f);
		}
		t.log.count = n;
		t.logEnd = end;
	}

	// Saved sequences, all on the UI thread

	static std::string defaultSeqFolder() {
#ifdef METAMODULE
		// On the card, else a USB drive; "" with neither
		return driveFolder("RobotBoy/Mockingbird");
#else
		return asset::user("RobotBoy/Mockingbird");
#endif
	}

	// The saved folder if it's still there, else the default
	std::string sequenceFolder() {
		std::string f = seqFolder.get();
		return !f.empty() && isFolder(f) ? f : defaultSeqFolder();
	}

	bool writeSequenceFile(const std::string& path, const shapes::StepSequence& s) {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "mockingbirdSequence", json_integer(1));
		sequenceToJson(rootJ, s);
		// A loaded file shows the dots only when a step's trigger is off
		json_object_del(rootJ, "trigRow");
		char* text = json_dumps(rootJ, JSON_INDENT(2) | JSON_REAL_PRECISION(9));
		json_decref(rootJ);
		if (!text)
			return false;
		FILE* f = std::fopen(path.c_str(), "wb");
		size_t len = std::strlen(text);
		bool ok = f && std::fwrite(text, 1, len, f) == len;
		ok = f && std::fclose(f) == 0 && ok;
		std::free(text);
		return ok;
	}

	// False for anything that isn't a sequence with steps
	bool readSequenceFile(const std::string& path, shapes::StepSequence& s) {
		json_error_t error;
		json_t* rootJ = json_load_file(path.c_str(), 0, &error);
		if (!rootJ)
			return false;
		bool ok = json_is_object(rootJ) && json_object_get(rootJ, "mockingbirdSequence");
		if (ok)
			parseSequence(rootJ, s);
		json_decref(rootJ);
		return ok && s.count > 0;
	}

	void scanSequences() {
		std::string dir = sequenceFolder();
		seqEntries.clear();
		for (const std::string& file : shapes::sortedPresetNames(fileNames(dir))) {
			SeqEntry e;
			if (!readSequenceFile(system::join(dir, file), e.seq))
				continue;
			e.name = system::getStem(file);
			e.file = file;
			seqEntries.push_back(std::move(e));
		}
		seqDir = dir;
		titleStale = true;
	}

	// The file work's own view of the snapshot (on MetaModule it runs on the
	// worker, alongside GUI code that uses uiSnapshot): the latest whole
	// read. A read that meets a write keeps the last one, which is at most a
	// pass old, so a press is never lost to it.
	MockingbirdSnapshot fileSnapshot, fileRead;
	bool haveFileSnapshot = false;
	bool readFileSnapshot() {
		if (snapshot.read(fileRead)) {
			fileSnapshot = fileRead;
			haveFileSnapshot = true;
		}
		return haveFileSnapshot;
	}

	// The sequence as SAVE would keep it, from the latest snapshot; false
	// while a recording is under way or its result is on its way
	bool savedForm(shapes::StepSequence& out, bool& busy) {
		busy = false;
		if (!readFileSnapshot())
			return false;
		if (fileSnapshot.recording || fileSnapshot.analysing || pendingState.load(std::memory_order_acquire) != 0) {
			busy = true;
			return false;
		}
		out = shapes::sequenceToSave(fileSnapshot.seq, fileSnapshot.length);
		return true;
	}
	shapes::StepSequence uiSaved;

	// The listed file holding these steps, the current one if it does; -1 for none
	int matchingSequence(const shapes::StepSequence& s) {
		std::string current = currentSeq.get();
		int first = -1;
		for (int i = 0; i < (int) seqEntries.size(); i++) {
			if (!shapes::sameSteps(seqEntries[i].seq, s))
				continue;
			if (seqEntries[i].name == current)
				return i;
			if (first < 0)
				first = i;
		}
		return first;
	}

	int currentIndex() {
		std::string current = currentSeq.get();
		for (int i = 0; i < (int) seqEntries.size(); i++)
			if (seqEntries[i].name == current)
				return i;
		return -1;
	}

	void showMessage(const std::string& text) {
		message.set(text, system::getTime() + kMessageSeconds);
	}

	// Previous / Next. The folder is listed again first, so files added since show up.
	void stepSequence(int delta) {
		bool busy;
		if (!savedForm(uiSaved, busy)) {
			if (busy)
				showMessage("RECORDING");
			return;
		}
		scanSequences();
		if (seqEntries.empty()) {
			showMessage("NO SAVED SEQUENCES");
			return;
		}
		int i = shapes::stepIndex(matchingSequence(uiSaved), currentIndex(), (int) seqEntries.size(), delta);
		const SeqEntry& e = seqEntries[i];
		// A whole take with no recording; every saved step plays
		seqLoadTake = Take();
		seqLoadTake.seq = e.seq;
		lengthToFull();
		if (!tryPost(nullptr, &seqLoadTake, false, true)) {
			// Busy: the press waits for the next pass
			seqStepRequest.fetch_add(delta);
			return;
		}
		currentSeq.set(e.name);
		seqDeleteArmed.clear();
		message.set("", 0.0);
		titleStale = true;
	}

	// Saves to path unless a file in the same folder already holds these
	// steps: SAVE then just names it, and Save as (named) renames that file
	void saveTo(std::string path, bool named) {
		bool busy;
		if (!savedForm(uiSaved, busy)) {
			if (busy)
				showMessage("RECORDING");
			return;
		}
		if (uiSaved.count <= 0) {
			showMessage("NOTHING TO SAVE");
			return;
		}
		if (string::lowercase(system::getExtension(path)) != ".json")
			path += ".json";
		scanSequences();
		int match = system::getDirectory(path) == seqDir ? matchingSequence(uiSaved) : -1;
		std::string replaced;
		if (match >= 0) {
			const SeqEntry& m = seqEntries[match];
			if (!named) {
				currentSeq.set(m.name);
				titleStale = true;
				showMessage("ALREADY SAVED: " + m.name);
				return;
			}
			if (string::lowercase(m.file) != string::lowercase(system::getFilename(path)))
				replaced = system::join(seqDir, m.file);
		}
		if (!writeSequenceFile(path, uiSaved)) {
			showMessage("SAVE FAILED");
			return;
		}
		if (!replaced.empty())
			system::remove(replaced);
		std::string stem = system::getStem(path);
		currentSeq.set(stem);
		showMessage("SAVED " + stem);
		scanSequences();
	}

	// SAVE: no dialog, the next free name in the folder
	void quickSave() {
		std::string dir = sequenceFolder();
		if (!ensureDirectory(dir)) {
			showMessage("SAVE FAILED");
			return;
		}
		saveTo(system::join(dir, shapes::nextSequenceName(fileNames(dir))), false);
	}

	// Save as's choice: the folder it's in is the one to use from now on
	void saveChosen(const std::string& chosen) {
		std::string folder = system::getDirectory(chosen);
		seqFolder.set(folder == defaultSeqFolder() ? "" : folder);
		saveTo(chosen, true);
	}

#ifdef METAMODULE
	// File thread: opens the firmware's browser; its choice comes back
	// through postDialogPath, and the file thread saves it
	void saveAs() {
		std::string dir = dialogFolder(sequenceFolder());
		if (dir.empty()) {
			showMessage("NO CARD OR DRIVE");
			return;
		}
		std::string name = shapes::nextSequenceName(fileNames(dir));
		osdialog_filters* filters = osdialog_filters_parse("Mockingbird sequence:json");
		async_osdialog_file(OSDIALOG_SAVE, dir.c_str(), name.c_str(), filters, [this](char* path) {
			if (!path)
				return;
			postDialogPath(path);
			std::free(path);
		});
		osdialog_filters_free(filters);
	}

	// GUI context: the browser's choice, for the file thread
	void postDialogPath(const char* path) {
		int expected = 0;
		if (!dialogState.compare_exchange_strong(expected, 1)) {
			showMessage("BUSY");
			return;
		}
		dialogPath = path;
		dialogState.store(2, std::memory_order_release);
	}
#else
	void saveAs() {
		std::string dir = dialogFolder(sequenceFolder());
		std::string name = shapes::nextSequenceName(fileNames(dir));
		osdialog_filters* filters = osdialog_filters_parse("Mockingbird sequence:json");
		char* path = osdialog_file(OSDIALOG_SAVE, dir.c_str(), name.c_str(), filters);
		osdialog_filters_free(filters);
		if (!path)
			return;
		std::string chosen = path;
		std::free(path);
		saveChosen(chosen);
	}
#endif

	// The first press asks for a second within kMessageSeconds; the second
	// deletes the file holding these steps. The sequence stays.
	void deletePress() {
		bool busy;
		if (!savedForm(uiSaved, busy)) {
			if (busy)
				showMessage("RECORDING");
			return;
		}
		scanSequences();
		int i = matchingSequence(uiSaved);
		if (i < 0) {
			showMessage("NO SEQUENCE TO DELETE");
			return;
		}
		const SeqEntry& e = seqEntries[i];
		double now = system::getTime();
		if (seqDeleteArmed != e.name || now >= seqDeleteArmedUntil) {
			seqDeleteArmed = e.name;
			seqDeleteArmedUntil = now + kMessageSeconds;
			showMessage("PRESS AGAIN TO DELETE");
			return;
		}
		seqDeleteArmed.clear();
		std::string name = e.name;
		if (!system::remove(system::join(seqDir, e.file))) {
			showMessage("DELETE FAILED");
			return;
		}
		showMessage("DELETED " + name);
		scanSequences();
	}

	// The audio thread's analysis results, as footer text
	void serviceStatus(double now) {
		uint32_t s = statusSerial.load(std::memory_order_acquire);
		if (s == seenStatus)
			return;
		seenStatus = s;
		int loop = statusLoop.load(std::memory_order_relaxed);
		int swing = statusSwing.load(std::memory_order_relaxed);
		// A step is a 16th by definition, so the grid is always 1/16
		std::string swingText = swing != 50 ? string::f(" SWING %d%%", swing) : "";
		std::string text;
		switch ((StatusCode) statusCode.load(std::memory_order_relaxed)) {
			case StatusCode::NotStepped: text = "NOT STEPPED"; break;
			case StatusCode::Full: text = "FULL"; break;
			case StatusCode::Capped: text = string::f("%d MAX", shapes::kMaxSteps); break;
			case StatusCode::NoClock: text = "NO CLOCK FOUND"; break;
			case StatusCode::Loop: text = string::f("LOOP: %d", loop) + swingText; break;
			case StatusCode::Grid: text = "GRID 1/16" + swingText; break;
			case StatusCode::TooLong: text = "SEQUENCE TOO LONG"; break;
			default: return;
		}
		message.set(text, now + kMessageSeconds);
	}

	// The file work: each frame from the widget (VCV), or the file thread (MetaModule)
	void serviceSequences() {
#ifdef METAMODULE
		serviceStatus(system::getTime());
		if (dialogState.load(std::memory_order_acquire) == 2) {
			std::string chosen = dialogPath;
			dialogState.store(0, std::memory_order_release);
			saveChosen(chosen);
		}
		if (saveAsRequest.exchange(false))
			saveAs();
#endif
		if (seqRescan.exchange(false))
			scanSequences();
		if (seqSaveRequest.exchange(0) > 0)
			quickSave();
		if (seqDeleteRequest.exchange(0) > 0)
			deletePress();
		// Presses on both cancel out
		int delta = seqStepRequest.exchange(0);
		if (delta != 0)
			stepSequence(delta > 0 ? 1 : -1);
		// The name on the display, worked out again only when something changed
		bool busy;
		if (!readFileSnapshot())
			return;
		if (!titleStale && fileSnapshot.serial == titleSerial && fileSnapshot.length == titleLength)
			return;
		if (!savedForm(uiSaved, busy)) {
			if (busy)
				seqTitle.set("");
			return;
		}
		titleSerial = fileSnapshot.serial;
		titleLength = fileSnapshot.length;
		titleStale = false;
		int i = uiSaved.count > 0 ? matchingSequence(uiSaved) : -1;
		seqTitle.set(i >= 0 ? seqEntries[i].name : "");
	}
};

// The whole sequence, and its recording, before and after a run of changes
#ifndef METAMODULE
// MetaModule has no history: there only the menu Undo steps back
struct SequenceChangeAction : history::ModuleAction {
	shapes::StepSequence before, after;
	std::shared_ptr<const Sources> beforeSources, afterSources;
	// LENGTH, when the change turned it (ADD, a sequence load)
	bool hasLength = false;
	float lengthBefore = 1.f, lengthAfter = 1.f;
	void apply(const shapes::StepSequence& s, const std::shared_ptr<const Sources>& src, float length) {
		Mockingbird* m = dynamic_cast<Mockingbird*>(APP->engine->getModule(moduleId));
		if (!m || !src)
			return;
		if (hasLength)
			m->params[Mockingbird::LENGTH_PARAM].setValue(length);
		// Set first, so the change it causes isn't pushed again
		m->committed = s;
		m->committedSources = src;
		// Edits leave the recording alone; a new recording or a menu Undo doesn't
		if (beforeSources == afterSources)
			m->post(&s, nullptr);
		else {
			m->historyTake.seq = s;
			m->historyTake.src = *src;
			m->post(nullptr, &m->historyTake);
		}
	}
	void undo() override {
		apply(before, beforeSources, lengthBefore);
	}
	void redo() override {
		apply(after, afterSources, lengthAfter);
	}
};
#endif


// Columns logged while recording, as Lyrebird's record colour
static NVGcolor recColor() {
	return nvgRGB(0xff, 0x5f, 0x95);
}

// A loop found while recording: a brighter pink, near white
static NVGcolor flashColor() {
	return nvgRGB(0xff, 0xe4, 0xee);
}

// How long a found loop shows, and the fade back at its end
static constexpr double kFlashSeconds = 1.0;
static constexpr double kFlashFadeSeconds = 0.3;
// How long the screen flashes when ADD is refused
static constexpr double kAlertSeconds = 0.6;
// How long a Chick channel's edit holds the readout
static constexpr double kChickReadoutSeconds = 2.0;

// The sequence as columns, a page at a time, with the selected step's value
struct MockingbirdDisplay : shapeui::Screen {
	Mockingbird* module = nullptr;
	// The last snapshot read whole (kept when a read meets a write)
	MockingbirdSnapshot snap;
	bool havePreview = false;
	static constexpr float kText = shapeui::kTextScale;
	// The playback scale shown, kept between frames (see stickyRange)
	shapes::ViewRange shownRange;
	bool haveShownRange = false;
	// The flash: the serial last seen (the first read only takes it, so a
	// display made later doesn't flash an old loop) and when it changed
	uint32_t seenFlash = 0;
	bool flashSeeded = false;
	double flashAt = -1e9;
	uint32_t seenChickEdit = 0;
	bool chickSeeded = false;
	double chickEditAt = -1e9;
	// ADD refused: the screen flashes red (seeded like the loop flash)
	uint32_t seenAlert = 0;
	bool alertSeeded = false;
	double alertAt = -1e9;

	// The module browser's picture: a 16-step minor riff, step 5 selected
	void makePreview() {
		static const int semis[16] = {0, 3, 7, 10, 12, 7, 3, 5, 0, -2, 3, 7, 14, 10, 7, 5};
		snap = MockingbirdSnapshot();
		shapes::StepSequence& s = snap.seq;
		s.count = 16;
		for (int i = 0; i < 16; i++) {
			s.values[i] = semis[i] / 12.f;
			s.durations[i] = 0.125f;
		}
		shapes::resetMatchingSet(s);
		snap.length = 16;
		snap.selection = 4;
		snap.playhead = 9;
		havePreview = true;
	}

	// Spelled out where the header has room (VCV), short otherwise (MetaModule)
	static const char* clockName(ClockSource c, bool full) {
		switch (c) {
			case ClockSource::Trigger: return full ? "TRIGGER" : "TRIG";
			case ClockSource::Detect: return "DETECT";
			default: return "CLOCK";
		}
	}

	static const char* modeName(shapes::EditMode m, bool full) {
		switch (m) {
			case shapes::EditMode::Continuous: return full ? "CONTINUOUS" : "CONT";
			case shapes::EditMode::Matching: return full ? "MATCHING" : "MATCH";
			default: return full ? "CHROMATIC" : "CHROM";
		}
	}

	static const char* directionName(int d, bool full) {
		switch (d) {
			case 1: return full ? "PING-PONG" : "PING";
			case 2: return full ? "RANDOM" : "RAND";
			case 3: return full ? "REVERSE" : "REV";
			default: return full ? "FORWARD" : "FWD";
		}
	}

	// Volts in Continuous, a note and cents otherwise
	static std::string valueText(float v, shapes::EditMode mode) {
		if (!std::isfinite(v))
			v = 0.f;
		if (mode == shapes::EditMode::Continuous)
			return string::f("%+.3fV", v);
		char buf[24];
		shapes::noteName(v, buf, sizeof(buf));
		return buf;
	}

	void drawScreen(NVGcontext* vg) override {
		if (module)
			module->snapshot.read(snap);
		else if (!havePreview)
			makePreview();
		const MockingbirdSnapshot& s = snap;
		double now = system::getTime();

		// A loop found while recording shows in place of the plot, then fades back
		if (!flashSeeded) {
			seenFlash = s.flashSerial;
			flashSeeded = true;
		}
		else if (s.flashSerial != seenFlash) {
			seenFlash = s.flashSerial;
			flashAt = now;
		}
		float flash = 0.f;
		double flashAge = now - flashAt;
		if (s.flashCount > 0 && flashAge >= 0.0 && flashAge < kFlashSeconds)
			flash = (float) std::min(1.0, (kFlashSeconds - flashAge) / kFlashFadeSeconds);

		const float pad = mm2px(2.f);
		const float headerY = mm2px(4.6f), readoutY = mm2px(4.6f + 3.4f * kText);
		// The plot starts 2.8 mm under the readout, leaving a band for SELECT's tick
		const float gx = pad, gy = readoutY + mm2px(2.8f), gw = box.size.x - 2 * pad;
		float gh = box.size.y - mm2px(8.f) - gy;

		// While recording, the newest events and their own range; else the sequence, a page at a time
		bool rec = s.recording;
		int count, first, shown, sel = -1;
		const float* vals;
		shapes::ViewRange r;
		if (rec) {
			count = std::max(s.logCount, 0);
			first = s.recFirst;
			shown = clamp(s.recShown, 0, shapes::kViewSteps);
			vals = s.recValues;
			r = shapes::viewRange(vals, shown);
			haveShownRange = false;
		}
		else {
			count = clamp(s.seq.count, 0, shapes::kMaxSteps);
			sel = clamp(s.selection, 0, std::max(count - 1, 0));
			first = shapes::viewStart(count, sel);
			shown = std::min(count - first, shapes::kViewSteps);
			vals = s.seq.values + first;
			if (module && !module->rescaleDisplay) {
				// Fixed: the Range setting, which EDIT can't leave
				r.lo = (float) module->editLo();
				r.hi = (float) module->editHi();
				haveShownRange = false;
			}
			else {
				// The whole sequence's range, so pages share a scale; it sticks
				// while edits stay inside it
				r = shapes::stickyRange(shownRange, haveShownRange, shapes::viewRange(s.seq.values, count), kScaleSlack);
				shownRange = r;
				haveShownRange = true;
			}
		}
		// The Chick cursor that edits each step shown (cursorSteps holds only
		// the steps a cursor owns, so there's one at most)
		int chicks = rec ? 0 : clamp(s.chickCount, 0, chick::kMaxChicks);
		int ownedBy[shapes::kViewSteps];
		std::fill(ownedBy, ownedBy + shapes::kViewSteps, -1);
		for (int i = 0; i < chicks * chick::kChannels; i++) {
			int j = s.cursorSteps[i] - first;
			if (j >= 0 && j < shown)
				ownedBy[j] = i;
		}
		// A Chick channel on the selected step edits it, so only its color shows there
		bool selOwnedByChick = !rec && sel >= first && sel < first + shown && ownedBy[sel - first] >= 0;
		// With more than one Chick, which one edits a step: a run of kRunSteps or
		// more steps edited by one Chick gets a bracket under the plot with its
		// number; any other step it edits, its number by the column
		struct Run {
			int chick, from, to;
		};
		Run runs[shapes::kViewSteps / kRunSteps];
		int runCount = 0;
		bool inRun[shapes::kViewSteps] = {};
		for (int j = 0; chicks > 1 && j < shown;) {
			if (ownedBy[j] < 0) {
				j++;
				continue;
			}
			int k = ownedBy[j] / chick::kChannels, end = j;
			while (end + 1 < shown && ownedBy[end + 1] >= 0 && ownedBy[end + 1] / chick::kChannels == k)
				end++;
			if (end - j + 1 >= kRunSteps && runCount < (int) (sizeof(runs) / sizeof(runs[0]))) {
				runs[runCount++] = {k, j, end};
				std::fill(inRun + j, inRun + end + 1, true);
			}
			j = end + 1;
		}
		// The brackets take a row from the plot's foot, and once STEP TRIG has
		// been used the trigger dots take one above them
		const float bracketPx = mm2px(2.8f * kText);
		if (runCount > 0)
			gh -= bracketPx + mm2px(0.6f);
		const bool dots = !rec && count > 0 && s.seq.trigRow;
		const float dotRowPx = mm2px(1.6f), dotsFoot = dots ? dotRowPx + mm2px(0.6f) : 0.f;
		gh -= dotsFoot;
		const float dotY = gy + gh + mm2px(0.3f) + 0.5f * dotRowPx;
		const float bracketY = gy + gh + dotsFoot + mm2px(0.3f) + 0.5f * bracketPx;
		float span = r.hi - r.lo;
		auto yOf = [&](float v) {
			if (!std::isfinite(v))
				v = 0.f;
			return gy + gh * (r.hi - clamp(v, r.lo, r.hi)) / span;
		};

		nvgSave(vg);
		bool plot = true;
		// Once a loop is confirmed while recording, its steps stay lit: the first
		// n of the recording, or the newest n once those have scrolled off the view
		int flashN = rec ? clamp(s.liveLoop, 0, count) : 0;
		int flashFrom = first < flashN ? 0 : count - flashN;
		auto flashing = [&](int i) {
			int k = first + i;
			return k >= flashFrom && k < flashFrom + flashN;
		};

		// Matching mode: the values edits snap to
		if (plot && !rec && count > 0 && s.editMode == shapes::EditMode::Matching) {
			nvgBeginPath(vg);
			for (int i = 0; i < clamp(s.seq.setCount, 0, shapes::kMaxSet); i++) {
				float v = s.seq.set[i];
				if (v < r.lo || v > r.hi)
					continue;
				nvgMoveTo(vg, gx, yOf(v));
				nvgLineTo(vg, gx + gw, yOf(v));
			}
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(shapeui::gridColor()));
			nvgStroke(vg);
		}
		// 0 V, where it falls inside the range
		if (plot && shown > 0 && r.lo < 0.f && r.hi > 0.f) {
			nvgBeginPath(vg);
			nvgMoveTo(vg, gx, yOf(0.f));
			nvgLineTo(vg, gx + gw, yOf(0.f));
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(shapeui::dividerColor()));
			nvgStroke(vg);
		}

		// Columns from 0 V (or the edge nearest it); a value at the base still
		// shows as a thin bar. Short sequences sit close together, centred.
		int slots = std::max(std::min(count, shapes::kViewSteps), 1);
		float slotW = std::min(gw / slots, mm2px(7.f));
		float x0 = gx + 0.5f * (gw - slotW * slots);
		float colW = std::min(slotW * 0.7f, mm2px(5.f));
		float baseY = yOf(r.base()), minH = mm2px(0.35f);
		auto columnSpan = [&](int i, float& top, float& bottom) {
			float y = yOf(vals[i]);
			top = std::min(y, baseY);
			bottom = std::max(y, baseY);
			if (bottom - top < minH) {
				top = y - 0.5f * minH;
				bottom = top + minH;
			}
		};
		auto column = [&](int i) {
			float top, bottom;
			columnSpan(i, top, bottom);
			nvgRect(vg, x0 + slotW * (i + 0.5f) - 0.5f * colW, top, colW, bottom - top);
		};
		// Playback in blue: the steps played, then the rest dimmed; recording in pink
		const NVGcolor white = nvgRGB(0xff, 0xff, 0xff);
		const NVGcolor blue = nvgRGB(0x5f, 0xb4, 0xff);
		int length = (s.length > 0) ? std::min(s.length, count) : count;
		if (plot && rec) {
			for (int pass = 0; pass < 2; pass++) {
				nvgBeginPath(vg);
				for (int i = 0; i < shown; i++)
					if (flashing(i) == (pass == 1))
						column(i);
				NVGcolor c = pass == 0 ? recColor() : flashColor();
				nvgFillColor(vg, shapeui::screenColor(c));
				nvgFill(vg);
			}
		}
		else if (plot) {
			for (int pass = 0; pass < 2; pass++) {
				nvgBeginPath(vg);
				for (int i = 0; i < shown; i++)
					if (first + i != sel && ownedBy[i] < 0 && (first + i < length) == (pass == 0))
						column(i);
				nvgFillColor(vg, shapeui::screenColor(pass == 0 ? blue : nvgTransRGBAf(blue, 0.3f)));
				nvgFill(vg);
			}

			if (!selOwnedByChick && sel >= first && sel < first + shown) {
				nvgBeginPath(vg);
				column(sel - first);
				// Dimmed past LENGTH, like the other steps there
				nvgFillColor(vg, shapeui::screenColor(sel < length ? white : nvgTransRGBAf(white, 0.45f)));
				nvgFill(vg);
			}

			// Chick cursors: the whole column in the channel's color
			for (int j = 0; j < shown; j++) {
				if (ownedBy[j] < 0)
					continue;
				NVGcolor c = chick::color(ownedBy[j] % chick::kChannels);
				nvgBeginPath(vg);
				column(j);
				nvgFillColor(vg, shapeui::screenColor(first + j < length ? c : nvgTransRGBAf(c, 0.45f)));
				nvgFill(vg);
			}
		}

		// Empty: no text, just 16 faint column outlines on the baseline
		if (plot && !rec && count == 0) {
			float w = gw / 16.f, cw = std::min(w * 0.7f, mm2px(5.f)), ch = gh * 0.5f;
			nvgBeginPath(vg);
			for (int i = 0; i < 16; i++)
				nvgRect(vg, gx + w * (i + 0.5f) - 0.5f * cw, gy + gh - ch, cw, ch);
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::inkColor(), 0.12f)));
			nvgStroke(vg);
		}

		// SELECT's step: a white tick in the band above the plot, also when a
		// Chick holds the step (STEP TRIG and the readout act on SELECT's step)
		if (plot && !rec && count > 0 && sel >= first && sel < first + shown) {
			nvgBeginPath(vg);
			nvgRect(vg, x0 + slotW * (sel - first + 0.5f) - 0.5f * colW, gy - mm2px(1.2f), colW, mm2px(0.5f));
			nvgFillColor(vg, shapeui::screenColor(white));
			nvgFill(vg);
		}

		// Trigger dots under the columns: filled where the step sends TRIG OUT,
		// hollow where STEP TRIG turned it off; SELECT's step's in white
		if (plot && dots) {
			float rad = 0.5f * std::min(colW * 0.6f, dotRowPx), stroke = mm2px(0.2f);
			for (int i = 0; i < shown; i++) {
				int step = first + i;
				bool selected = step == sel;
				NVGcolor c = selected ? white : blue;
				if (step >= length)
					c = nvgTransRGBAf(c, selected ? 0.45f : 0.3f);
				float cx = x0 + slotW * (i + 0.5f);
				nvgBeginPath(vg);
				if (s.seq.trigOff[step]) {
					nvgCircle(vg, cx, dotY, std::max(rad - 0.5f * stroke, 0.5f));
					nvgStrokeWidth(vg, stroke);
					nvgStrokeColor(vg, shapeui::screenColor(c));
					nvgStroke(vg);
				}
				else {
					nvgCircle(vg, cx, dotY, rad);
					nvgFillColor(vg, shapeui::screenColor(c));
					nvgFill(vg);
				}
			}
		}

		// Playhead: a small marker under the playing column
		int play = s.playhead - first;
		if (plot && !rec && count > 0 && play >= 0 && play < shown) {
			// Under the brackets or the dots when there are any
			float cx = x0 + slotW * (play + 0.5f), w = mm2px(0.9f);
			float ty = runCount > 0 ? bracketY + 0.5f * bracketPx + mm2px(0.4f)
			           : dots      ? dotY + 0.5f * dotRowPx + mm2px(0.4f)
			                       : gy + gh + mm2px(0.6f);
			nvgBeginPath(vg);
			nvgMoveTo(vg, cx, ty);
			nvgLineTo(vg, cx + w, ty + mm2px(1.2f));
			nvgLineTo(vg, cx - w, ty + mm2px(1.2f));
			nvgClosePath(vg);
			nvgFillColor(vg, shapeui::screenColor(nvgRGB(0xff, 0xff, 0xff)));
			nvgFill(vg);
		}
		nvgRestore(vg);

		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);

		// Who edits each column, as text by the 0 line on the side away from the
		// column, in its color: with more than one Chick, the Chick's number
		// where no bracket says it; in color-blind mode also E for EDIT's step
		// and the channel number for a Chick's (the Chick's number then
		// underlined, to tell the two apart). More than one stacks away from the line.
		// With no room there (the line at the plot's edge) they go inside the
		// column in the screen's color, or past its end if it's too short.
		bool colorBlind = module && module->colorBlindOn();
		if ((colorBlind || chicks > 1) && plot && !rec && count > 0) {
			const float labelPx = mm2px(2.2f * kText), lh = labelPx, gap = mm2px(0.4f);
			shapeui::fontSize(vg, labelPx);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			for (int j = 0; j < shown; j++) {
				int step = first + j;
				struct Label {
					std::string text;
					NVGcolor color;
					bool underline;
				};
				Label labels[3];
				int n = 0;
				if (colorBlind && step == sel && !selOwnedByChick)
					labels[n++] = {"E", white, false};
				if (int i = ownedBy[j]; i >= 0) {
					NVGcolor c = chick::color(i % chick::kChannels);
					if (colorBlind)
						labels[n++] = {string::f("%d", i % chick::kChannels + 1), c, false};
					if (chicks > 1 && !inRun[j])
						labels[n++] = {string::f("%d", i / chick::kChannels + 1), c, colorBlind};
				}
				if (n == 0)
					continue;
				float top, bottom;
				columnSpan(j, top, bottom);
				bool up = vals[j] >= r.base();
				float need = gap + n * lh;
				// dir: +1 stacks downward from start, -1 upward
				float start = up ? bottom + gap : top - gap;
				float dir = up ? 1.f : -1.f;
				bool inside = false;
				if (up ? start + n * lh > gy + gh : start - n * lh < gy) {
					if (bottom - top >= need) {
						inside = true;
						start = up ? bottom - gap : top + gap;
						dir = -dir;
					}
					else {
						start = up ? top - gap : bottom + gap;
						dir = -dir;
					}
				}
				float cx = x0 + slotW * (j + 0.5f);
				for (int k = 0; k < n; k++) {
					NVGcolor c = inside ? shapeui::backgroundColor() : labels[k].color;
					if (step >= length)
						c = nvgTransRGBAf(c, 0.45f);
					nvgFillColor(vg, shapeui::screenColor(c));
					float cy = start + dir * lh * (k + 0.5f);
					nvgText(vg, cx, cy, labels[k].text.c_str(), nullptr);
					if (labels[k].underline) {
						float b[4];
						nvgTextBounds(vg, cx, cy, labels[k].text.c_str(), nullptr, b);
						float uy = cy + 0.42f * labelPx;
						nvgBeginPath(vg);
						nvgMoveTo(vg, b[0], uy);
						nvgLineTo(vg, b[2], uy);
						nvgStrokeWidth(vg, mm2px(0.2f));
						nvgStrokeColor(vg, shapeui::screenColor(c));
						nvgStroke(vg);
					}
				}
			}
		}

		// The brackets: a line under the run's columns, ends turned up, with
		// the Chick's number in a gap in the middle
		if (runCount > 0 && plot) {
			shapeui::fontSize(vg, bracketPx);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			float inset = 0.5f * (slotW - colW), tick = mm2px(0.6f);
			for (int k = 0; k < runCount; k++) {
				const Run& run = runs[k];
				float a = x0 + slotW * run.from + inset, z = x0 + slotW * (run.to + 1) - inset, m = 0.5f * (a + z);
				std::string num = string::f("%d", run.chick + 1);
				float b[4];
				nvgTextBounds(vg, m, bracketY, num.c_str(), nullptr, b);
				float g = 0.5f * (b[2] - b[0]) + mm2px(0.6f);
				float alpha = first + run.from < length ? 1.f : 0.45f;
				nvgBeginPath(vg);
				nvgMoveTo(vg, a, bracketY - tick);
				nvgLineTo(vg, a, bracketY);
				nvgLineTo(vg, m - g, bracketY);
				nvgMoveTo(vg, m + g, bracketY);
				nvgLineTo(vg, z, bracketY);
				nvgLineTo(vg, z, bracketY - tick);
				nvgStrokeWidth(vg, mm2px(0.2f));
				nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::mutedColor(), alpha)));
				nvgStroke(vg);
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::inkColor(), alpha)));
				nvgText(vg, m, bracketY, num.c_str(), nullptr);
			}
		}

		const float headerPx = mm2px(2.2f * kText), readoutPx = mm2px(2.6f * kText), footerPx = mm2px(2.2f * kText);


		// Header: steps (played/all), clock, edit mode, direction; the tempo at the right:
		// TEMPO on the internal clock, the triggers' rate with TRIGGER patched, and in Detect
		// the take's tempo and swing, or with no grid found, TEMPO as a speed
		// Spelled out when it all fits, else short names, then less tempo, then no direction
		float bpmShown = 0.f;
		int speedPct = 0;
		int swing = 50;
		if (s.clockSource == ClockSource::Clock)
			bpmShown = s.playBpm;
		else if (s.clockSource == ClockSource::Trigger)
			bpmShown = s.trigBpm;
		else if (!rec && count > 0) {
			if (s.seq.grid)
				bpmShown = s.playBpm;
			else
				speedPct = (int) std::lround(100.0 * s.playBpm / Mockingbird::referenceBpm(s.seq));
			swing = (int) std::lround(s.seq.swing * 100.0);
		}
		std::string steps = (!rec && length < count) ? string::f("%d/%d STEPS", length, count) : string::f("%d %s", count, rec ? "EVENTS" : "STEPS");
		auto headFor = [&](bool full, bool withDir) {
			return withDir ? string::f("%s  %s  %s  %s", steps.c_str(), clockName(s.clockSource, full), modeName(s.editMode, full), directionName(s.direction, full))
			               : string::f("%s  %s  %s", steps.c_str(), clockName(s.clockSource, full), modeName(s.editMode, full));
		};
		auto tempoFor = [&](bool full, bool withBpm) {
			std::string bpm = !withBpm ? ""
			                : bpmShown > 0.f ? string::f("%d BPM", (int) std::lround(bpmShown))
			                : speedPct > 0 ? string::f(full ? "SPEED %d%%" : "SPD %d%%", speedPct)
			                : "";
			std::string sw = swing != 50 ? string::f(full ? "SWING %d%%" : "SW %d%%", swing) : "";
			return bpm.empty() ? sw : (sw.empty() ? bpm : bpm + " " + sw);
		};
		auto fits = [&](const std::string& hd, const std::string& tx) {
			return shapeui::textWidth(headerPx, hd.size() + 2 + tx.size()) <= gw;
		};
		std::string head = headFor(true, true);
		std::string tempo = tempoFor(true, true);
		if (!fits(head, tempo)) {
			head = headFor(false, true);
			tempo = tempoFor(false, true);
		}
		if (!fits(head, tempo))
			tempo = tempoFor(false, false);
		if (!fits(head, tempo))
			tempo.clear();
		if (!fits(head, tempo))
			head = headFor(false, false);
		shapeui::fontSize(vg, headerPx);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, shapeui::screenColor(shapeui::playTextColor()));
		nvgText(vg, gx, headerY, head.c_str(), nullptr);
		if (!tempo.empty()) {
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(shapeui::timeTextColor()));
			nvgText(vg, gx + gw, headerY, tempo.c_str(), nullptr);
		}

		// Readout: the selected step and its value; recording, the newest event's
		shapeui::fontSize(vg, readoutPx);
		// A Chick channel's edit takes the readout, in its color, for a while
		if (!chickSeeded) {
			seenChickEdit = s.chickEditSerial;
			chickSeeded = true;
		}
		else if (s.chickEditSerial != seenChickEdit) {
			seenChickEdit = s.chickEditSerial;
			chickEditAt = now;
		}
		int shownStep = sel;
		bool chickReadout = false;
		NVGcolor readoutInk = shapeui::inkColor();
		int ci = s.chickEditCursor;
		if (now - chickEditAt < kChickReadoutSeconds && ci >= 0 && ci < chick::kCursors && ci < s.chickCount * chick::kChannels) {
			int step = s.cursorSteps[ci];
			if (step >= 0 && step < count) {
				shownStep = step;
				chickReadout = true;
				readoutInk = chick::color(ci % chick::kChannels);
			}
		}
		if (!rec && count > 0) {
			std::string step = string::f("STEP %d", shownStep + 1);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(chickReadout ? readoutInk : shapeui::mutedColor()));
			nvgText(vg, gx, readoutY, step.c_str(), nullptr);
			// The value beside it, at a fixed place (the widest step, STEP 256, and
			// two spaces) so it doesn't jump as SELECT turns
			std::string value = valueText(s.seq.values[shownStep], s.editMode);
			nvgFillColor(vg, shapeui::screenColor(readoutInk));
			nvgText(vg, gx + shapeui::textWidth(readoutPx, 10), readoutY, value.c_str(), nullptr);
		}
		else if (rec && shown > 0) {
			std::string value = valueText(vals[shown - 1], s.editMode);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(recColor()));
			nvgText(vg, gx, readoutY, value.c_str(), nullptr);
		}

		// Footer: REC, else a message; the page's steps on the right when the sequence has more than one page
		float fy = box.size.y - mm2px(2.f);
		shapeui::fontSize(vg, footerPx);
		char text[kMessageChars + 1] = {};
		const char* status = nullptr;
		NVGcolor statusColor = shapeui::inkColor();
		std::string recText;
		if (rec) {
			// Once a loop is confirmed its length stays up for the rest of the recording
			recText = s.liveLoop > 0 ? string::f("REC  LOOP: %d", s.liveLoop) : "REC";
			status = recText.c_str();
			statusColor = recColor();
		}
		else if (module && module->message.get(text, now))
			status = text;
		// The flash's LOOP n takes the status's place, and fades back to it.
		// Once recording has stopped, a message (the final analysis's own
		// result) keeps the place, so two labels never overlap.
		bool flashLabel = flash > 0.f && !rec && !status;
		float labelAlpha = flashLabel ? flash : 0.f;
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		if (status && labelAlpha < 1.f) {
			nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(statusColor, 1.f - labelAlpha)));
			nvgText(vg, gx, fy, status, nullptr);
		}
		// With nothing else to say: the saved sequence these steps match, cut to fit
		if (!rec && !status && labelAlpha < 1.f && module) {
			std::string name = module->seqTitle.get();
			size_t room = (size_t) std::max(0.f, (gw * 0.75f) / std::max(1.f, shapeui::textWidth(footerPx, 1)));
			if (name.size() > room)
				name = room > 3 ? name.substr(0, room - 3) + "..." : "";
			if (!name.empty()) {
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::mutedColor(), 1.f - labelAlpha)));
				nvgText(vg, gx, fy, name.c_str(), nullptr);
			}
		}
		if (flashLabel) {
			std::string loop = string::f("LOOP: %d", s.flashLoop);
			nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(flashColor(), flash)));
			nvgText(vg, gx, fy, loop.c_str(), nullptr);
		}
		if (!rec && count > shapes::kViewSteps && shown > 0) {
			std::string page = string::f("%d-%d", first + 1, first + shown);
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(shapeui::timeTextColor()));
			nvgText(vg, gx + gw, fy, page.c_str(), nullptr);
		}

		// ADD refused: two quick red pulses over the whole screen
		if (module) {
			uint32_t alert = module->alertSerial.load(std::memory_order_relaxed);
			if (!alertSeeded) {
				seenAlert = alert;
				alertSeeded = true;
			}
			else if (alert != seenAlert) {
				seenAlert = alert;
				alertAt = now;
			}
			double age = now - alertAt;
			if (age >= 0.0 && age < kAlertSeconds) {
				// |sin| gives two pulses across the alert, fading toward its end
				float a = (float) (std::fabs(std::sin(age / kAlertSeconds * 2.0 * M_PI)) * (1.0 - 0.5 * age / kAlertSeconds));
				NVGcolor red = nvgRGB(0xff, 0x3b, 0x3b);
				nvgBeginPath(vg);
				nvgRect(vg, 0, 0, box.size.x, box.size.y);
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(red, 0.28f * a)));
				nvgFill(vg);
				nvgStrokeWidth(vg, mm2px(0.6f));
				nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(red, a)));
				nvgStroke(vg);
			}
		}
	}
};

// DELETE: Weaver's small red button
struct SequenceDeleteButton : app::SvgSwitch {
	SequenceDeleteButton() {
		momentary = true;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/DeleteButton_0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/DeleteButton_1.svg")));
	}
};

struct MockingbirdWidget : ModuleWidget {
#ifndef METAMODULE
	uint32_t seenSerial = 0;
	double changedAt = 0.0;
	bool settling = false;
	SvgWidget* ampersand = nullptr;
#endif

	MockingbirdWidget(Mockingbird* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Mockingbird.svg")));
#ifndef METAMODULE
		if (module)
			seenSerial = module->changeSerial.load();
		// VCV: "&" after the title while a Chick is attached, so the pair reads
		// MOCKINGBIRD & CHICK. Ink centred between MOCKINGBIRD's (ends 90.611) and
		// CHICK's (starts 1.5 into the Chick, 118.34 here); cap height as the title.
		ampersand = createWidget<SvgWidget>(mm2px(Vec(101.1503, 6.6)));
		ampersand->setSvg(Svg::load(asset::plugin(pluginInstance, "res/MockingbirdAmpersand.svg")));
		ampersand->hide();
		addChild(ampersand);
#endif

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// VCV and MetaModule have different layouts here: MetaModule's display is 2:1 so its
		// 4:3 full screen letterboxes less, with SEQUENCE moved beside it
		// (panel-specs/mockingbird-mm.yaml). Everything from the PLAY row down is shared.
		using M = Mockingbird;
		const float rRec = 70.392f;
		MockingbirdDisplay* display = createWidget<MockingbirdDisplay>(mm2px(Vec(1.5, 17.0)));
		display->module = module;
#ifdef METAMODULE
		display->box.size = mm2px(Vec(78.0, 39.0));
		addChild(display);
		// Positions match panel-specs/mockingbird-mm.yaml
		// SEQUENCE beside the display (read in process(), the files handled off the audio thread)
		addParam(createParamCentered<TL1105>(mm2px(Vec(90.82, 29.0)), module, M::SEQ_PREV_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(98.42, 29.0)), module, M::SEQ_SAVE_PARAM));
		addParam(createParamCentered<TL1105>(mm2px(Vec(106.02, 29.0)), module, M::SEQ_NEXT_PARAM));
		addParam(createParamCentered<SequenceDeleteButton>(mm2px(Vec(98.42, 48.5)), module, M::SEQ_DELETE_PARAM));
		// RECORD row
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(21.181, rRec)), module, M::CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.877, rRec)), module, M::TRIG_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<RedLight>>(mm2px(Vec(68.158, rRec)), module, M::RECORD_PARAM, M::RECORD_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(76.658, rRec)), module, M::RECORD_INPUT));
#else
		display->box.size = mm2px(Vec(113.84, 39.0));
		addChild(display);
		// Positions match panel-specs/mockingbird.yaml
		// RECORD row, SEQUENCE at its right (read in process(), the files handled off the audio thread)
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(11.395, rRec)), module, M::CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(25.306, rRec)), module, M::TRIG_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<RedLight>>(mm2px(Vec(38.802, rRec)), module, M::RECORD_PARAM, M::RECORD_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(47.302, rRec)), module, M::RECORD_INPUT));
		addParam(createParamCentered<TL1105>(mm2px(Vec(62.378, rRec)), module, M::SEQ_PREV_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(69.978, rRec)), module, M::SEQ_SAVE_PARAM));
		addParam(createParamCentered<TL1105>(mm2px(Vec(77.578, rRec)), module, M::SEQ_NEXT_PARAM));
		addParam(createParamCentered<SequenceDeleteButton>(mm2px(Vec(87.858, rRec)), module, M::SEQ_DELETE_PARAM));
#endif
		// TEMPO: the PLAY plate's tab beside the RECORD row (both panels)
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(106.84, rRec)), module, M::TEMPO_PARAM));

		// PLAY row

		const float rPlay = 92.725f;
		addParam(createParamCentered<VCVButton>(mm2px(Vec(8.599, rPlay)), module, M::RESET_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(17.099, rPlay)), module, M::RESET_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<RedGreenBlueLight>>(mm2px(Vec(28.763, rPlay)), module, M::DIR_PARAM, M::DIR_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(37.263, rPlay)), module, M::DIR_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(51.111, rPlay)), module, M::STEP_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(65.745, rPlay)), module, M::LENGTH_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(76.245, rPlay)), module, M::LENGTH_INPUT));
		addParam(createParamCentered<TL1105>(mm2px(Vec(89.086, rPlay)), module, M::SHIFT_LEFT_PARAM));
		addParam(createParamCentered<TL1105>(mm2px(Vec(95.886, rPlay)), module, M::SHIFT_RIGHT_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(108.002, rPlay)), module, M::DOUBLE_PARAM));
		// Bottom row: SELECT, EDIT, STEP TRIG, then TRIGGER and OUT
		const float rBot = 115.059f;
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(11.725, rBot)), module, M::SELECT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(22.225, rBot)), module, M::SELECT_INPUT));
		addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(36.465, rBot)), module, M::EDIT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(46.965, rBot)), module, M::EDIT_INPUT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(63.755, rBot)), module, M::STEP_TRIG_PARAM));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(88.572, rBot)), module, M::TRIG_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(103.963, rBot)), module, M::MAIN_OUTPUT));
	}

#ifndef METAMODULE
	// VCV: the file work, and history steps for the sequence's changes. On
	// MetaModule the worker does the file work (a widget there only runs
	// while it's on screen) and there's no history. In plugin-mm.json the
	// display is "Display 1".
	void step() override {
		ModuleWidget::step();
		Mockingbird* m = getModule<Mockingbird>();
		if (!m)
			return;
		ampersand->setVisible(m->chickCount > 0);
		double now = system::getTime();
		m->serviceStatus(now);
		m->serviceSequences();

		// A run of changes becomes one history step once it has settled
		uint32_t serial = m->changeSerial.load(std::memory_order_acquire);
		if (serial != seenSerial) {
			seenSerial = serial;
			changedAt = now;
			settling = true;
		}
		if (!settling || now - changedAt < kHistorySeconds)
			return;
		// Wait for a post to land and for a snapshot that includes the change
		if (m->pendingState.load(std::memory_order_acquire) != 0)
			return;
		MockingbirdSnapshot& snap = m->uiSnapshot;
		if (!m->snapshot.read(snap) || snap.serial != serial)
			return;
		// The recording, when it has changed since the last step
		std::shared_ptr<const Sources> src = m->committedSources;
		if (snap.sourcesSerial != m->committedSourcesSerial) {
			if (!m->sources.read(m->uiSources) || m->uiSources.serial != snap.sourcesSerial)
				return;
			if (!sameSources(m->uiSources, *src))
				src = std::make_shared<Sources>(m->uiSources);
			m->committedSourcesSerial = snap.sourcesSerial;
		}
		settling = false;
		bool lengthTurned = m->lengthNoted.exchange(false);
		if (shapes::sameSequence(snap.seq, m->committed) && src == m->committedSources)
			return;
		SequenceChangeAction* h = new SequenceChangeAction;
		if (lengthTurned) {
			h->hasLength = true;
			h->lengthBefore = m->lengthBefore.load();
			h->lengthAfter = m->params[Mockingbird::LENGTH_PARAM].getValue();
		}
		h->name = "edit Mockingbird sequence";
		h->moduleId = m->id;
		h->before = m->committed;
		h->beforeSources = m->committedSources;
		h->after = snap.seq;
		h->afterSources = src;
		m->committed = snap.seq;
		m->committedSources = src;
		APP->history->push(h);
	}
#endif

	void appendContextMenu(Menu* menu) override {
		Mockingbird* module = getModule<Mockingbird>();
		if (!module)
			return;
		using M = Mockingbird;

		menu->addChild(new MenuSeparator);
		std::vector<std::string> spbNames;
		for (int c : kStepsPerBarChoices)
			spbNames.push_back(string::f("%d", c));
		menu->addChild(createIndexSubmenuItem("Steps per bar", spbNames,
			[=]() {
				for (int i = 0; i < (int) LENGTHOF(kStepsPerBarChoices); i++)
					if (kStepsPerBarChoices[i] == module->stepsPerBar)
						return i;
				return 0;
			},
			[=](int i) {
				withMenuUndo(module, "set steps per bar", [=]() { module->stepsPerBar = kStepsPerBarChoices[i]; });
			}));
		menu->addChild(createIndexSubmenuItem("Detect threshold", {"10 mV", "1/4 semitone", "1/2 semitone", "1 semitone", "2 semitones"},
			[=]() { return module->thresholdIndex; },
			[=](int i) {
				withMenuUndo(module, "set detect threshold", [=]() { module->thresholdIndex = i; });
			}));
		menu->addChild(createIndexSubmenuItem("Slew tolerance", {"Short (2 ms)", "Medium (10 ms)", "Long (40 ms)"},
			[=]() { return (int) module->slew; },
			[=](int i) {
				withMenuUndo(module, "set slew tolerance", [=]() { module->slew = (shapes::SlewTolerance) i; });
			}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("When Trigger unpatched", {"Detect steps automatically", "Use internal clock"},
			[=]() { return module->detectSetting ? 0 : 1; },
			[=](int i) {
				withMenuUndo(module, "set when Trigger unpatched", [=]() { module->detectSetting = i == 0; });
			}));
		menu->addChild(createBoolMenuItem("STEP CV waits for clock", "",
			[=]() { return module->stepWaits; },
			[=](bool on) {
				withMenuUndo(module, "set STEP CV waits for clock", [=]() { module->stepWaits = on; });
			}));
		menu->addChild(createBoolMenuItem("One-shot on Reset", "",
			[=]() { return module->oneShot; },
			[=](bool on) {
				withMenuUndo(module, "set one-shot on reset", [=]() { module->oneShot = on; });
			}));
		menu->addChild(createIndexSubmenuItem("Idle output", {"Last value", "First value", "0 V"},
			[=]() { return (int) module->idleOutput; },
			[=](int i) {
				withMenuUndo(module, "set idle output", [=]() { module->idleOutput = (shapes::IdleOutput) i; });
			}));
		menu->addChild(createIndexSubmenuItem("Record mode", {"Latch", "Press"},
			[=]() { return (int) module->recordButtons; },
			[=](int i) {
				withMenuUndo(module, "set record mode", [=]() { module->recordButtons = (M::Buttons) i; });
			}));
		// Applies to the next recording; "Undo loop trim" untrims the current one
		menu->addChild(createBoolMenuItem("Detect loops", "",
			[=]() { return module->detectLoops; },
			[=](bool b) {
				withMenuUndo(module, "set detect loops", [=]() { module->detectLoops = b; });
			}));
		// The first loop found while recording stops it; ignored while Detect loops is off
		menu->addChild(createBoolMenuItem("Stop at loop", "",
			[=]() { return module->stopAtLoop; },
			[=](bool b) {
				withMenuUndo(module, "set stop at loop", [=]() { module->stopAtLoop = b; });
			}));
		menu->addChild(createIndexSubmenuItem("Edit mode", {"Continuous", "Chromatic", "Matching"},
			[=]() { return (int) module->editModeSetting; },
			[=](int i) {
				withMenuUndo(module, "set edit mode", [=]() { module->editModeSetting = (shapes::EditMode) i; });
			}));
		// EDIT's travel, Chick's EDIT knobs included; in the other birds' order
		static const shapes::Range kEditRanges[] = {shapes::Range::Bipolar5, shapes::Range::Bipolar10, shapes::Range::Unipolar5, shapes::Range::Unipolar10};
		menu->addChild(createIndexSubmenuItem("Range", {"+-5 V", "+-10 V", "0-5 V", "0-10 V"},
			[=]() {
				for (int i = 0; i < 4; i++)
					if (module->editRange == kEditRanges[i])
						return i;
				return 1;
			},
			[=](int i) {
				withMenuUndo(module, "set range", [=]() { module->editRange = kEditRanges[i]; });
			}));
		menu->addChild(new MenuSeparator);
#ifdef METAMODULE
		// Kept in the patch: MetaModule has no settings.json
		menu->addChild(createBoolMenuItem("Color-blind mode", "",
			[=]() { return module->colorBlind; },
			[=](bool b) { module->colorBlind = b; }));
#else
		// For every Mockingbird, kept in Rack's settings rather than the patch
		menu->addChild(createBoolPtrMenuItem("Color-blind mode", "", &mockingbirdColorBlind));
#endif
		// Off: the display's scale is the Range setting, fixed
		menu->addChild(createBoolMenuItem("Rescale display on note changes", "",
			[=]() { return module->rescaleDisplay; },
			[=](bool b) {
				withMenuUndo(module, "set rescale display", [=]() { module->rescaleDisplay = b; });
			}));

		MockingbirdSnapshot& snap = module->uiSnapshot;
		bool known = module->snapshot.read(snap);
		// A recording's result is on its way: it replaces the sequence
		bool idle = known && !snap.recording && !snap.analysing;
		menu->addChild(new MenuSeparator);
		// The sequence changes as history steps of their own (see the widget's step())
		menu->addChild(createMenuItem("Undo loop trim", "", [=]() { module->rebuildRequest.store(1); },
			!(idle && snap.haveSources)));
		menu->addChild(createMenuItem("Rebuild without grid", "", [=]() { module->rebuildRequest.store(2); },
			!(idle && snap.haveSources)));
		menu->addChild(createMenuItem("Undo", "", [=]() { module->undoRequest.store(true); },
			!(idle && snap.haveUndo)));
#ifdef METAMODULE
		// The file thread lists the folder, then opens the browser
		menu->addChild(createMenuItem("Save sequence as...", "", [=]() { module->saveAsRequest.store(true); }, !(idle && snap.seq.count > 0)));
#else
		menu->addChild(createMenuItem("Save sequence as...", "", [=]() { module->saveAs(); }, !(idle && snap.seq.count > 0)));
#endif
	}
};

bool mockingbirdEditText(Module* host, double knob, std::string& out) {
	Mockingbird* m = dynamic_cast<Mockingbird*>(host);
	if (!m)
		return false;
	shapes::EditMode mode = m->editMode();
	float v = shapes::valueForKnob(m->uiSequence(), knob, mode, m->editLo(), m->editHi());
	out = string::f("%+.3f V", v);
	return true;
}

bool mockingbirdKnobForVolts(Module* host, float volts, double& knob) {
	Mockingbird* m = dynamic_cast<Mockingbird*>(host);
	if (!m || !std::isfinite(volts))
		return false;
	// On the value the step will take (a semitone, a set value), so the knob
	// sits where it picks up
	const shapes::StepSequence& s = m->uiSequence();
	shapes::EditMode mode = m->editMode();
	double lo = m->editLo(), hi = m->editHi();
	float v = shapes::valueForKnob(s, shapes::knobForValue(s, volts, mode, lo, hi), mode, lo, hi);
	knob = shapes::knobForValue(s, v, mode, lo, hi);
	return true;
}

Model* modelMockingbird = createModel<Mockingbird, MockingbirdWidget>("Mockingbird");

