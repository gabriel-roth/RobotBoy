#include "plugin.hpp"
#include "FolderAccess.hpp"
#include "MockingbirdChick.hpp"
#include "Cuckoo.hpp"
#include "MockingbirdDisplay.hpp"
#include "shapes/ScaleQuantizer.hpp"
#include "shapes/OneShot.hpp"
#include "shapes/ButtonLatch.hpp"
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
#include "shared/Published.hpp"
#include "shapes/Timebase.hpp"

#include <osdialog.h>
#ifdef METAMODULE
#include "filesystem/async_filebrowser.hh"
#include "shared/ModuleThread.hpp"
#else
#include <chrono>
#include <thread>
#endif

#include <atomic>
#include <vector>

// Color-blind mode, for every Mockingbird: kept in Rack's settings.json (VCV;
// MetaModule has none, so there each module saves its own)
bool mockingbirdColorBlind = false;
// Mockingbird: records stepped CV and plays it back as an editable step
// sequencer.

static constexpr float kMessageSeconds = 3.f;
// Samples between control-rate updates (editing, lights)
static constexpr int kControlBlock = 32;
// A Cuckoo attaching fills a shorter sequence up to this many steps
static constexpr int kCuckooSteps = 16;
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
// While recording, the log is analysed for a loop this often (recording time)
static constexpr double kLiveSeconds = 0.25;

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

// What clocks recording and playback: a CLOCK cable, else the Detect
// menu setting picks change detection or the internal clock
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
	double armedLo = -10.0, armedHi = 10.0;  // EDIT's travel
	double lastPos = 0.5;  // where the knob last wrote
	bool holding = false;  // has written since the last hold ended
	shapes::EditMode holdMode = shapes::EditMode::Chromatic;
	double still = 0.0;  // seconds the knob has been still while holding
	double pos = 0.5;  // EDIT plus CV / 10, last read
	double rereferenceLeft = 0.0;
	bool cvConnected = false;
	int step = -1;  // the step it edits (a Chick channel's), -1 none
};

// Analysis results for the footer, posted by the audio thread and turned
// into text by the UI
// Full: the raw log filled while recording. Capped: the result was cut to kMaxSteps.
// TooLong: ADD (DOUBLE_PARAM) would pass the maximum length.
enum class StatusCode { None, NotStepped, Full, Capped, NoClock, Loop, Grid, TooLong };

struct Mockingbird : Module, MenuUndoFilter, MockingbirdView {
	enum ParamId {
		// Not in panel order on purpose. MetaModule's "Automap (new knob set)"
		// maps params to its 12 knobs (A-F, then u-z) in ParamId order and drops
		// the rest, so the first 12 are the controls most worth a knob, in the
		// order chosen for the hardware. SEQ <, SHIFT < and SEQ DELETE come last
		// to stay off the knobs. The on-screen list on MetaModule follows
		// "order" in plugin-mm.json instead, and VCV never shows this order.
		// Reordering moves saved patches' values and knob maps to other params.
		LENGTH_PARAM,
		SELECT_PARAM,
		EDIT_PARAM,
		TEMPO_PARAM,
		SHIFT_RIGHT_PARAM,
		RECORD_PARAM,
		DIR_PARAM,
		RESET_PARAM,
		STEP_TRIG_PARAM,
		DOUBLE_PARAM,
		SEQ_NEXT_PARAM,
		SEQ_SAVE_PARAM,
		SEQ_PREV_PARAM,
		SHIFT_LEFT_PARAM,
		SEQ_DELETE_PARAM,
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
		SEQ_INPUT,  // added after release: appended so saved patches keep their cables
		INPUTS_LEN
	};
	enum OutputId {
		TRIG_OUTPUT,
		MAIN_OUTPUT,
		EOC_OUTPUT,  // added after release: appended so saved patches keep their cables
		CLOCK_OUTPUT,  // likewise
		OUTPUTS_LEN
	};
	enum LightId {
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
	bool shiftWithinLength = true;  // SHIFT turns only the steps LENGTH plays
	// Quantize output: an index into shapes::kScales (0 Off) and its root (0 C)
	int quantizeScale = 0;
	int quantizeRoot = 0;
	// Lock steps once triggered: OUT keeps the value a step had when it
	// began; edits during it land in the sequence for its next turn
	bool lockSteps = false;
	// Audio thread: the step whose value OUT holds (-1: none yet) and that value
	int lockedStep = -1;
	float lockedValue = 0.f;
	// One-shot on Reset: RESET plays one pass, then OUT holds idleOutput
	bool oneShot = false;
	// STEP CV: each clock plays the addressed step (on) or the step follows the CV at once (off)
	bool stepWaits = true;
	// A sequence loaded by ‹ › or the SEQUENCE jack waits for the next clock (on) or plays at once (off)
	bool seqWaits = true;
	shapes::IdleOutput idleOutput = shapes::IdleOutput::Zero;
	// Without a CLOCK cable: change detection (on) or TEMPO's clock (off)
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
	// Edit range: EDIT's travel (and Chick EDIT knobs that follow Mockingbird)
	// is a window this many volts wide around the steps, inside Range; 0 none.
	// New modules 2 V; patches from before it, none.
	double editWidth = 2.0;
	// The window, recentred at control rate while no cursor is holding, and as
	// the UI thread reads it
	double winLo = -10.0, winHi = 10.0;
	std::atomic<float> uiWinLo{-10.f}, uiWinHi{10.f};

	// Audio thread: the sequence, its sources, and the menu Undo slot
	Take cur, undoSlot, swapTemp;
	bool haveUndo = false;
	shapes::EventLog log;
	shapes::StepDetector detector;
	shapes::StepPlayer player;
	shapes::Timebase timebase;
	shapes::ClockTicker ticker;
	shapes::StepSchmitt trigSchmitt, recGate, resetGate;
	shapes::BipolarTrigger seqJack;  // SEQUENCE: + next, - previous
	shapes::TriggerTempo trigTempo;  // the display's tempo with CLOCK patched
	shapes::Trigger trigOut;
	shapes::Trigger eocOut;  // EOC: a pulse as each pass ends
	shapes::Trigger clockOut;  // CLOCK out with nothing in CLOCK: a pulse per internal tick
	dsp::BooleanTrigger dirButton;
	bool recording = false;
	// The clock source at the RECORD press, for the whole take
	ClockSource recSource = ClockSource::Clock;
	// Held from the start, so a level already high when the patch loads isn't a press
	bool recPrev = true, resetPrev = true;
	// Seconds after the module starts during which every button reads as held.
	// A knob mapped to a button (MetaModule), or a RECORD gate, that is high
	// as a patch loads then can't start a recording or delete a sequence: a
	// press counts only once its level has been low. MetaModule applies a
	// mapped knob just after the saved values, hence a window, not one sample.
	// The SEQUENCE jack is ignored in it too. Chick EDIT knobs don't count as turned in it either.
	double settleTime = 0.25;
	// The sequence came from a patch, so a Cuckoo opening with it doesn't pad it
	std::atomic<bool> patchLoaded{false};
	bool recFull = false;
	double recTime = 0.0;  // seconds since recording started
	// Recording has stopped and its analysis isn't back yet
	bool analysing = false;
	bool handOffPending = false;
	double handOffEnd = 0.0;
	bool playerResetPending = false;
	// A loaded sequence waiting for the clock, and whether a clock is running
	// to bring it: without one (no CLOCK cable in Trigger mode, a finished
	// one-shot, nothing to play) a load plays at once
	Take queuedLoad;
	bool loadQueued = false;
	// queuedLoad's sequence, for a patch saved while it waits
	Published<shapes::StepSequence> waitingSeq;
	// A patch saved that way opens with every step of its sequence playing
	std::atomic<bool> loadPlaysAll{false};
	bool clockRunning = false;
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
	// The attached Cuckoo, and its request count as last seen
	Cuckoo* cuckoo = nullptr;
	uint32_t cuckooSeen = 0;
	// The change last seen when Cuckoo got the matching set, and whether it has it
	uint32_t cuckooSetSerial = 0;
	bool cuckooHasSet = false;
	// Control blocks left before reading a newly attached Cuckoo's SCALE/ROOT
	int cuckooAdopting = 0;
	// For the menu: a Cuckoo is attached
	std::atomic<bool> cuckooLinked{false};
	// The modules to the right in order: the Chicks, and one Cuckoo among
	// or after them, which passes the chain on
	Module* chain[chick::kMaxChicks + 1] = {};
	int chainLen = 0;
	Cuckoo* chainCuckoo = nullptr;
	// A Chick straight on the right, for the title's ampersand
	bool chickBeside = false;
	// The quantizer OUT uses, each control block: Cuckoo's SCALE and ROOT while
	// one is attached, else the menu settings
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
	ModuleThread worker{this, [this]() {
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
	// What the display reads (MockingbirdView)
	bool readSnapshot(MockingbirdSnapshot& out) override {
		return snapshot.read(out);
	}
	bool fixedScale(float& lo, float& hi) override {
		if (rescaleDisplay)
			return false;
		lo = (float) editLo();
		hi = (float) editHi();
		return true;
	}
	bool readMessage(char* out, double now) override {
		return message.get(out, now);
	}
	std::string sequenceTitle() override {
		return seqTitle.get();
	}
	uint32_t alertCount() override {
		return alertSerial.load(std::memory_order_relaxed);
	}

	// LENGTH turned by the module: the history step restores where it was
	void setLength(float v) {
		float before = params[LENGTH_PARAM].getValue();
		bool expected = false;
		if (lengthNoted.compare_exchange_strong(expected, true))
			lengthBefore.store(before);
		params[LENGTH_PARAM].setValue(v);
	}

	void lengthToFull() {
		setLength(1.f);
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
	// Audio to UI: a load is waiting for the clock, so ‹ › go on from the file it named
	std::atomic<bool> loadWaiting{false};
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
	// Menu to file work: Duplicate
	std::atomic<bool> seqDuplicateRequest{false};
	// Rename's read of the file it moves
	shapes::StepSequence renameSeq;
	// The status serial last turned into a message (the thread doing the file work)
	uint32_t seenStatus = 0;
#ifdef METAMODULE
	// Menu to file thread: open the Save as or Rename browser
	std::atomic<bool> saveAsRequest{false}, renameRequest{false};
	// File thread: the open browser is Rename's, for this file
	bool dialogRename = false;
	std::string renameFrom;
	// GUI context to file thread: the browser's choice (0 none, 1 being
	// written, 2 ready)
	std::atomic<int> dialogState{0};
	std::string dialogPath;
	// No settings.json here: each module keeps Color-blind mode in the patch
	bool colorBlind = false;
	bool colorBlindOn() const override {
		return colorBlind;
	}
#else
	bool colorBlindOn() const override {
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
			if (mockingbirdEditText(module, getValue(), 0.0, out))
				return out;
			return ParamQuantity::getDisplayValueString();
		}
		void setDisplayValueString(std::string text) override {
			flag();
			double knob;
			char* end = nullptr;
			float v = std::strtof(text.c_str(), &end);
			if (end != text.c_str() && mockingbirdKnobForVolts(module, v, 0.0, knob)) {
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
		configButton(STEP_TRIG_PARAM, "Set trigger");
		configButton(SHIFT_LEFT_PARAM, "Shift left");
		configButton(SHIFT_RIGHT_PARAM, "Shift right");
		configButton(SEQ_PREV_PARAM, "Previous sequence");
		configButton(SEQ_SAVE_PARAM, "Save sequence");
		configButton(SEQ_NEXT_PARAM, "Next sequence");
		configButton(SEQ_DELETE_PARAM, "Delete saved sequence");
		configButton(DOUBLE_PARAM, "Add");
		configInput(CV_INPUT, "CV");
		configInput(TRIG_INPUT, "Clock in");
		configInput(RECORD_INPUT, "Record gate");
		configInput(RESET_INPUT, "Reset");
		configInput(DIR_INPUT, "Direction CV");
		configInput(STEP_INPUT, "Step CV");
		configInput(LENGTH_INPUT, "Length CV");
		configInput(SELECT_INPUT, "Select CV");
		configInput(EDIT_INPUT, "Edit CV");
		configInput(SEQ_INPUT, "Next/previous sequence");
		configOutput(TRIG_OUTPUT, "Trigger out");
		configOutput(MAIN_OUTPUT, "Main");
		configOutput(EOC_OUTPUT, "End of cycle");
		configOutput(CLOCK_OUTPUT, "Clock out");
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
		shiftWithinLength = true;
		quantizeScale = 0;
		quantizeRoot = 0;
		lockSteps = false;
		oneShot = false;
		stepWaits = true;
		seqWaits = true;
		idleOutput = shapes::IdleOutput::Zero;
		detectSetting = true;
		stepsPerBar = 16;
		thresholdIndex = kDefaultThreshold;
		slew = shapes::SlewTolerance::Short;
		dirIndex = 0;
		rescaleDisplay = true;
		editRange = shapes::Range::Bipolar10;
		editWidth = 2.0;
	}

	float cv(int input) {
		return (float) shapes::sanitize(inputs[input].getVoltage(), 0.0);
	}

	// Every button is read through a latch with a narrow hysteresis band, so a
	// knob mapped to a button doesn't press it when resting near halfway.
	shapes::ButtonLatch buttonLatches[PARAMS_LEN];

	bool button(int param) {
		bool held = buttonLatches[param].process(params[param].getValue());
		return settleTime > 0.0 || held;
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

	// Audio thread: the Edit range window around the steps, frozen while any
	// cursor holds so the knob's travel doesn't move under a turn
	void updateWindow() {
		if (mainCursor.holding)
			return;
		for (const EditCursor& c : chickCursors)
			if (c.holding)
				return;
		shapes::editWindow(cur.seq, editWidth, editLo(), editHi(), winLo, winHi);
		uiWinLo.store((float) winLo, std::memory_order_relaxed);
		uiWinHi.store((float) winHi, std::memory_order_relaxed);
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
		// The clock stopped, or the option was turned off: a waiting load plays at once
		if (loadQueued && (!seqWaits || !clockRunning)) {
			applyQueuedLoad();
			playerResetPending = true;
		}

		if (settleTime > 0.0)
			settleTime -= args.sampleTime;
		float in = clamp(cv(CV_INPUT), -10.f, 10.f);
		bool trigConnected = inputs[TRIG_INPUT].isConnected();
		bool trigHigh = trigSchmitt.process(cv(TRIG_INPUT));
		if (trigConnected)
			trigTempo.process(trigHigh, args.sampleTime);
		else if (trigTempo.seenEdge)
			trigTempo.reset();
		// TEMPO follows the triggers' tempo, so the internal clock carries on
		// at it when they stop or CLOCK is unpatched (a triggered take's
		// reference tempo is then the triggers', so it also plays at their rate)
		if (trigConnected && controlCount == 0) {
			double followed = trigTempo.bpm(stepsPerBar);
			if (followed > 0.0)
				params[TEMPO_PARAM].setValue(clamp((float) followed, shapeui::kMinBpm, shapeui::kMaxBpm));
		}
		double bpm = shapeui::bpmOf(params[TEMPO_PARAM].getValue());
		ClockSource source = clockSource(trigConnected);
		if (dirButton.process(button(DIR_PARAM)))
			dirIndex = (dirIndex + 1) % 4;
		// SEQUENCE: the widget does the file work
		if (seqPrevTrigger.process(button(SEQ_PREV_PARAM)))
			seqStepRequest.fetch_sub(1);
		if (seqNextTrigger.process(button(SEQ_NEXT_PARAM)))
			seqStepRequest.fetch_add(1);
		// A voltage already there as the patch loads would replace its sequence
		int step = seqJack.process(cv(SEQ_INPUT));
		if (step && settleTime <= 0.0)
			seqStepRequest.fetch_add(step);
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
		// CLOCK out: CLOCK in's own voltage, else the internal clock (TEMPO and
		// Steps per bar, in Detect too), recording or not
		if (tick)
			clockOut.fire();
		float clockOutV = clockOut.process(args.sampleTime);
		outputs[CLOCK_OUTPUT].setVoltage(trigConnected ? cv(TRIG_INPUT) : clockOutV);

		if (recStart) {
			// The recording replaces the sequence: a waiting load is dropped
			dropQueuedLoad();
			recSource = source;
			configureDetector();
			detector.start(log, in, recSource != ClockSource::Detect);
			// Detect logs step 1 here
			if (!trigConnected && log.count > 0)
				trigOut.fire();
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
			recordSample(in, trigHigh, tick, trigConnected);
			changed = true;
		}
		else if (recording) {
			configureDetector();
			recTime += args.sampleTime;
			recordSample(in, trigHigh, tick, trigConnected);
			if (detector.full()) {
				recFull = true;
				stopRecording(recTime);
			}
		}
		handOff();
		handOffLive();
		// Before playback, so a Cuckoo trigger that comes with a clock plays the new step
		takeCuckoo();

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
					pin.durationScale = mockingbirdReferenceBpm(seq) / bpm;
					break;
			}
			shapes::StepPlayer::Out po = player.process(seq, pin);
			if (loadQueued && po.advanced) {
				// The clock that brings a waiting load plays its step 1 (with STEP CV, the addressed step)
				applyQueuedLoad();
				if (pin.address < 0)
					player.restart();
				po.step = player.step();
				po.stopped = false;
			}
			clockRunning = !seq.empty() && !po.stopped
				&& !(pin.clock == shapes::ClockMode::Trigger && !trigConnected)
				&& !(pin.address >= 0 && !pin.addressWaits);
			if (!seq.empty()) {
				int step = clamp(po.step, 0, seq.count - 1);
				// A finished one-shot holds the pass's first (step 1) or last value, or 0 V
				int held = po.stopped && idleOutput == shapes::IdleOutput::First ? 0 : step;
				float value = seq.values[held];
				if (lockSteps && !po.stopped) {
					if (po.advanced || step != lockedStep) {
						lockedStep = step;
						lockedValue = seq.values[step];
					}
					value = lockedValue;
				}
				else
					lockedStep = -1;
				out = clamp((float) shapes::sanitize(value, 0.0), -10.f, 10.f);
				// The sequence keeps its values; only OUT moves to the scale
				out = clamp(shapes::quantizeToScale(out, quantizeScale, quantizeRoot), -10.f, 10.f);
				if (po.stopped && idleOutput == shapes::IdleOutput::Zero)
					out = 0.f;
				// A step with its trigger off still moves OUT
				if (po.advanced && !seq.trigOff[step])
					trigOut.fire();
				if (po.endOfCycle)
					eocOut.fire();
			}
		}
		outputs[MAIN_OUTPUT].setVoltage(out);
		outputs[EOC_OUTPUT].setVoltage(eocOut.process(args.sampleTime));
		float trigOutV = trigOut.process(args.sampleTime);
		// With no sequence and while recording, TRIG out follows CLOCK in, as OUT follows IN
		if ((busy || seq.empty()) && trigConnected)
			trigOutV = clamp(cv(TRIG_INPUT), -10.f, 10.f);
		outputs[TRIG_OUTPUT].setVoltage(trigOutV);

		if (++controlCount >= kControlBlock) {
			controlCount = 0;
			linkChicks();
			linkCuckoo();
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

	void configureDetector() {
		detector.slew = slew;
		detector.unstepped = recSource == ClockSource::Detect ? shapes::Unstepped::Ignore : shapes::Unstepped::SampleOnClock;
		detector.threshold = kThresholds[clamp(thresholdIndex, 0, (int) LENGTHOF(kThresholds) - 1)];
	}

	// One recording sample. Trigger: each trigger; Clock: the internal tick
	// as a one-sample trigger; Detect: change detection.
	// Without a CLOCK cable, TRIG out fires as each step is logged (with one, it follows CLOCK in)
	void recordSample(float in, bool trigHigh, bool tick, bool trigConnected) {
		double t = recTime;
		int before = log.count;
		switch (recSource) {
			case ClockSource::Trigger: detector.process(log, t, in, true, trigHigh, tick); break;
			case ClockSource::Clock: detector.process(log, t, in, true, tick, tick); break;
			case ClockSource::Detect: detector.process(log, t, in, false, false, tick); break;
		}
		if (!trigConnected && log.count > before)
			trigOut.fire();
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

	// The Cuckoo on the left, else the one on the right among or after the
	// Chicks, told the Range each control block so it knows it's attached. Its SCALE and ROOT are written into the quantize
	// settings, which keep them once it goes (a new one first turns SCALE and
	// ROOT to match them). A new Cuckoo's earlier requests
	// don't count, and it fills a short sequence up to kCuckooSteps.
	void linkCuckoo() {
		Cuckoo* c = dynamic_cast<Cuckoo*>(leftExpander.module);
		if (!c)
			c = chainCuckoo;
		cuckooLinked.store(c != nullptr, std::memory_order_relaxed);
		if (c != cuckoo) {
			cuckoo = c;
			cuckooHasSet = false;
			if (c) {
				cuckooSeen = c->requests.load(std::memory_order_relaxed);
				// Opened with the patch, not attached by hand: the saved
				// sequence stays as it is
				if (!(patchLoaded.load() && settleTime > 0.0))
					padForCuckoo();
				// It takes on our quantize settings rather than overwriting them
				c->adopt(quantizeScale, quantizeRoot, false);
				cuckooAdopting = 2;
			}
		}
		if (!c)
			return;
		if (cuckooAdopting > 0)
			cuckooAdopting--;
		else {
			quantizeScale = c->scale.load(std::memory_order_relaxed);
			quantizeRoot = c->root.load(std::memory_order_relaxed);
		}
		c->hostLo.store((float) editLo(), std::memory_order_relaxed);
		c->hostHi.store((float) editHi(), std::memory_order_relaxed);
		c->hostMode.store((int) editMode(), std::memory_order_relaxed);
		// Its display needs the set in Matching only
		uint32_t serial = changeSerial.load(std::memory_order_relaxed);
		if (editMode() != shapes::EditMode::Matching)
			cuckooHasSet = false;
		else if (!cuckooHasSet || serial != cuckooSetSerial) {
			cuckooHasSet = true;
			cuckooSetSerial = serial;
			c->hostSet.begin();
			c->hostSet.data.count = cur.seq.setCount;
			std::copy(cur.seq.set, cur.seq.set + cur.seq.setCount, c->hostSet.data.values);
			c->hostSet.end();
		}
		c->heartbeat.fetch_add(1, std::memory_order_relaxed);
	}

	// A Cuckoo attaching to fewer than kCuckooSteps steps: 0 V steps fill up to
	// it, and LENGTH turns to keep playing the steps it played (all of them,
	// when there were none). Not while recording: the recording replaces them.
	void padForCuckoo() {
		if (recording || analysing)
			return;
		int n = cur.seq.count, played = playLength;
		if (!shapes::padSteps(cur.seq, kCuckooSteps))
			return;
		endHolds();
		float v = 1.f;
		if (n > 0)
			v = clamp((float) (played - 1) / (float) (cur.seq.count - 1) - cv(LENGTH_INPUT) / 10.f, 0.f, 1.f);
		setLength(v);
		sequenceReplaced(false);
	}

	// The linked Cuckoo is still where it was found. Only compares pointers,
	// following a Chick only once a live expander link shows it's still there:
	// Rack clears links to a removed module, but chicks[] waits for the next
	// control block.
	bool cuckooInPlace() {
		if (leftExpander.module == cuckoo)
			return true;
		Module* m = rightExpander.module;
		for (int i = 0; i < chainLen; i++) {
			if (m != chain[i])
				return false;
			if (m == cuckoo)
				return true;
			m = chain[i]->rightExpander.module;
		}
		return false;
	}

	// Each sample: a press or trigger on Cuckoo since the last look. Only while
	// that Cuckoo is still in place (a removed Cuckoo has already gone from the
	// expander links).
	void takeCuckoo() {
		if (!cuckoo || !cuckooInPlace())
			return;
		uint32_t r = cuckoo->requests.load(std::memory_order_acquire);
		if (r == cuckooSeen)
			return;
		cuckooSeen = r;
		// Recording replaces the sequence anyway
		if (recording || analysing || cur.seq.empty())
			return;
		double lo, hi;
		cuckoo->window(cuckoo->rangePos.load(std::memory_order_relaxed), cuckoo->basePos.load(std::memory_order_relaxed),
			editLo(), editHi(), lo, hi);
		// Every step gets a new value; LENGTH stays where it is
		endHolds();
		uint32_t notesSeed = random::u32();
		shapes::randomizeFromPool(cur.seq, lo, hi, editMode(),
			cuckoo->poolOptions(cuckoo->notesPos.load(std::memory_order_relaxed)), notesSeed, random::u64());
		cuckoo->notesSeed.store(notesSeed, std::memory_order_relaxed);
		sequenceReplaced(false);
		cuckoo->made.fetch_add(1, std::memory_order_relaxed);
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
			params[TEMPO_PARAM].setValue((float) mockingbirdReferenceBpm(cur.seq));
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
		// A new sequence plays its own value at once
		lockedStep = -1;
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
		if (whole && pendingSavesUndo && seqWaits && clockRunning) {
			// A sequence from a file, kept for the next clock
			queuedLoad = pending;
			loadQueued = true;
			waitingSeq.begin();
			waitingSeq.data = pending.seq;
			waitingSeq.end();
			loadWaiting.store(true, std::memory_order_release);
			pendingState.store(0, std::memory_order_release);
			bump();
			return;
		}
		if (whole) {
			// Anything else that replaces the whole take drops a waiting load
			dropQueuedLoad();
			// A loaded sequence: the menu Undo brings back what it replaced
			if (pendingSavesUndo) {
				saveUndo();
				lengthToFull();
				// A sequence from a file plays from step 1, as after RESET
				playerResetPending = true;
			}
			if (loadPlaysAll.exchange(false))
				lengthToFull();
			cur = pending;
			if (pendingClearsUndo)
				haveUndo = false;
		}
		else
			cur.seq = pending.seq;
		pendingState.store(0, std::memory_order_release);
		sequenceReplaced(whole);
	}

	void dropQueuedLoad() {
		loadQueued = false;
		loadWaiting.store(false, std::memory_order_release);
	}

	// The waiting load replaces the sequence; the menu Undo brings back the old one
	void applyQueuedLoad() {
		saveUndo();
		lengthToFull();
		cur = queuedLoad;
		dropQueuedLoad();
		sequenceReplaced(true);
	}

	// Ignored while a recording is under way: its result replaces the sequence
	void takeMenuRequests() {
		bool undo = undoRequest.exchange(false);
		int r = rebuildRequest.exchange(0);
		if (recording || analysing)
			return;
		if ((undo && haveUndo) || (r != 0 && cur.src.have))
			dropQueuedLoad();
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
	// A cursor's EDIT travel: the Edit knob/CV range window, or a Chick's own Edit knob/CV range
	void cursorRange(const EditCursor& c, double& lo, double& hi) {
		lo = winLo;
		hi = winHi;
		if (&c < chickCursors || &c >= chickCursors + chick::kCursors)
			return;
		if (MockingbirdChick* ch = chicks[(&c - chickCursors) / chick::kChannels]) {
			double span = ch->editSpan();
			if (span > 0.0) {
				lo = -span;
				hi = span;
			}
		}
	}

	bool typeCursor(EditCursor& c, int step, float volts, shapes::EditMode mode) {
		shapes::StepSequence& s = cur.seq;
		if (step < 0 || step >= s.count || !std::isfinite(volts))
			return false;
		endHold(c, step, c.pos);
		double lo, hi;
		cursorRange(c, lo, hi);
		float v = shapes::valueForKnob(s, shapes::knobForValue(s, volts, mode, lo, hi), mode, lo, hi);
		shapes::setStep(s, step, v, mode);
		bump();
		return true;
	}

	// A cursor's EDIT: once it has passed through the step's value, the step
	// follows the knob. True when it wrote the step.
	bool turnCursor(EditCursor& c, int step, shapes::EditMode mode, double dt) {
		shapes::StepSequence& s = cur.seq;
		float value = s.values[step];
		double lo = winLo, hi = winHi;
		if (step != c.armedStep || mode != c.armedMode || lo != c.armedLo || hi != c.armedHi || value != c.armedValue) {
			endHold(c, c.armedStep, c.pos);
			c.pickup.disarm();
			c.armedStep = step;
			c.armedMode = mode;
			c.armedLo = lo;
			c.armedHi = hi;
			c.armedValue = value;
		}
		if (!c.pickup.caught) {
			double target = shapes::knobForValue(s, value, mode, lo, hi);
			if (!c.pickup.update(c.pos, target))
				return false;
			// Caught: the knob owns the step from here
			c.lastPos = c.pos;
			c.holdMode = mode;
			// Close to the value without a turn (a patch opening, SELECT): the
			// step changes only once the knob moves
			if (std::fabs(c.pos - target) <= shapes::Pickup::kPickupTolerance)
				return false;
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
		double lo, hi;
		cursorRange(c, lo, hi);
		float v = shapes::valueForKnob(s, c.pos, mode, lo, hi);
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
		double lo, hi;
		cursorRange(c, lo, hi);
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

	// The Chicks to the right, each told its place and the sequence's length,
	// and one Cuckoo among or after them, which the chain runs through. Every
	// control block, recording or not, so they know they're attached.
	void linkChicks() {
		chickCount = 0;
		chainLen = 0;
		chainCuckoo = nullptr;
		for (int k = 0; k < chick::kMaxChicks; k++)
			chicks[k] = nullptr;
		Module* m = rightExpander.module;
		while (m) {
			if (!chainCuckoo) {
				if (Cuckoo* ck = dynamic_cast<Cuckoo*>(m)) {
					chainCuckoo = ck;
					chain[chainLen++] = m;
					m = m->rightExpander.module;
					continue;
				}
			}
			MockingbirdChick* c = chickCount < chick::kMaxChicks ? dynamic_cast<MockingbirdChick*>(m) : nullptr;
			if (!c)
				break;
			int k = chickCount;
			chicks[k] = c;
			chain[chainLen++] = m;
			c->place.store(k, std::memory_order_relaxed);
			c->hostCount.store(cur.seq.count, std::memory_order_relaxed);
			// As the display's playhead: none while recording
			c->playStep.store(recording || analysing || cur.seq.empty() ? 0 : player.step() + 1, std::memory_order_relaxed);
			c->heartbeat.fetch_add(1, std::memory_order_relaxed);
			chickCount = k + 1;
			m = c->rightExpander.module;
		}
		chickBeside = chickCount > 0 && chain[0] == chicks[0];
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
		// During the load settle, a mapped knob landing on its hardware position isn't a turn
		bool notTurned = c.rereferenceLeft > 0.0 || settleTime > 0.0;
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
		updateWindow();
		// Patching or unpatching EDIT CV jumps the position: not an edit
		bool cvConnected = inputs[EDIT_INPUT].isConnected();
		bool cvChanged = cvConnected != mainCursor.cvConnected;
		mainCursor.cvConnected = cvConnected;
		// Any other move is a turn (a mouse, a MIDI mapping, MetaModule's
		// knob): moves under kMoveThreshold are jitter
		if (rereference.exchange(false))
			mainCursor.rereferenceLeft = kRereferenceSeconds;
		// During the load settle, a mapped knob landing on its hardware position isn't a turn
		bool notTurned = mainCursor.rereferenceLeft > 0.0 || settleTime > 0.0;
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

		// Each step's owner, for the display's colors and for the Chick channels: the
		// first cursor on it, in order the first Chick's channels 1-8, the second
		// Chick's and so on, then Mockingbird's own. Only one Chick channel edits a
		// step; Mockingbird's EDIT edits the selected step whoever owns it.
		std::fill(owner, owner + s.count, (int8_t) -1);
		for (int i = 0; i < chick::kCursors; i++) {
			int step = chickStep(i);
			if (step >= 0 && owner[step] < 0)
				owner[step] = (int8_t) (1 + i);
		}
		if (owner[selection] < 0)
			owner[selection] = 0;

		float typed = typedVolts.exchange(chick::kNoTyped);
		bool mainEdited = chick::isTyped(typed) && typeCursor(mainCursor, selection, typed, mode);

		// EDIT, once it has passed through the step's value. It edits the selected
		// step even when a Chick channel is on it too: the last knob turned sets it.
		// On MetaModule any move sets the step to where the knob points, as Chick's EDIT
		// does: the hardware knob can't show the step's value, so a pickup would mean
		// hunting for it after every SELECT (and MetaModule's own knob catchup would
		// stack a second one on top after a knob-set change).
		if (!notTurned && !cvChanged) {
#ifdef METAMODULE
			mainEdited |= jumpCursor(mainCursor, selection, mode, dt);
#else
			mainEdited |= turnCursor(mainCursor, selection, mode, dt);
#endif
		}
		else
			endHold(editKnobPos);
		// The readout goes back to the selected step from a Chick channel's edit
		if (mainEdited) {
			chickEditCursor = -1;
			chickEditSerial++;
		}
		editChicks(mode, dt);

		if (left || right) {
			endHolds();
			shapes::rotate(s, left ? -1 : 1, shiftWithinLength ? playLength : 0);
			bump();
		}
		// SET TRIG: SELECT's step stops (or starts again) sending TRIG OUT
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
		for (const char* key : {"values", "durations", "set", "tempoBpm", "refBpm", "swing", "grid", "trigOff", "trigRow", "playsAll", "logTimes", "logValues", "logEnd"})
			json_object_del(dataJ, key);
		json_object_set_new(dataJ, "keepSequence", json_true());
	}

	template <typename T>
	static json_t* numberArray(const T* v, int n) {
		json_t* a = json_array();
		for (int i = 0; i < n; i++)
			json_array_append_new(a, json_real(v[i]));
		return a;
	}

	// The sequence's own data, as patches and sequence files hold it
	static void sequenceToJson(json_t* rootJ, const shapes::StepSequence& s) {
		shapes::SequenceFields f = shapes::fieldsOf(s);
		json_object_set_new(rootJ, "values", numberArray(f.values.data(), (int) f.values.size()));
		json_object_set_new(rootJ, "durations", numberArray(f.durations.data(), (int) f.durations.size()));
		json_object_set_new(rootJ, "set", numberArray(f.set.data(), (int) f.set.size()));
		json_object_set_new(rootJ, "tempoBpm", json_real(f.tempoBpm));
		json_object_set_new(rootJ, "refBpm", json_real(f.refBpm));
		json_object_set_new(rootJ, "swing", json_real(f.swing));
		json_object_set_new(rootJ, "grid", json_boolean(f.grid));
		// SET TRIG: the steps whose trigger is off, by index (none: no key)
		if (!f.trigOff.empty()) {
			json_t* offJ = json_array();
			for (long long i : f.trigOff)
				json_array_append_new(offJ, json_integer(i));
			json_object_set_new(rootJ, "trigOff", offJ);
		}
		json_object_set_new(rootJ, "trigRow", json_boolean(f.trigRow));
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "recordButtons", json_integer((int) recordButtons));
		json_object_set_new(rootJ, "editMode", json_integer((int) editModeSetting));
		json_object_set_new(rootJ, "detectLoops", json_boolean(detectLoops));
		json_object_set_new(rootJ, "rescaleDisplay", json_boolean(rescaleDisplay));
		json_object_set_new(rootJ, "editRange", json_integer((int) editRange));
		json_object_set_new(rootJ, "editWidth", json_real(editWidth));
		json_object_set_new(rootJ, "stopAtLoop", json_boolean(stopAtLoop));
		json_object_set_new(rootJ, "shiftWithinLength", json_boolean(shiftWithinLength));
		json_object_set_new(rootJ, "quantizeScale", json_integer(quantizeScale));
		json_object_set_new(rootJ, "quantizeRoot", json_integer(quantizeRoot));
		json_object_set_new(rootJ, "lockSteps", json_boolean(lockSteps));
		json_object_set_new(rootJ, "oneShot", json_boolean(oneShot));
		json_object_set_new(rootJ, "seqWaits", json_boolean(seqWaits));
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
		bool playsAll = false;
		// Claimed while copied, so another thread's post can't land mid-copy
		int ready = 2;
		if (pendingState.compare_exchange_strong(ready, 1, std::memory_order_acq_rel)) {
			s = pending.seq;
			// A file's sequence, or a patch's that has yet to turn LENGTH up
			playsAll = pendingHasTake && (pendingSavesUndo || loadPlaysAll.load());
			if (pendingHasTake) {
				uiSources = pending.src;
				k = &uiSources;
			}
			pendingState.store(2, std::memory_order_release);
		}
		// A sequence waiting for the clock is the one chosen, and the one
		// "sequence" names. It has no recording.
		else if (loadWaiting.load(std::memory_order_acquire) && waitingSeq.read(s)) {
			playsAll = true;
			uiSources = Sources();
			k = &uiSources;
		}
		else if (snapshot.read(uiSnapshot))
			s = uiSnapshot.seq;
		if (!k && sources.read(uiSources))
			k = &uiSources;
		sequenceToJson(rootJ, s);
		if (playsAll)
			json_object_set_new(rootJ, "playsAll", json_true());
		json_object_set_new(rootJ, "sequenceFolder", json_string(seqFolder.get().c_str()));
		json_object_set_new(rootJ, "sequence", json_string(currentSeq.get().c_str()));
		if (k && k->have) {
			int c = clamp(k->log.count, 0, shapes::kMaxEvents);
			json_object_set_new(rootJ, "logTimes", numberArray(k->log.times, c));
			json_object_set_new(rootJ, "logValues", numberArray(k->log.values, c));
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

	// Sets v only when the key holds a finite number
	static void readNumber(json_t* rootJ, const char* key, double& v) {
		json_t* j = json_object_get(rootJ, key);
		if (j && json_is_number(j) && std::isfinite(json_number_value(j)))
			v = json_number_value(j);
	}

	// The numbers in an array, up to max; anything else ends it there
	static std::vector<double> readArray(json_t* rootJ, const char* key, int max) {
		std::vector<double> out;
		json_t* a = json_object_get(rootJ, key);
		if (!a || !json_is_array(a))
			return out;
		int n = std::min((int) json_array_size(a), max);
		for (int i = 0; i < n; i++) {
			json_t* j = json_array_get(a, i);
			if (!j || !json_is_number(j) || !std::isfinite(json_number_value(j)))
				break;
			out.push_back(json_number_value(j));
		}
		return out;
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
		editRange = (shapes::Range) intOf(rootJ, "editRange", 0, (int) shapes::Range::kNumRanges - 1, (int) shapes::Range::Bipolar10);
		// Patches from before Edit range: none
		json_t* widthJ = json_object_get(rootJ, "editWidth");
		editWidth = widthJ && json_is_number(widthJ) ? std::clamp((double) json_number_value(widthJ), 0.0, 20.0) : 0.0;
		json_t* stopJ = json_object_get(rootJ, "stopAtLoop");
		stopAtLoop = stopJ && json_is_true(stopJ);
		json_t* shiftJ = json_object_get(rootJ, "shiftWithinLength");
		shiftWithinLength = !shiftJ || json_is_true(shiftJ);
		quantizeScale = intOf(rootJ, "quantizeScale", 0, shapes::kNumScales - 1, 0);
		quantizeRoot = intOf(rootJ, "quantizeRoot", 0, 11, 0);
		lockSteps = json_is_true(json_object_get(rootJ, "lockSteps"));
		json_t* shotJ = json_object_get(rootJ, "oneShot");
		oneShot = shotJ && json_is_true(shotJ);
		json_t* waitsJ = json_object_get(rootJ, "stepWaits");
		stepWaits = !waitsJ || json_is_true(waitsJ);
		json_t* seqWaitsJ = json_object_get(rootJ, "seqWaits");
		seqWaits = !seqWaitsJ || json_is_true(seqWaitsJ);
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
		patchLoaded.store(true);
		loadPlaysAll.store(json_is_true(json_object_get(rootJ, "playsAll")));
		post(nullptr, &t, true);
		rereference.store(true);
	}

	// Missing or bad data gives an empty sequence; shapes::sequenceFrom()
	// brings the rest into range
	static void parseSequence(json_t* rootJ, shapes::StepSequence& s) {
		shapes::SequenceFields f;
		readNumber(rootJ, "tempoBpm", f.tempoBpm);
		readNumber(rootJ, "refBpm", f.refBpm);
		readNumber(rootJ, "swing", f.swing);
		f.grid = !json_is_false(json_object_get(rootJ, "grid"));
		f.values = readArray(rootJ, "values", shapes::kMaxSteps);
		f.durations = readArray(rootJ, "durations", shapes::kMaxSteps);
		f.set = readArray(rootJ, "set", shapes::kMaxSet);
		json_t* offJ = json_object_get(rootJ, "trigOff");
		size_t k;
		json_t* iJ;
		if (json_is_array(offJ))
			json_array_foreach(offJ, k, iJ) {
				if (json_is_integer(iJ))
					f.trigOff.push_back(json_integer_value(iJ));
			}
		f.trigRow = json_is_true(json_object_get(rootJ, "trigRow"));
		s = shapes::sequenceFrom(f);
		// TEMPO's own rounding and range
		if (s.refBpm > 0.0)
			s.refBpm = shapeui::bpmOf((float) s.refBpm);
	}

	static void parseLog(json_t* rootJ, Sources& t) {
		double end = NAN;
		readNumber(rootJ, "logEnd", end);
		shapes::logFrom(readArray(rootJ, "logTimes", shapes::kMaxEvents), readArray(rootJ, "logValues", shapes::kMaxEvents),
		                end, t.log, t.logEnd);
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
	// Deletes a sequence file. MetaModule can't delete files, so there it's
	// emptied instead, which drops it from the list (as Weaver's presets).
	static bool removeSequenceFile(const std::string& path) {
		if (system::remove(path))
			return true;
		FILE* f = std::fopen(path.c_str(), "wb");
		return f && std::fclose(f) == 0;
	}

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
		int n = (int) seqEntries.size();
		int i;
		int c = currentIndex();
		if (loadWaiting.load(std::memory_order_acquire) && c >= 0)
			// A load is waiting: go on from it, not from the sequence still playing
			i = ((c + delta) % n + n) % n;
		else
			i = shapes::stepIndex(matchingSequence(uiSaved), c, n, delta);
		const SeqEntry& e = seqEntries[i];
		// A whole take with no recording; every saved step plays (the audio
		// thread turns LENGTH up full when it plays it)
		seqLoadTake = Take();
		seqLoadTake.seq = e.seq;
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
			removeSequenceFile(replaced);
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

	// The listed file Rename and Duplicate act on: the one the display names
	// (a load waiting for the clock, else the file holding these steps); -1,
	// with a message, for none
	int namedEntry() {
		bool busy;
		if (!savedForm(uiSaved, busy)) {
			if (busy)
				showMessage("RECORDING");
			return -1;
		}
		scanSequences();
		int i;
		if (loadWaiting.load(std::memory_order_acquire))
			i = currentIndex();
		else
			i = uiSaved.count > 0 ? matchingSequence(uiSaved) : -1;
		if (i < 0)
			showMessage("NOT SAVED");
		return i;
	}

	// A second file with the same steps, "<name> copy"; the copy becomes the current one
	void duplicateSequence() {
		int i = namedEntry();
		if (i < 0)
			return;
		std::string stem = shapes::copyName(seqEntries[i].name, fileNames(seqDir));
		if (!writeSequenceFile(system::join(seqDir, stem + ".json"), seqEntries[i].seq)) {
			showMessage("DUPLICATE FAILED");
			return;
		}
		currentSeq.set(stem);
		showMessage("SAVED " + stem);
		scanSequences();
	}

	// Rename's choice: the file moves to that name, and to that folder,
	// which is the one to use from now on (as after Save as)
	void renameChosen(const std::string& oldPath, std::string path) {
		if (string::lowercase(system::getExtension(path)) != ".json")
			path += ".json";
		if (!readSequenceFile(oldPath, renameSeq)) {
			showMessage("RENAME FAILED");
			return;
		}
		bool ok;
		if (string::lowercase(path) == string::lowercase(oldPath))
			// The same file, or only the case changes: writing then removing would lose it
			ok = path == oldPath || system::rename(oldPath, path);
		else {
			ok = writeSequenceFile(path, renameSeq);
			if (ok)
				removeSequenceFile(oldPath);
		}
		if (!ok) {
			showMessage("RENAME FAILED");
			return;
		}
		std::string folder = system::getDirectory(path);
		seqFolder.set(folder == defaultSeqFolder() ? "" : folder);
		std::string stem = system::getStem(path);
		currentSeq.set(stem);
		showMessage("RENAMED " + stem);
		scanSequences();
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
		dialogRename = false;
		openDialog(dir, name);
	}

	// File thread: the browser for Rename, at the named file
	void renameSequence() {
		int i = namedEntry();
		if (i < 0)
			return;
		std::string dir = dialogFolder(seqDir);
		if (dir.empty()) {
			showMessage("NO CARD OR DRIVE");
			return;
		}
		renameFrom = system::join(seqDir, seqEntries[i].file);
		dialogRename = true;
		openDialog(dir, seqEntries[i].file);
	}

	void openDialog(const std::string& dir, const std::string& name) {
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

	void renameSequence() {
		int i = namedEntry();
		if (i < 0)
			return;
		std::string oldPath = system::join(seqDir, seqEntries[i].file);
		osdialog_filters* filters = osdialog_filters_parse("Mockingbird sequence:json");
		char* path = osdialog_file(OSDIALOG_SAVE, dialogFolder(seqDir).c_str(), seqEntries[i].file.c_str(), filters);
		osdialog_filters_free(filters);
		if (!path)
			return;
		std::string chosen = path;
		std::free(path);
		renameChosen(oldPath, chosen);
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
		if (!removeSequenceFile(system::join(seqDir, e.file))) {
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
			if (dialogRename)
				renameChosen(renameFrom, chosen);
			else
				saveChosen(chosen);
		}
		if (saveAsRequest.exchange(false))
			saveAs();
		if (renameRequest.exchange(false))
			renameSequence();
#endif
		if (seqDuplicateRequest.exchange(false))
			duplicateSequence();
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
		// A load waiting for the clock shows its name at once
		if (loadWaiting.load(std::memory_order_acquire)) {
			seqTitle.set(currentSeq.get());
			return;
		}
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
		widget::Widget* display = createMockingbirdDisplay(mm2px(Vec(1.5, 17.0)), module);
#ifdef METAMODULE
		display->box.size = mm2px(Vec(78.0, 39.0));
		addChild(display);
		// Positions match panel-specs/mockingbird-mm.yaml
		// SEQUENCE beside the display (read in process(), the files handled off the audio thread)
		addParam(createParamCentered<TL1105>(mm2px(Vec(89.805, 29.0)), module, M::SEQ_PREV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(98.42, 29.0)), module, M::SEQ_INPUT));
		addParam(createParamCentered<TL1105>(mm2px(Vec(107.035, 29.0)), module, M::SEQ_NEXT_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(94.345, 48.5)), module, M::SEQ_SAVE_PARAM));
		addParam(createParamCentered<SequenceDeleteButton>(mm2px(Vec(102.495, 48.5)), module, M::SEQ_DELETE_PARAM));
		// RECORD row
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(21.181, rRec)), module, M::CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.877, rRec)), module, M::TRIG_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<RedLight>>(mm2px(Vec(68.158, rRec)), module, M::RECORD_PARAM, M::RECORD_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(76.658, rRec)), module, M::RECORD_INPUT));
		// TEMPO: the PLAY plate's tab beside the RECORD row
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(106.84, rRec)), module, M::TEMPO_PARAM));
#else
		display->box.size = mm2px(Vec(113.84, 39.0));
		addChild(display);
		// Positions match panel-specs/mockingbird.yaml
		// RECORD row, SEQUENCE at its right (read in process(), the files handled off the audio thread)
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(8.51, rRec)), module, M::CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(21.295, rRec)), module, M::TRIG_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<RedLight>>(mm2px(Vec(33.665, rRec)), module, M::RECORD_PARAM, M::RECORD_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(42.165, rRec)), module, M::RECORD_INPUT));
		addParam(createParamCentered<TL1105>(mm2px(Vec(56.115, rRec)), module, M::SEQ_PREV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(64.73, rRec)), module, M::SEQ_INPUT));
		addParam(createParamCentered<TL1105>(mm2px(Vec(73.345, rRec)), module, M::SEQ_NEXT_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(84.075, rRec)), module, M::SEQ_SAVE_PARAM));
		addParam(createParamCentered<SequenceDeleteButton>(mm2px(Vec(92.225, rRec)), module, M::SEQ_DELETE_PARAM));
		// TEMPO: the PLAY plate's tab beside the RECORD row (15.52 mm wide on VCV, 17 on MetaModule)
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(107.58, rRec)), module, M::TEMPO_PARAM));
#endif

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
		// Bottom row: SELECT, EDIT, SET TRIG, then CLOCK, TRIG, EOC and OUT
		const float rBot = 115.059f;
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(8.4, rBot)), module, M::SELECT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18.2, rBot)), module, M::SELECT_INPUT));
		addParam(createParamCentered<EditKnobWidget>(mm2px(Vec(29.115, rBot)), module, M::EDIT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(38.915, rBot)), module, M::EDIT_INPUT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(51.272, rBot)), module, M::STEP_TRIG_PARAM));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(70.068, rBot)), module, M::CLOCK_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(82.537, rBot)), module, M::TRIG_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(93.919, rBot)), module, M::EOC_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(106.637, rBot)), module, M::MAIN_OUTPUT));
	}

#ifndef METAMODULE
	// VCV: the file work, and history steps for the sequence's changes. On
	// MetaModule the worker does the file work (a widget there only runs
	// while it's on screen) and there's no history. With no step() override
	// on MetaModule, the display is "Display 0" in plugin-mm.json.
	void step() override {
		ModuleWidget::step();
		Mockingbird* m = getModule<Mockingbird>();
		if (!m)
			return;
		ampersand->setVisible(m->chickBeside);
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
		MockingbirdSnapshot& snap = module->uiSnapshot;
		bool known = module->snapshot.read(snap);
		// A recording's result is on its way: it replaces the sequence
		bool idle = known && !snap.recording && !snap.analysing;
		menu->addChild(createMenuItem("Undo", "", [=]() { module->undoRequest.store(true); },
			!(idle && snap.haveUndo)));
#ifdef METAMODULE
		// The file thread lists the folder, then opens the browser
		menu->addChild(createMenuItem("Save sequence as...", "", [=]() { module->saveAsRequest.store(true); }, !(idle && snap.seq.count > 0)));
#else
		menu->addChild(createMenuItem("Save sequence as...", "", [=]() { module->saveAs(); }, !(idle && snap.seq.count > 0)));
#endif
		// The saved file the display names
		bool named = idle && !module->seqTitle.get().empty();
#ifdef METAMODULE
		menu->addChild(createMenuItem("Rename sequence...", "", [=]() { module->renameRequest.store(true); }, !named));
#else
		menu->addChild(createMenuItem("Rename sequence...", "", [=]() { module->renameSequence(); }, !named));
#endif
		menu->addChild(createMenuItem("Duplicate sequence", "", [=]() { module->seqDuplicateRequest.store(true); }, !named));
		// The sequence changes as history steps of their own (see the widget's step())
		menu->addChild(createMenuItem("Undo loop trim", "", [=]() { module->rebuildRequest.store(1); },
			!(idle && snap.haveSources)));
		menu->addChild(createMenuItem("Rebuild without grid", "", [=]() { module->rebuildRequest.store(2); },
			!(idle && snap.haveSources)));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("RECORD"));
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
		menu->addChild(createMenuLabel("PLAY"));
		menu->addChild(createIndexSubmenuItem("When Clock unpatched", {"Detect steps automatically", "Use internal clock"},
			[=]() { return module->detectSetting ? 0 : 1; },
			[=](int i) {
				withMenuUndo(module, "set when Clock unpatched", [=]() { module->detectSetting = i == 0; });
			}));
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
		menu->addChild(createBoolMenuItem("STEP CV waits for clock", "",
			[=]() { return module->stepWaits; },
			[=](bool on) {
				withMenuUndo(module, "set STEP CV waits for clock", [=]() { module->stepWaits = on; });
			}));
		menu->addChild(createBoolMenuItem("Sequence change waits for clock", "",
			[=]() { return module->seqWaits; },
			[=](bool on) {
				withMenuUndo(module, "set sequence change waits for clock", [=]() { module->seqWaits = on; });
			}));
		menu->addChild(createBoolMenuItem("One-shot on Reset", "",
			[=]() { return module->oneShot; },
			[=](bool on) {
				withMenuUndo(module, "set one-shot on reset", [=]() { module->oneShot = on; });
			}));
		menu->addChild(createBoolMenuItem("Shift only notes up to Length", "",
			[=]() { return module->shiftWithinLength; },
			[=](bool b) {
				withMenuUndo(module, "set shift only notes up to length", [=]() { module->shiftWithinLength = b; });
			}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("EDIT"));
		menu->addChild(createIndexSubmenuItem("Edit mode", {"Continuous", "Chromatic", "Matching"},
			[=]() { return (int) module->editModeSetting; },
			[=](int i) {
				withMenuUndo(module, "set edit mode", [=]() { module->editModeSetting = (shapes::EditMode) i; });
			}));
		// EDIT's travel, Chick's EDIT knobs included; in the other birds' order
		static const shapes::Range kEditRanges[] = {shapes::Range::Bipolar5, shapes::Range::Bipolar10, shapes::Range::Unipolar5, shapes::Range::Unipolar10};
		menu->addChild(createIndexSubmenuItem("Voltage range", {"+-5 V", "+-10 V", "0-5 V", "0-10 V"},
			[=]() {
				for (int i = 0; i < 4; i++)
					if (module->editRange == kEditRanges[i])
						return i;
				return 1;
			},
			[=](int i) {
				withMenuUndo(module, "set voltage range", [=]() { module->editRange = kEditRanges[i]; });
			}));
		// A window around the steps, inside Range
		static const double kEditWidths[] = {1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 0.0};
		menu->addChild(createIndexSubmenuItem("Edit knob/CV range", {"1 V", "1.5 V", "2 V", "2.5 V", "3 V", "4 V", "5 V", "None"},
			[=]() {
				for (int i = 0; i < (int) LENGTHOF(kEditWidths); i++)
					if (module->editWidth == kEditWidths[i])
						return i;
				return (int) LENGTHOF(kEditWidths) - 1;
			},
			[=](int i) {
				withMenuUndo(module, "set edit knob/CV range", [=]() { module->editWidth = kEditWidths[i]; });
			}));
		menu->addChild(createBoolMenuItem("Lock steps once triggered", "",
			[=]() { return module->lockSteps; },
			[=](bool b) {
				withMenuUndo(module, "set lock steps once triggered", [=]() { module->lockSteps = b; });
			}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("OUT"));
		std::vector<std::string> scaleNames;
		for (const shapes::QuantizeScale& sc : shapes::kScales)
			scaleNames.push_back(sc.name);
		// An attached Cuckoo's SCALE and ROOT set these, and they stay when it goes
		if (module->cuckooLinked.load(std::memory_order_relaxed)) {
			int sc = clamp(module->quantizeScale, 0, shapes::kNumScales - 1);
			std::string q = sc == 0 ? std::string(shapes::kScales[0].name)
				: std::string(shapes::kRootNames[clamp(module->quantizeRoot, 0, 11)]) + " " + shapes::kScales[sc].name;
			menu->addChild(createMenuLabel("Quantize output: " + q + ", set by Cuckoo"));
		}
		else {
			menu->addChild(createIndexSubmenuItem("Quantize output", scaleNames,
				[=]() { return module->quantizeScale; },
				[=](int i) {
					withMenuUndo(module, "set quantize output", [=]() { module->quantizeScale = i; });
				}));
			menu->addChild(createIndexSubmenuItem("Quantizer root", std::vector<std::string>(shapes::kRootNames, shapes::kRootNames + 12),
				[=]() { return module->quantizeRoot; },
				[=](int i) {
					withMenuUndo(module, "set quantizer root", [=]() { module->quantizeRoot = i; });
				}));
		}
		menu->addChild(createIndexSubmenuItem("Idle output", {"Last value", "First value", "0 V"},
			[=]() { return (int) module->idleOutput; },
			[=](int i) {
				withMenuUndo(module, "set idle output", [=]() { module->idleOutput = (shapes::IdleOutput) i; });
			}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("DISPLAY"));
		// Off: the display's scale is the Range setting, fixed
		menu->addChild(createBoolMenuItem("Rescale display on note changes", "",
			[=]() { return module->rescaleDisplay; },
			[=](bool b) {
				withMenuUndo(module, "set rescale display", [=]() { module->rescaleDisplay = b; });
			}));
#ifdef METAMODULE
		// Kept in the patch: MetaModule has no settings.json
		menu->addChild(createBoolMenuItem("Color-blind mode", "",
			[=]() { return module->colorBlind; },
			[=](bool b) { module->colorBlind = b; }));
#else
		// For every Mockingbird, kept in Rack's settings rather than the patch
		menu->addChild(createBoolPtrMenuItem("Color-blind mode", "", &mockingbirdColorBlind));
#endif
	}
};

// A Chick's Edit travel: its own range, else Mockingbird's
static void chickRange(Mockingbird* m, double span, double& lo, double& hi) {
	lo = span > 0.0 ? -span : m->uiWinLo.load(std::memory_order_relaxed);
	hi = span > 0.0 ? span : m->uiWinHi.load(std::memory_order_relaxed);
}

bool mockingbirdEditText(Module* host, double knob, double span, std::string& out) {
	Mockingbird* m = dynamic_cast<Mockingbird*>(host);
	if (!m)
		return false;
	shapes::EditMode mode = m->editMode();
	double lo, hi;
	chickRange(m, span, lo, hi);
	float v = shapes::valueForKnob(m->uiSequence(), knob, mode, lo, hi);
	out = string::f("%+.3f V", v);
	return true;
}

bool mockingbirdKnobForVolts(Module* host, float volts, double span, double& knob) {
	Mockingbird* m = dynamic_cast<Mockingbird*>(host);
	if (!m || !std::isfinite(volts))
		return false;
	// On the value the step will take (a semitone, a set value), so the knob
	// sits where it picks up
	const shapes::StepSequence& s = m->uiSequence();
	shapes::EditMode mode = m->editMode();
	double lo, hi;
	chickRange(m, span, lo, hi);
	float v = shapes::valueForKnob(s, shapes::knobForValue(s, volts, mode, lo, hi), mode, lo, hi);
	knob = shapes::knobForValue(s, v, mode, lo, hi);
	return true;
}

Model* modelMockingbird = createModel<Mockingbird, MockingbirdWidget>("Mockingbird");

