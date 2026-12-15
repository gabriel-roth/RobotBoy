#include "plugin.hpp"
#include "Comte.hpp"
#include "DescartesTuning.hpp"
#include "descartes/Transport.hpp"
#include <atomic>

// Descartes: a topographic drum sequencer (Grids' pattern generator, see
// src/descartes/NOTICE.md) with four learned percussion outputs behind RATIO (HAND HI,
// HAND LO, BELL, SHAKER).
// The engine and transport are Rack-free (src/descartes/); this reads the
// knobs once per clock tick, detects the edges and drives the jacks and lights.
// While a Comte shows it, it also publishes a preview of the bar with the
// knobs as they are now (ComteSnapshot).

// FREEZE as dataToJson saves it, published by process() (toJson runs while
// the audio thread steps)
struct FreezeSave {
	bool frozen = false;
	descartes::FrozenState state;
	descartes::HeldChannel channels[descartes::kNumChannels];
};

struct Descartes : Module, ComteSource, MenuUndoFilter {
	// Panel order: transport, pattern, voices
	enum ParamId {
		TEMPO_PARAM,
		SWING_PARAM,
		RUN_PARAM,
		RESET_PARAM,
		X_PARAM,
		Y_PARAM,
		CHAOS_PARAM,
		RATIO_PARAM,
		INTERPLAY_PARAM,
		JITTER_PARAM,
		FREEZE_PARAM,
		FILL_K_PARAM,
		FILL_S_PARAM,
		FILL_H_PARAM,
		HAND_DENSITY_PARAM,
		BELL_DENSITY_PARAM,
		SHAKER_DENSITY_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		TEMPO_INPUT,
		SWING_INPUT,
		RUN_INPUT,
		RESET_INPUT,
		X_INPUT,
		Y_INPUT,
		CHAOS_INPUT,
		RATIO_INPUT,
		INTERPLAY_INPUT,
		JITTER_INPUT,
		FREEZE_INPUT,
		FILL_K_INPUT,
		FILL_S_INPUT,
		FILL_H_INPUT,
		HAND_DENSITY_INPUT,
		BELL_DENSITY_INPUT,
		SHAKER_DENSITY_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		K_OUTPUT,
		ACC_K_OUTPUT,
		S_OUTPUT,
		ACC_S_OUTPUT,
		H_OUTPUT,
		ACC_H_OUTPUT,
		HAND_HI_OUTPUT,
		HAND_LO_OUTPUT,
		BELL_OUTPUT,
		SHAKER_OUTPUT,
		BAR_OUTPUT,
		OUTPUTS_LEN
	};
	// One per output, in the same order, then the buttons'
	enum LightId {
		K_LIGHT,
		ACC_K_LIGHT,
		S_LIGHT,
		ACC_S_LIGHT,
		H_LIGHT,
		ACC_H_LIGHT,
		HAND_HI_LIGHT,
		HAND_LO_LIGHT,
		BELL_LIGHT,
		SHAKER_LIGHT,
		BAR_LIGHT,
		RUN_LIGHT,
		FREEZE_LIGHT,
		LIGHTS_LEN
	};

	// Seconds a light stays lit after its output goes high (a 1 ms trigger
	// would be invisible)
	static constexpr float kLightHold = 0.05f;
	static constexpr int kLightDivision = 16;
	// Samples between readings of TEMPO and SWING
	static constexpr int kClockControlDivision = 16;
	// The internal clock's range with CV (the knob's is Grids', 20-240)
	static constexpr float kMinBpm = 5.f;
	static constexpr float kMaxBpm = 480.f;
	// Samples between checks for a Comte, and between previews while one
	// is attached
	static constexpr int kExpanderDivision = 256;
	static constexpr int kPreviewDivision = 32;

	descartes::Transport transport;
	descartes::Settings settings;
	dsp::SchmittTrigger clockTrigger;
	dsp::SchmittTrigger resetTrigger;
	dsp::BooleanTrigger resetButton;
	dsp::BooleanTrigger freezeTrigger;
	dsp::SchmittTrigger freezeInputTrigger;
	dsp::SchmittTrigger runInputTrigger;
	// The Descartes Tuning's values, or the defaults, as of the last check
	descartes::Tuning baseTuning;
	dsp::ClockDivider clockControlDivider;
	float bpm = 120.f;
	float swing = 0.f;
	float freezeBlink = 0.f;  // seconds, for the pending-unfreeze blink
	dsp::ClockDivider lightDivider;
	dsp::ClockDivider expanderDivider;
	dsp::ClockDivider previewDivider;
	bool comteAttached = false;
	// The Comtes showing this module, as of the last check: each is used
	// only while it is still that neighbor
	Comte* comtes[2] = {};   // right, left
	// Held channels reloaded from a patch wait this long (seconds) for a
	// Comte before they are released
	static constexpr float kComteWait = 5.f;
	// Once it is there, time for a gate to come back up through its cable
	static constexpr float kGateWait = 0.1f;
	float comteWait = 0.f;
	// The knobs as they are now, for the preview (playback reads `settings`,
	// latched when the engine ticks)
	descartes::Settings liveSettings;
	float lightTimer[OUTPUTS_LEN] = {};

	// Context menu settings, saved with the patch. Written by the UI thread,
	// applied by process().
	std::atomic<int> resolution{0};  // 0/1/2 = 4/8/24 PPQN
	std::atomic<bool> gateMode{false};
	std::atomic<bool> waitForBar{true};  // unfreeze at the next bar start
	std::atomic<bool> euclidean{false};
	std::atomic<bool> freezeTriggers{false};  // FREEZE input: triggers, not gates
	Published<FreezeSave> freezeSave;
	uint32_t savedFreezeVersion = 0xFFFFFFFFu;  // the engine's, last published

	Descartes() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(TEMPO_PARAM, 20.f, 240.f, 120.f, "Tempo", " BPM")->randomizeEnabled = false;
		configParam(SWING_PARAM, 0.f, 1.f, 0.f, "Swing", "%", 0.f, 100.f)->randomizeEnabled = false;
		configSwitch(RUN_PARAM, 0.f, 1.f, 1.f, "Run", {"Off", "On"})->randomizeEnabled = false;
		configButton(RESET_PARAM, "Reset");
		configParam(X_PARAM, 0.f, 1.f, 0.5f, "Map X", "%", 0.f, 100.f);
		configParam(Y_PARAM, 0.f, 1.f, 0.5f, "Map Y", "%", 0.f, 100.f);
		configParam(CHAOS_PARAM, 0.f, 1.f, 0.f, "Chaos", "%", 0.f, 100.f);
		configParam(RATIO_PARAM, 0.f, 1.f, 0.5f, "Ratio", "%", 0.f, 100.f);
		configParam(INTERPLAY_PARAM, 0.f, 1.f, 0.5f, "Interplay", "%", 0.f, 200.f);
		configParam(JITTER_PARAM, 0.f, 1.f, 0.f, "Jitter", "%", 0.f, 100.f);
		configButton<LitButtonQuantity<>>(FREEZE_PARAM, "Freeze")->text = [this]() {
			return std::string("Freeze: ") + litOnOff(this, FREEZE_LIGHT);
		};
		configParam(FILL_K_PARAM, 0.f, 1.f, 0.5f, "Kick density", "%", 0.f, 100.f);
		configParam(FILL_S_PARAM, 0.f, 1.f, 0.5f, "Snare density", "%", 0.f, 100.f);
		configParam(FILL_H_PARAM, 0.f, 1.f, 0.5f, "Hat density", "%", 0.f, 100.f);
		configParam(HAND_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Hands density", "%", 0.f, 100.f);
		configParam(BELL_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Bell density", "%", 0.f, 100.f);
		configParam(SHAKER_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Shaker density", "%", 0.f, 100.f);

		configInput(CLOCK_INPUT, "Clock");
		configInput(TEMPO_INPUT, "Tempo CV");
		configInput(SWING_INPUT, "Swing CV");
		configInput(RUN_INPUT, "Run");
		configInput(RESET_INPUT, "Reset");
		configInput(X_INPUT, "Map X CV");
		configInput(Y_INPUT, "Map Y CV");
		configInput(CHAOS_INPUT, "Chaos CV");
		configInput(RATIO_INPUT, "Ratio CV");
		configInput(INTERPLAY_INPUT, "Interplay CV");
		configInput(JITTER_INPUT, "Jitter CV");
		configInput(FREEZE_INPUT, "Freeze");
		configInput(FILL_K_INPUT, "Kick density CV");
		configInput(FILL_S_INPUT, "Snare density CV");
		configInput(FILL_H_INPUT, "Hat density CV");
		configInput(HAND_DENSITY_INPUT, "Hands density CV");
		configInput(BELL_DENSITY_INPUT, "Bell density CV");
		configInput(SHAKER_DENSITY_INPUT, "Shaker density CV");

		configOutput(K_OUTPUT, "Kick");
		configOutput(ACC_K_OUTPUT, "Kick accent");
		configOutput(S_OUTPUT, "Snare");
		configOutput(ACC_S_OUTPUT, "Snare accent");
		configOutput(H_OUTPUT, "Hat");
		configOutput(ACC_H_OUTPUT, "Hat accent");
		configOutput(HAND_HI_OUTPUT, "Hands high");
		configOutput(HAND_LO_OUTPUT, "Hands low");
		configOutput(BELL_OUTPUT, "Bell");
		configOutput(SHAKER_OUTPUT, "Shaker");
		configOutput(BAR_OUTPUT, "Bar");

		clockControlDivider.setDivision(kClockControlDivision);
		clockControlDivider.clock = kClockControlDivision - 1;  // read on the first sample
		lightDivider.setDivision(kLightDivision);
		expanderDivider.setDivision(kExpanderDivision);
		previewDivider.setDivision(kPreviewDivision);

		// Both generators are 16-bit LFSRs, which stick at 0
		uint32_t r = rack::random::u32();
		uint16_t kshSeed = r & 0xFFFF;
		uint16_t percSeed = r >> 16;
		transport.engine().seed(kshSeed ? kshSeed : descartes::Engine::kDefaultKshSeed,
			percSeed ? percSeed : descartes::Engine::kDefaultPercSeed);
		transport.setSampleRate(APP->engine->getSampleRate());
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		transport.setSampleRate(e.sampleRate);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "resolution", json_integer(resolution.load()));
		json_object_set_new(rootJ, "gateMode", json_boolean(gateMode.load()));
		json_object_set_new(rootJ, "waitForBar", json_boolean(waitForBar.load()));
		json_object_set_new(rootJ, "euclidean", json_boolean(euclidean.load()));
		json_object_set_new(rootJ, "freezeTriggers", json_boolean(freezeTriggers.load()));
		// A frozen patch reloads frozen (a pending unfreeze reloads frozen)
		FreezeSave f;
		if (!freezeSave.read(f))
			f = FreezeSave();
		if (f.frozen)
			json_object_set_new(rootJ, "frozen", frozenToJson(f.state));
		json_t* channelsJ = json_object();
		for (int c = 0; c < descartes::kNumChannels; c++)
			if (f.channels[c].held)
				json_object_set_new(channelsJ, std::to_string(c).c_str(), channelToJson(f.channels[c]));
		if (json_object_size(channelsJ))
			json_object_set_new(rootJ, "frozenChannels", channelsJ);
		else
			json_decref(channelsJ);
		return rootJ;
	}

	// Menu undo snapshots leave FREEZE out: undoing a settings change never
	// freezes or unfreezes
	void filterMenuUndoJson(json_t* moduleJ) override {
		json_t* dataJ = json_object_get(moduleJ, "data");
		if (!dataJ)
			return;
		json_object_del(dataJ, "frozen");
		json_object_del(dataJ, "frozenChannels");
		json_object_set_new(dataJ, "keepFreeze", json_true());
	}

	// The engine's freeze state into freezeSave, when it changed. Audio
	// thread, or dataFromJson (exclusive).
	void publishFreeze() {
		const descartes::Engine& e = transport.engine();
		if (e.freezeVersion() == savedFreezeVersion)
			return;
		savedFreezeVersion = e.freezeVersion();
		freezeSave.begin();
		freezeSave.data.frozen = e.frozen();
		freezeSave.data.state = e.frozenState();
		for (int c = 0; c < descartes::kNumChannels; c++)
			freezeSave.data.channels[c] = e.heldChannel(c);
		freezeSave.end();
	}

	static json_t* bytes(const uint8_t* v, int n) {
		json_t* a = json_array();
		for (int i = 0; i < n; i++)
			json_array_append_new(a, json_integer(v[i]));
		return a;
	}
	static void readBytes(json_t* a, uint8_t* v, int n) {
		for (int i = 0; i < n && a; i++)
			if (json_t* x = json_array_get(a, i))
				v[i] = uint8_t(clamp((int) json_integer_value(x), 0, 255));
	}

	static json_t* frozenToJson(const descartes::FrozenState& f) {
		using namespace descartes;
		json_t* j = json_object();
		const Settings& s = f.settings;
		const uint8_t set[10] = {s.x, s.y, s.chaos, s.fill[0], s.fill[1], s.fill[2], s.ratio, s.interplay, s.jitter,
		                         uint8_t(s.euclidean)};
		json_object_set_new(j, "settings", bytes(set, 10));
		const Tuning& t = f.tuning;
		json_object_set_new(j, "pair", bytes(&t.pair[0][0], kNumPercOutputs * kNumPercOutputs));
		json_object_set_new(j, "ksh", bytes(&t.ksh[0][0], kNumPercOutputs * 3));
		json_object_set_new(j, "densityScale", bytes(t.densityScale, kNumPercOutputs));
		json_object_set_new(j, "sparseFloor", bytes(t.sparseFloor, 3));
		const uint8_t strict[3] = {t.strictKs, t.strictH, t.strictPair};
		json_object_set_new(j, "strict", bytes(strict, 3));
		json_object_set_new(j, "perturbation", bytes(f.perturbation, 3));
		uint8_t jit[kNumPercOutputs * 16];
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			jit[i] = uint8_t(f.jitter[i / 16][i % 16] + 128);   // stored offset by 128
		json_object_set_new(j, "jitter", bytes(jit, kNumPercOutputs * 16));
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			jit[i] = uint8_t(f.euclideanDraws[i / 16][i % 16] + 128);
		json_object_set_new(j, "euclideanDraws", bytes(jit, kNumPercOutputs * 16));
		return j;
	}

	// A held channel: its steps as bit masks, step 0 the lowest bit
	static json_t* channelToJson(const descartes::HeldChannel& h) {
		json_t* j = json_object();
		json_object_set_new(j, "triggers", json_integer(h.triggers));
		if (h.euclidean) {
			json_object_set_new(j, "length", json_integer(h.length));
			json_object_set_new(j, "full", json_integer(h.full));
			json_object_set_new(j, "yield", json_integer(h.yield));
			if (h.yield) {
				json_t* kshJ = json_array();
				for (uint32_t m : h.ksh)
					json_array_append_new(kshJ, json_integer(m));
				json_object_set_new(j, "ksh", kshJ);
				json_object_set_new(j, "kshLength", bytes(h.kshLength, 3));
			}
		} else {
			json_object_set_new(j, "accents", json_integer(h.accents));
		}
		return j;
	}
	static descartes::HeldChannel channelFromJson(json_t* j) {
		auto mask = [j](const char* key) { return uint32_t(json_integer_value(json_object_get(j, key))); };
		auto count = [j](const char* key) {
			return uint8_t(clamp((int) json_integer_value(json_object_get(j, key)), 0, 255));
		};
		descartes::HeldChannel h;
		h.held = true;
		h.triggers = mask("triggers");
		h.euclidean = json_object_get(j, "length") != nullptr;
		if (h.euclidean) {
			h.length = count("length");
			h.full = count("full");
			h.yield = mask("yield");
			for (int i = 0; i < 3; i++)
				h.ksh[i] = uint32_t(json_integer_value(json_array_get(json_object_get(j, "ksh"), i)));
			readBytes(json_object_get(j, "kshLength"), h.kshLength, 3);
		} else {
			h.accents = mask("accents");
		}
		return h;
	}

	static descartes::FrozenState frozenFromJson(json_t* j) {
		using namespace descartes;
		FrozenState f;
		// Missing or short values keep the defaults
		const Settings def;
		uint8_t set[10] = {def.x, def.y, def.chaos, def.fill[0], def.fill[1], def.fill[2], def.ratio, def.interplay,
		                   def.jitter, uint8_t(def.euclidean)};
		readBytes(json_is_object(j) ? json_object_get(j, "settings") : nullptr, set, 10);
		if (!json_is_object(j))
			j = nullptr;
		Settings& s = f.settings;
		s.x = set[0]; s.y = set[1]; s.chaos = set[2];
		s.fill[0] = set[3]; s.fill[1] = set[4]; s.fill[2] = set[5];
		s.ratio = set[6]; s.interplay = std::min<uint8_t>(set[7], 200); s.jitter = std::min<uint8_t>(set[8], kJitterMax);
		s.euclidean = set[9] != 0;
		Tuning& t = f.tuning;
		readBytes(json_object_get(j, "pair"), &t.pair[0][0], kNumPercOutputs * kNumPercOutputs);
		readBytes(json_object_get(j, "ksh"), &t.ksh[0][0], kNumPercOutputs * 3);
		readBytes(json_object_get(j, "densityScale"), t.densityScale, kNumPercOutputs);
		readBytes(json_object_get(j, "sparseFloor"), t.sparseFloor, 3);
		uint8_t strict[3] = {t.strictKs, t.strictH, t.strictPair};
		readBytes(json_object_get(j, "strict"), strict, 3);
		t.strictKs = strict[0]; t.strictH = strict[1]; t.strictPair = strict[2];
		readBytes(json_object_get(j, "perturbation"), f.perturbation, 3);
		uint8_t jit[kNumPercOutputs * 16];
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			jit[i] = 128;
		readBytes(json_object_get(j, "jitter"), jit, kNumPercOutputs * 16);
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			f.jitter[i / 16][i % 16] = int8_t(int(jit[i]) - 128);
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			jit[i] = 128;
		readBytes(json_object_get(j, "euclideanDraws"), jit, kNumPercOutputs * 16);
		for (int i = 0; i < kNumPercOutputs * 16; i++)
			f.euclideanDraws[i / 16][i % 16] = int8_t(int(jit[i]) - 128);
		return f;
	}

	void dataFromJson(json_t* rootJ) override {
		json_t* resJ = json_object_get(rootJ, "resolution");
		resolution = resJ ? clamp((int) json_integer_value(resJ), 0, 2) : 0;
		gateMode = json_is_true(json_object_get(rootJ, "gateMode"));
		json_t* waitJ = json_object_get(rootJ, "waitForBar");
		waitForBar = waitJ ? json_is_true(waitJ) : true;
		euclidean = json_is_true(json_object_get(rootJ, "euclidean"));
		freezeTriggers = json_is_true(json_object_get(rootJ, "freezeTriggers"));
		// A menu-undo snapshot (keepFreeze) leaves FREEZE as it is
		if (json_is_true(json_object_get(rootJ, "keepFreeze")))
			return;
		descartes::Engine& e = transport.engine();
		if (json_t* frozenJ = json_object_get(rootJ, "frozen"))
			e.restoreFrozen(frozenFromJson(frozenJ));
		else if (e.frozen())
			e.unfreeze();
		json_t* channelsJ = json_object_get(rootJ, "frozenChannels");
		for (int c = 0; c < descartes::kNumChannels; c++) {
			json_t* j = json_object_get(channelsJ, std::to_string(c).c_str());
			e.restoreChannel(c, json_is_object(j) ? channelFromJson(j) : descartes::HeldChannel());
		}
		comteWait = kComteWait;
		publishFreeze();
	}

	// Knob + CV / 10 V, clamped to 0-1
	float readKnob(int param, int input) {
		return clamp(params[param].getValue() + inputs[input].getVoltage() / 10.f, 0.f, 1.f);
	}
	// The same as an 8-bit value, like Grids' ADC
	uint8_t readControl(int param, int input) {
		return (uint8_t) std::round(readKnob(param, input) * 255.f);
	}

	// The knobs and CVs as they are now. The percussion densities are part of
	// the engine's Tuning, so they go straight to it.
	void readSettings(descartes::Settings& s) {
		s.x = readControl(X_PARAM, X_INPUT);
		s.y = readControl(Y_PARAM, Y_INPUT);
		s.chaos = readControl(CHAOS_PARAM, CHAOS_INPUT);
		s.fill[0] = readControl(FILL_K_PARAM, FILL_K_INPUT);
		s.fill[1] = readControl(FILL_S_PARAM, FILL_S_INPUT);
		s.fill[2] = readControl(FILL_H_PARAM, FILL_H_INPUT);
		s.ratio = readControl(RATIO_PARAM, RATIO_INPUT);
		s.interplay = uint8_t(readKnob(INTERPLAY_PARAM, INTERPLAY_INPUT) * 200.f + 0.5f);
		s.jitter = uint8_t(readKnob(JITTER_PARAM, JITTER_INPUT) * descartes::kJitterMax + 0.5f);
		s.euclidean = euclidean.load(std::memory_order_relaxed);
		applyDensities();
	}

	// Noon = the default scale
	void applyDensities() {
		using namespace descartes;
		const Tuning def;
		Tuning tuning = baseTuning;
		const uint8_t hand =
			densityScaleFromKnob(readKnob(HAND_DENSITY_PARAM, HAND_DENSITY_INPUT), def.densityScale[kHandHi]);
		tuning.densityScale[kHandHi] = hand;
		tuning.densityScale[kHandLo] = hand;
		tuning.densityScale[kBell] =
			densityScaleFromKnob(readKnob(BELL_DENSITY_PARAM, BELL_DENSITY_INPUT), def.densityScale[kBell]);
		tuning.densityScale[kShaker] =
			densityScaleFromKnob(readKnob(SHAKER_DENSITY_PARAM, SHAKER_DENSITY_INPUT), def.densityScale[kShaker]);
		transport.engine().setTuning(tuning);
	}

	// Is a Descartes Tuning on either side, and not bypassed? Its knobs set
	// the engine's Tuning (readSettings adds the densities); with none, the
	// defaults. Read here, every kExpanderDivision samples, with no pointer
	// kept between checks.
	void checkTuning() {
		DescartesTuning* t = dynamic_cast<DescartesTuning*>(rightExpander.module);
		if (!t || t->isBypassed())
			t = dynamic_cast<DescartesTuning*>(leftExpander.module);
		if (t && t->isBypassed())
			t = nullptr;
		descartes::Tuning tuning;
		if (t)
			t->readTuning(tuning);
		baseTuning = tuning;
	}

	// Is a Comte on either side showing this module, and not bypassed? (A
	// Comte between two Descartes shows the left one.)
	void checkComte() {
		auto shows = [this](Module* m) -> Comte* {
			Comte* c = dynamic_cast<Comte*>(m);
			return c && !c->isBypassed() && c->source() == static_cast<ComteSource*>(this) ? c : nullptr;
		};
		comtes[0] = shows(rightExpander.module);
		comtes[1] = shows(leftExpander.module);
		bool attached = comtes[0] || comtes[1];
		// Publish at once on attaching, not up to 32 samples later
		if (attached && !comteAttached)
			previewDivider.reset();
		comteAttached = attached;
	}

	// Comte's FREEZE buttons and gates into the engine. Read every sample, so
	// they act at most a sample late, like a cable.
	void readChannelFreeze(float dt) {
		descartes::Engine& e = transport.engine();
		int wanted = -1;
		Module* const neighbors[2] = {rightExpander.module, leftExpander.module};
		for (int i = 0; i < 2; i++) {
			if (!comtes[i] || comtes[i] != neighbors[i])
				continue;
			int w = comtes[i]->wantedFreeze.load(std::memory_order_relaxed);
			if (w >= 0)
				wanted = wanted < 0 ? w : wanted | w;
		}
		if (wanted >= 0) {
			if (comteWait > 0.f) {
				comteWait = std::min(comteWait, kGateWait) - dt;
				wanted |= e.heldChannels();
			}
		} else {
			// No Comte (or one that hasn't run yet): nothing is wanted, once
			// a reloaded patch has had time to bring its Comte back
			if (comteWait > 0.f) {
				comteWait -= dt;
				return;
			}
			wanted = 0;
		}
		const uint8_t now = e.heldChannels() & ~e.releasingChannels();
		if (wanted != now) {
			descartes::Settings live;
			readSettings(live);
			for (int c = 0; c < descartes::kNumChannels; c++)
				if ((wanted ^ now) >> c & 1)
					e.setChannelFreeze(c, wanted >> c & 1, live);
		}
	}

	void publishPreview() {
		readSettings(liveSettings);
		// Worked out first, so the seqlock's write window is only the copy
		ComteSnapshot p;
		transport.engine().preview(liveSettings, p.preview);
		p.playStep = transport.engine().lastStep();
		const descartes::Engine& e = transport.engine();
		p.euclidean = e.frozen() ? e.frozenState().settings.euclidean : liveSettings.euclidean;
		p.frozen = e.frozen();
		p.channelsHeld = e.heldChannels();
		p.played = e.played();
		p.playedMask = e.playedMask();
		snapshot.begin();
		snapshot.data = p;
		snapshot.end();
	}

	// The FREEZE input: a gate freezes while it is high, a trigger presses
	// the button
	void readFreezeInput() {
		const bool wasHigh = freezeInputTrigger.isHigh();
		const bool rise = freezeInputTrigger.process(inputs[FREEZE_INPUT].getVoltage(), 0.1f, 1.f);
		const bool fall = wasHigh && !freezeInputTrigger.isHigh();
		descartes::Engine& engine = transport.engine();
		const bool staysFrozen = engine.frozen() && !engine.unfreezePending();
		const bool press = freezeTriggers.load(std::memory_order_relaxed) ? rise
			: (rise && !staysFrozen) || (fall && staysFrozen);
		if (press) {
			descartes::Settings now;
			readSettings(now);
			engine.pressFreeze(now);
		}
	}

	// A patched RUN input overrides the button: it runs while the gate is high
	bool readRun() {
		runInputTrigger.process(inputs[RUN_INPUT].getVoltage(), 0.1f, 1.f);
		if (inputs[RUN_INPUT].isConnected())
			return runInputTrigger.s == dsp::SchmittTrigger::HIGH;
		return params[RUN_PARAM].getValue() > 0.5f;
	}

	void process(const ProcessArgs& args) override {
		transport.setResolution(resolution.load(std::memory_order_relaxed));
		transport.setGateMode(gateMode.load(std::memory_order_relaxed));
		descartes::Engine& engine = transport.engine();
		engine.setWaitForBar(waitForBar.load(std::memory_order_relaxed));
		// FREEZE latches the knobs and CVs as they are now
		if (freezeTrigger.process(params[FREEZE_PARAM].getValue() > 0.f)) {
			descartes::Settings now;
			readSettings(now);
			engine.pressFreeze(now);
		}
		readFreezeInput();

		readChannelFreeze(args.sampleTime);

		descartes::TransportIn in;
		const bool resetPressed = resetButton.process(params[RESET_PARAM].getValue() > 0.f);
		in.resetRise = resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f) || resetPressed;
		in.clockPatched = inputs[CLOCK_INPUT].isConnected();
		dsp::SchmittTrigger::Event clock = clockTrigger.processEvent(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		in.clockRise = in.clockPatched && clock == dsp::SchmittTrigger::TRIGGERED;
		in.clockFall = in.clockPatched && clock == dsp::SchmittTrigger::UNTRIGGERED;
		in.run = readRun();
		if (clockControlDivider.process()) {
			// 0 V = the knob's tempo, 1 V/octave
			bpm = clamp(params[TEMPO_PARAM].getValue() * dsp::exp2_taylor5(clamp(inputs[TEMPO_INPUT].getVoltage(), -10.f, 10.f)),
				kMinBpm, kMaxBpm);
			swing = readKnob(SWING_PARAM, SWING_INPUT);
		}
		in.bpm = bpm;
		in.swing = swing;

		// The knobs are read when the engine ticks, when a step may be evaluated
		descartes::TransportOut o = transport.process(in, [this]() -> const descartes::Settings& {
			readSettings(settings);
			return settings;
		});
		// After the press and the tick, which can freeze or unfreeze
		publishFreeze();
		channelsHeld.store(engine.heldChannels(), std::memory_order_relaxed);
		channelsReleasing.store(engine.releasingChannels(), std::memory_order_relaxed);

		if (expanderDivider.process()) {
			checkComte();
			checkTuning();
		}
		if (comteAttached && previewDivider.process())
			publishPreview();

		// Engine bits: triggers 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER;
		// accents 0-2 = K, S, H
		const bool high[OUTPUTS_LEN] = {
			bool(o.triggers & 0x01), bool(o.accents & 0x01), bool(o.triggers & 0x02), bool(o.accents & 0x02),
			bool(o.triggers & 0x04), bool(o.accents & 0x04),
			bool(o.triggers & 0x08), bool(o.triggers & 0x10), bool(o.triggers & 0x20), bool(o.triggers & 0x40),
			o.bar,
		};
		for (int i = 0; i < OUTPUTS_LEN; i++) {
			outputs[i].setVoltage(high[i] ? 10.f : 0.f);
			if (high[i])
				lightTimer[i] = kLightHold;
		}

		if (lightDivider.process()) {
			float dt = args.sampleTime * kLightDivision;
			for (int i = 0; i < OUTPUTS_LEN; i++) {
				lights[i].setBrightnessSmooth(lightTimer[i] > 0.f ? 1.f : 0.f, dt);
				lightTimer[i] = std::max(lightTimer[i] - dt, 0.f);
			}
			// FREEZE: lit while frozen, blinking (4 Hz) while an unfreeze waits
			// for the bar
			float freezeOn = 0.f;
			if (engine.unfreezePending()) {
				freezeBlink += dt;
				if (freezeBlink >= 0.25f)
					freezeBlink -= 0.25f;
				freezeOn = freezeBlink < 0.125f ? 1.f : 0.f;
			} else {
				freezeBlink = 0.f;
				freezeOn = engine.frozen() ? 1.f : 0.f;
			}
			lights[FREEZE_LIGHT].setBrightness(freezeOn);
			lights[RUN_LIGHT].setBrightness(in.run ? 1.f : 0.f);
		}
	}
};

struct DescartesWidget : ModuleWidget {
	DescartesWidget(Descartes* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Descartes.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions from panel-specs/descartes.yaml
		// Transport
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.161, 29.8)), module, Descartes::CLOCK_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(21.622, 29.8)), module, Descartes::TEMPO_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(32.122, 29.8)), module, Descartes::TEMPO_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(44.583, 29.8)), module, Descartes::SWING_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(55.083, 29.8)), module, Descartes::SWING_INPUT));
		addParam(createLightParamCentered<VCVLightBezelLatch<WhiteLight>>(mm2px(Vec(66.344, 29.8)), module,
			Descartes::RUN_PARAM, Descartes::RUN_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(74.844, 29.8)), module, Descartes::RUN_INPUT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(85.555, 29.8)), module, Descartes::RESET_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(94.055, 29.8)), module, Descartes::RESET_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(112.069, 29.8)), module, Descartes::BAR_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(117.269, 25.6)), module, Descartes::BAR_LIGHT));

		// Pattern
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(9.851, 52.0)), module, Descartes::X_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.851, 64.0)), module, Descartes::X_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(26.554, 52.0)), module, Descartes::Y_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(26.554, 64.0)), module, Descartes::Y_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(43.257, 52.0)), module, Descartes::CHAOS_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(43.257, 64.0)), module, Descartes::CHAOS_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(61.960, 52.0)), module, Descartes::RATIO_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(61.960, 64.0)), module, Descartes::RATIO_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(78.663, 52.0)), module, Descartes::INTERPLAY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(78.663, 64.0)), module, Descartes::INTERPLAY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(95.366, 52.0)), module, Descartes::JITTER_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(95.366, 64.0)), module, Descartes::JITTER_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(112.069, 52.0)), module,
			Descartes::FREEZE_PARAM, Descartes::FREEZE_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(112.069, 64.0)), module, Descartes::FREEZE_INPUT));

		// Voices
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(11.243, 86.1)), module, Descartes::FILL_K_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(11.243, 97.7)), module, Descartes::FILL_K_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(30.730, 86.1)), module, Descartes::FILL_S_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(30.730, 97.7)), module, Descartes::FILL_S_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(50.217, 86.1)), module, Descartes::FILL_H_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(50.217, 97.7)), module, Descartes::FILL_H_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(71.703, 86.1)), module, Descartes::HAND_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(71.703, 97.7)), module, Descartes::HAND_DENSITY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(91.190, 86.1)), module, Descartes::BELL_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(91.190, 97.7)), module, Descartes::BELL_DENSITY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(110.677, 86.1)), module, Descartes::SHAKER_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(110.677, 97.7)), module, Descartes::SHAKER_DENSITY_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(6.643, 112.5)), module, Descartes::K_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(6.643, 106.3)), module, Descartes::K_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(15.843, 112.5)), module, Descartes::ACC_K_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(15.843, 106.3)), module, Descartes::ACC_K_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(26.130, 112.5)), module, Descartes::S_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(26.130, 106.3)), module, Descartes::S_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(35.330, 112.5)), module, Descartes::ACC_S_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(35.330, 106.3)), module, Descartes::ACC_S_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(45.617, 112.5)), module, Descartes::H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(45.617, 106.3)), module, Descartes::H_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(54.817, 112.5)), module, Descartes::ACC_H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(54.817, 106.3)), module, Descartes::ACC_H_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(67.103, 112.5)), module, Descartes::HAND_HI_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(67.103, 106.3)), module, Descartes::HAND_HI_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(76.303, 112.5)), module, Descartes::HAND_LO_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(76.303, 106.3)), module, Descartes::HAND_LO_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(91.190, 112.5)), module, Descartes::BELL_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(91.190, 106.3)), module, Descartes::BELL_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(110.677, 112.5)), module, Descartes::SHAKER_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(110.677, 106.3)), module, Descartes::SHAKER_LIGHT));
	}

	void appendContextMenu(Menu* menu) override {
		Descartes* module = getModule<Descartes>();
		if (!module)
			return;

		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Clock resolution", {"4 PPQN", "8 PPQN", "24 PPQN"},
			[=]() { return module->resolution.load(); },
			[=](int i) { withMenuUndo(module, "change clock resolution", [=]() { module->resolution = i; }); }));
		menu->addChild(createIndexSubmenuItem("Outputs", {"Triggers", "Gates"},
			[=]() { return module->gateMode.load() ? 1 : 0; },
			[=](int i) { withMenuUndo(module, "change outputs", [=]() { module->gateMode = i == 1; }); }));
		menu->addChild(createBoolMenuItem("Wait for bar to unfreeze", "",
			[=]() { return module->waitForBar.load(); },
			[=](bool b) { withMenuUndo(module, "change unfreeze timing", [=]() { module->waitForBar = b; }); }));
		menu->addChild(createIndexSubmenuItem("FREEZE input takes", {"Gate", "Trigger"},
			[=]() { return module->freezeTriggers.load() ? 1 : 0; },
			[=](int i) { withMenuUndo(module, "change FREEZE input", [=]() { module->freezeTriggers = i == 1; }); }));
		menu->addChild(createBoolMenuItem("Euclidean mode", "",
			[=]() { return module->euclidean.load(); },
			[=](bool b) { withMenuUndo(module, "change Euclidean mode", [=]() { module->euclidean = b; }); }));
	}
};

Model* modelDescartes = createModel<Descartes, DescartesWidget>("Descartes");
