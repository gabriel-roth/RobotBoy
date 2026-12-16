#include "plugin.hpp"
#include "Comte.hpp"
#include "descartes/ClockTempo.hpp"
#include "descartes/Transport.hpp"
#include "shared/ScreenInk.hpp"
#ifndef METAMODULE
#include "DescartesTuning.hpp"   // a dev tool, VCV only
#endif
#include <atomic>
#include <cstring>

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
	descartes::FrozenFills fills;
};

struct Descartes : Module, ComteSource, MenuUndoFilter {
	// Panel order: transport, pattern, voices, fills. FILL_K, _S and _H are
	// Grids' name for density; the fills' own are FILL and FILL_EVERY on.
	enum ParamId {
		TEMPO_PARAM,
		SWING_PARAM,
		RUN_PARAM,
		RESET_PARAM,
		FREEZE_PARAM,
		X_PARAM,
		Y_PARAM,
		CHAOS_PARAM,
		RATIO_PARAM,
		INTERPLAY_PARAM,
		VARY_PARAM,
		FILL_K_PARAM,
		FILL_S_PARAM,
		FILL_H_PARAM,
		HAND_DENSITY_PARAM,
		BELL_DENSITY_PARAM,
		SHAKER_DENSITY_PARAM,
		FILL_PARAM,
		FILL_EVERY_PARAM,
		FILL_LENGTH_PARAM,
		FILL_TYPE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		TEMPO_INPUT,
		SWING_INPUT,
		RUN_INPUT,
		RESET_INPUT,
		FREEZE_INPUT,
		X_INPUT,
		Y_INPUT,
		CHAOS_INPUT,
		RATIO_INPUT,
		INTERPLAY_INPUT,
		VARY_INPUT,
		FILL_K_INPUT,
		FILL_S_INPUT,
		FILL_H_INPUT,
		HAND_DENSITY_INPUT,
		BELL_DENSITY_INPUT,
		SHAKER_DENSITY_INPUT,
		FILL_INPUT,
		FILL_EVERY_INPUT,
		FILL_LENGTH_INPUT,
		FILL_TYPE_INPUT,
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
		FILL_OUTPUT,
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
		FILL_LIGHT,
		RUN_LIGHT,
		FREEZE_LIGHT,
		FILL_BUTTON_LIGHT,
		LIGHTS_LEN
	};

	// Seconds a light stays lit after its output goes high (a 1 ms trigger
	// would be invisible)
	static constexpr float kLightHold = 0.05f;
	static constexpr int kLightDivision = 16;
	// Samples between readings of TEMPO and SWING
	static constexpr int kClockControlDivision = 16;
	// TEMPO's range (Grids'), and the internal clock's with CV
	static constexpr float kMinTempo = 20.f;
	static constexpr float kMaxTempo = 240.f;
	static constexpr float kMinBpm = 5.f;
	static constexpr float kMaxBpm = 480.f;
	// Samples between checks for a Comte, and between previews while one
	// is attached
	static constexpr int kExpanderDivision = 256;
#ifdef METAMODULE
	// About 30 a second: each works out the whole bar
	static constexpr int kPreviewDivision = 1536;
#else
	static constexpr int kPreviewDivision = 32;
#endif
	// EVERY's positions, in bars
	static constexpr int kNumEvery = 6;
	static constexpr int kEveryBars[kNumEvery] = {0, 2, 4, 8, 16, 32};
	static constexpr int kMaxBeats = 4;

	descartes::Transport transport;
	descartes::Settings settings;
	dsp::SchmittTrigger clockTrigger;
	descartes::ClockTempo clockTempo;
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
	dsp::BooleanTrigger fillButton;
	dsp::SchmittTrigger fillTrigger;
	descartes::FillSettings fill;
	float fillBlink = 0.f;    // seconds, while one is queued
	// For the readout: the fill playing or next (a FillKind), whether there is
	// one, and EVERY and LENGTH with their CV
	std::atomic<int> shownKind{0}, shownEvery{0}, shownBeats{2};
	std::atomic<bool> shownComing{false};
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
	uint8_t mutes = 0, silenced = 0;   // a bit per channel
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
	std::atomic<uint32_t> fillSkips{0};  // bit k: Random never picks FillKind k
	Published<FreezeSave> freezeSave;
	// The engine's and the transport's, last published
	uint32_t savedFreezeVersion = 0xFFFFFFFFu, savedFillsVersion = 0xFFFFFFFFu;

	Descartes() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(TEMPO_PARAM, kMinTempo, kMaxTempo, 120.f, "Tempo", " BPM")->randomizeEnabled = false;
		configParam(SWING_PARAM, 0.f, 1.f, 0.f, "Swing", "%", 0.f, 100.f)->randomizeEnabled = false;
		configSwitch(RUN_PARAM, 0.f, 1.f, 1.f, "Run", {"Off", "On"})->randomizeEnabled = false;
		configButton(RESET_PARAM, "Reset");
		configButton<LitButtonQuantity<>>(FREEZE_PARAM, "Freeze")->text = [this]() {
			return std::string("Freeze: ") + litOnOff(this, FREEZE_LIGHT);
		};
		configParam(X_PARAM, 0.f, 1.f, 0.5f, "Map X", "%", 0.f, 100.f);
		configParam(Y_PARAM, 0.f, 1.f, 0.5f, "Map Y", "%", 0.f, 100.f);
		configParam(CHAOS_PARAM, 0.f, 1.f, 0.f, "Chaos", "%", 0.f, 100.f);
		configParam(RATIO_PARAM, 0.f, 1.f, 0.5f, "Ratio", "%", 0.f, 100.f);
		configParam(INTERPLAY_PARAM, 0.f, 1.f, 0.5f, "Interplay", "%", 0.f, 200.f);
		configParam(VARY_PARAM, 0.f, 1.f, 0.f, "Vary", "%", 0.f, 100.f);
		configParam(FILL_K_PARAM, 0.f, 1.f, 0.5f, "Kick density", "%", 0.f, 100.f);
		configParam(FILL_S_PARAM, 0.f, 1.f, 0.5f, "Snare density", "%", 0.f, 100.f);
		configParam(FILL_H_PARAM, 0.f, 1.f, 0.5f, "Hat density", "%", 0.f, 100.f);
		configParam(HAND_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Hand density", "%", 0.f, 100.f);
		configParam(BELL_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Bell density", "%", 0.f, 100.f);
		configParam(SHAKER_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Shaker density", "%", 0.f, 100.f);
		configButton(FILL_PARAM, "Fill");
		std::vector<std::string> every, lengths, types = {"Random"};
		for (int bars : kEveryBars)
			every.push_back(bars ? string::f("%d bars", bars) : "Off");
		for (int beats = 1; beats <= kMaxBeats; beats++)
			lengths.push_back(string::f(beats == 1 ? "%d beat" : "%d beats", beats));
		for (const char* name : descartes::kFillNames)
			types.push_back(name);
		configSwitch(FILL_EVERY_PARAM, 0.f, kNumEvery - 1, 0.f, "Fill every", every);
		configSwitch(FILL_LENGTH_PARAM, 0.f, kMaxBeats - 1, 1.f, "Fill length", lengths);
		configSwitch(FILL_TYPE_PARAM, 0.f, descartes::kNumFillKinds, 0.f, "Fill type", types);

		configInput(CLOCK_INPUT, "Clock");
		configInput(TEMPO_INPUT, "Tempo CV");
		configInput(SWING_INPUT, "Swing CV");
		configInput(RUN_INPUT, "Run");
		configInput(RESET_INPUT, "Reset");
		configInput(FREEZE_INPUT, "Freeze");
		configInput(X_INPUT, "Map X CV");
		configInput(Y_INPUT, "Map Y CV");
		configInput(CHAOS_INPUT, "Chaos CV");
		configInput(RATIO_INPUT, "Ratio CV");
		configInput(INTERPLAY_INPUT, "Interplay CV");
		configInput(VARY_INPUT, "Vary CV");
		configInput(FILL_K_INPUT, "Kick density CV");
		configInput(FILL_S_INPUT, "Snare density CV");
		configInput(FILL_H_INPUT, "Hat density CV");
		configInput(HAND_DENSITY_INPUT, "Hand density CV");
		configInput(BELL_DENSITY_INPUT, "Bell density CV");
		configInput(SHAKER_DENSITY_INPUT, "Shaker density CV");
		configInput(FILL_INPUT, "Fill");
		configInput(FILL_EVERY_INPUT, "Fill every CV");
		configInput(FILL_LENGTH_INPUT, "Fill length CV");
		configInput(FILL_TYPE_INPUT, "Fill type CV");

		configOutput(K_OUTPUT, "Kick");
		configOutput(ACC_K_OUTPUT, "Kick accent");
		configOutput(S_OUTPUT, "Snare");
		configOutput(ACC_S_OUTPUT, "Snare accent");
		configOutput(H_OUTPUT, "Hat");
		configOutput(ACC_H_OUTPUT, "Hat accent");
		configOutput(HAND_HI_OUTPUT, "Hand high");
		configOutput(HAND_LO_OUTPUT, "Hand low");
		configOutput(BELL_OUTPUT, "Bell");
		configOutput(SHAKER_OUTPUT, "Shaker");
		configOutput(BAR_OUTPUT, "Bar");
		configOutput(FILL_OUTPUT, "Fill");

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
		transport.seedFills(rack::random::u32());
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
		json_t* skipsJ = json_array();
		for (int k = 0; k < descartes::kNumFillKinds; k++)
			if (fillSkips.load() >> k & 1)
				json_array_append_new(skipsJ, json_string(descartes::kFillNames[k]));
		json_object_set_new(rootJ, "randomFillSkips", skipsJ);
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
		// The fills they hold
		if (f.fills.start >= 0) {
			json_t* fillJ = patternToJson(f.fills.fill);
			json_object_set_new(fillJ, "start", json_integer(f.fills.start));
			json_object_set_new(fillJ, "kind", json_integer(f.fills.kind));
			json_object_set_new(rootJ, "frozenFill", fillJ);
		}
		bool parts = false;
		json_t* startsJ = json_array();
		for (int start : f.fills.channelStart) {
			json_array_append_new(startsJ, json_integer(start));
			parts |= start >= 0;
		}
		if (parts) {
			json_t* partsJ = patternToJson(f.fills.channels);
			json_object_set(partsJ, "starts", startsJ);
			json_object_set_new(rootJ, "frozenChannelFills", partsJ);
		}
		json_decref(startsJ);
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
		json_object_del(dataJ, "frozenFill");
		json_object_del(dataJ, "frozenChannelFills");
		json_object_set_new(dataJ, "keepFreeze", json_true());
	}

	// The engine's freeze state into freezeSave, when it changed. Audio
	// thread, or dataFromJson (exclusive).
	void publishFreeze() {
		const descartes::Engine& e = transport.engine();
		if (e.freezeVersion() == savedFreezeVersion && transport.frozenFillsVersion() == savedFillsVersion)
			return;
		savedFreezeVersion = e.freezeVersion();
		savedFillsVersion = transport.frozenFillsVersion();
		freezeSave.begin();
		freezeSave.data.frozen = e.frozen();
		freezeSave.data.state = e.frozenState();
		for (int c = 0; c < descartes::kNumChannels; c++)
			freezeSave.data.channels[c] = e.heldChannel(c);
		freezeSave.data.fills = transport.frozenFills();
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

	// The units with hits: [unit, triggers, accents]
	static json_t* patternToJson(const descartes::FillPattern& p) {
		json_t* hitsJ = json_array();
		for (int u = 0; u < descartes::kUnitsPerBar; u++)
			if (p.triggers[u] || p.accents[u]) {
				const uint8_t hit[3] = {uint8_t(u), p.triggers[u], p.accents[u]};
				json_array_append_new(hitsJ, bytes(hit, 3));
			}
		json_t* j = json_object();
		json_object_set_new(j, "hits", hitsJ);
		return j;
	}
	static void patternFromJson(json_t* j, descartes::FillPattern& p) {
		json_t* hitsJ = json_object_get(j, "hits");
		for (size_t i = 0; i < json_array_size(hitsJ); i++) {
			uint8_t hit[3] = {255, 0, 0};
			readBytes(json_array_get(hitsJ, i), hit, 3);
			if (hit[0] < descartes::kUnitsPerBar) {
				p.triggers[hit[0]] = hit[1] & 0x7F;
				p.accents[hit[0]] = hit[2] & 0x07;
			}
		}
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
		uint32_t skips = 0;
		json_t* skipsJ = json_object_get(rootJ, "randomFillSkips");
		for (size_t i = 0; i < json_array_size(skipsJ); i++)
			if (const char* name = json_string_value(json_array_get(skipsJ, i)))
				for (int k = 0; k < descartes::kNumFillKinds; k++)
					if (!std::strcmp(name, descartes::kFillNames[k]))
						skips |= 1u << k;
		fillSkips = skips;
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
		descartes::FrozenFills fills;
		if (json_t* fillJ = json_object_get(rootJ, "frozenFill")) {
			json_t* startJ = json_object_get(fillJ, "start");
			fills.start = startJ ? (int) json_integer_value(startJ) : -1;
			fills.kind = json_integer_value(json_object_get(fillJ, "kind"));
			patternFromJson(fillJ, fills.fill);
		}
		if (json_t* partsJ = json_object_get(rootJ, "frozenChannelFills")) {
			json_t* startsJ = json_object_get(partsJ, "starts");
			for (int c = 0; c < descartes::kNumChannels; c++)
				if (json_t* startJ = json_array_get(startsJ, c))
					fills.channelStart[c] = json_integer_value(startJ);
			patternFromJson(partsJ, fills.channels);
		}
		transport.restoreFills(fills);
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

	// A stepped knob's position with its CV: 10 V spans it, as on the others
	int readSwitch(int param, int input, int last) {
		return clamp((int) std::round(params[param].getValue() + inputs[input].getVoltage() / 10.f * last), 0, last);
	}

	// The button queues a fill or cancels the one queued; the input only
	// queues, so two triggers in a bar still give a fill
	void readFill() {
		if (fillButton.process(params[FILL_PARAM].getValue() > 0.f)) {
			if (transport.fillQueued())
				transport.cancelFill();
			else
				transport.queueFill();
		}
		if (fillTrigger.process(inputs[FILL_INPUT].getVoltage(), 0.1f, 1.f))
			transport.queueFill();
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
		s.jitter = uint8_t(readKnob(VARY_PARAM, VARY_INPUT) * descartes::kJitterMax + 0.5f);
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
#ifndef METAMODULE
		DescartesTuning* t = dynamic_cast<DescartesTuning*>(rightExpander.module);
		if (!t || t->isBypassed())
			t = dynamic_cast<DescartesTuning*>(leftExpander.module);
		if (t && t->isBypassed())
			t = nullptr;
		descartes::Tuning tuning;
		if (t)
			t->readTuning(tuning);
		baseTuning = tuning;
#endif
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
		// Publish at once on attaching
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

	// Comte's mutes silence a channel's outputs and nothing else: the engine
	// plays on, and the other channels still hear it. At once; but a gate
	// already high when its mute ends stays low, so the next hit is the first.
	void muteOutputs(descartes::TransportOut& o) {
		int wanted = 0;
		Module* const neighbors[2] = {rightExpander.module, leftExpander.module};
		for (int i = 0; i < 2; i++)
			if (comtes[i] && comtes[i] == neighbors[i])
				wanted |= comtes[i]->wantedMutes.load(std::memory_order_relaxed);
		mutes = uint8_t(wanted);
		silenced = mutes | (silenced & (o.triggers | o.accents));
		o.triggers &= ~silenced;
		o.accents &= ~silenced;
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
		p.channelsMuted = mutes;
		p.played = e.played();
		p.playedMask = e.playedMask();
		transport.fillView(liveSettings, p.preview, p.fill);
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
		transport.setRandomSkips(fillSkips.load(std::memory_order_relaxed));
		descartes::Engine& engine = transport.engine();
		engine.setWaitForBar(waitForBar.load(std::memory_order_relaxed));
		// FREEZE latches the knobs and CVs as they are now
		if (freezeTrigger.process(params[FREEZE_PARAM].getValue() > 0.f)) {
			descartes::Settings now;
			readSettings(now);
			engine.pressFreeze(now);
		}
		readFreezeInput();
		readFill();

		readChannelFreeze(args.sampleTime);

		descartes::TransportIn in;
		const bool resetPressed = resetButton.process(params[RESET_PARAM].getValue() > 0.f);
		in.resetRise = resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f) || resetPressed;
		in.clockPatched = inputs[CLOCK_INPUT].isConnected();
		dsp::SchmittTrigger::Event clock = clockTrigger.processEvent(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		in.clockRise = in.clockPatched && clock == dsp::SchmittTrigger::TRIGGERED;
		in.clockFall = in.clockPatched && clock == dsp::SchmittTrigger::UNTRIGGERED;
		clockTempo.process(in.clockPatched, in.clockRise, transport.resolution(), args.sampleTime);
		in.run = readRun();
		if (clockControlDivider.process()) {
			// 0 V = the knob's tempo, 1 V/octave
			const float octaves = clamp(inputs[TEMPO_INPUT].getVoltage(), -10.f, 10.f);
			// With a clock patched, the knob follows its tempo
			const float knob = params[TEMPO_PARAM].getValue();
			const float followed = clockTempo.knob(knob, octaves, kMinTempo, kMaxTempo);
			if (followed != knob)
				params[TEMPO_PARAM].setValue(followed);
			bpm = clamp(followed * dsp::exp2_taylor5(octaves), kMinBpm, kMaxBpm);
			swing = readKnob(SWING_PARAM, SWING_INPUT);
			fill.every = kEveryBars[readSwitch(FILL_EVERY_PARAM, FILL_EVERY_INPUT, kNumEvery - 1)];
			fill.beats = 1 + readSwitch(FILL_LENGTH_PARAM, FILL_LENGTH_INPUT, kMaxBeats - 1);
			fill.type = readSwitch(FILL_TYPE_PARAM, FILL_TYPE_INPUT, descartes::kNumFillKinds);
			transport.setFill(fill);
		}
		in.bpm = bpm;
		in.swing = swing;

		// The knobs are read when the engine ticks, when a step may be evaluated
		descartes::TransportOut o = transport.process(in, [this]() -> const descartes::Settings& {
			readSettings(settings);
			return settings;
		});
		muteOutputs(o);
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
			o.bar, o.fill,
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
			// FILL: lit while one plays, blinking while one is queued
			fillBlink = transport.fillQueued() ? fillBlink + dt : 0.f;
			if (fillBlink >= 0.25f)
				fillBlink -= 0.25f;
			lights[FILL_BUTTON_LIGHT].setBrightness(
				o.fill || (transport.fillQueued() && fillBlink < 0.125f) ? 1.f : 0.f);
			shownKind.store(transport.fillKind(), std::memory_order_relaxed);
			shownComing.store(transport.fillComing(), std::memory_order_relaxed);
			shownEvery.store(fill.every, std::memory_order_relaxed);
			shownBeats.store(fill.beats, std::memory_order_relaxed);
		}
	}
};

// The fill readout: the next fill's name, dim when none is coming, or the
// setting of the knob being turned
struct FillDisplay : widget::Widget {
	Descartes* module = nullptr;
	static constexpr lucarne::Rgb kBackground{0x14, 0x14, 0x14};
	static constexpr float kHold = 1.2f;   // seconds a setting stays up
	static constexpr int kKnobs = 3;
	float last[kKnobs] = {-1.f, -1.f, -1.f};
	int turned = -1;
	double until = 0.0;

	void step() override {
		static const int kParams[kKnobs] = {
			Descartes::FILL_EVERY_PARAM, Descartes::FILL_LENGTH_PARAM, Descartes::FILL_TYPE_PARAM,
		};
		const double now = system::getTime();
		for (int i = 0; module && i < kKnobs; i++) {
			const float v = std::round(module->params[kParams[i]].getValue());
			if (last[i] >= 0.f && v != last[i]) {
				turned = i;
				until = now + kHold;
			}
			last[i] = v;
		}
		if (now >= until)
			turned = -1;
		Widget::step();
	}

	std::string text() const {
		if (!module)
			return "Roll";
		if (turned == 0) {
			const int bars = module->shownEvery.load(std::memory_order_relaxed);
			return bars ? string::f("%d bars", bars) : "Off";
		}
		if (turned == 1) {
			const int beats = module->shownBeats.load(std::memory_order_relaxed);
			return string::f(beats == 1 ? "%d beat" : "%d beats", beats);
		}
		if (turned == 2 && module->params[Descartes::FILL_TYPE_PARAM].getValue() < 0.5f)
			return "Random";
		return descartes::kFillNames[clamp(module->shownKind.load(std::memory_order_relaxed), 0, descartes::kNumFillKinds - 1)];
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		nvgFillColor(args.vg, screenInk(kBackground, 1.f, kBackground));
		nvgFill(args.vg);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1 && !(module && module->isBypassed())) {
			std::shared_ptr<window::Font> f =
				APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
			if (f) {
				const bool bright = !module || turned >= 0 || module->shownComing.load(std::memory_order_relaxed);
				nvgFontFaceId(args.vg, f->handle);
				nvgFontSize(args.vg, mm2px(4.6f));
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				nvgFillColor(args.vg, screenInk({0xff, 0xff, 0xff}, (bright ? 0xf0 : 0x70) / 255.f, kBackground));
				nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, string::uppercase(text()).c_str(), nullptr);
			}
		}
		Widget::drawLayer(args, layer);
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
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.409, 29.8)), module, Descartes::CLOCK_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(22.119, 29.8)), module, Descartes::TEMPO_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(32.619, 29.8)), module, Descartes::TEMPO_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(45.328, 29.8)), module, Descartes::SWING_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(55.828, 29.8)), module, Descartes::SWING_INPUT));
		addParam(createLightParamCentered<VCVLightBezelLatch<WhiteLight>>(mm2px(Vec(67.337, 29.8)), module,
			Descartes::RUN_PARAM, Descartes::RUN_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(75.837, 29.8)), module, Descartes::RUN_INPUT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(86.796, 29.8)), module, Descartes::RESET_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(95.296, 29.8)), module, Descartes::RESET_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(106.806, 29.8)), module,
			Descartes::FREEZE_PARAM, Descartes::FREEZE_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(115.306, 29.8)), module, Descartes::FREEZE_INPUT));

		// Pattern
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(11.476, 50.9)), module, Descartes::X_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(11.476, 61.9)), module, Descartes::X_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(31.429, 50.9)), module, Descartes::Y_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(31.429, 61.9)), module, Descartes::Y_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(51.381, 50.9)), module, Descartes::CHAOS_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(51.381, 61.9)), module, Descartes::CHAOS_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(73.334, 50.9)), module, Descartes::RATIO_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(73.334, 61.9)), module, Descartes::RATIO_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(93.286, 50.9)), module, Descartes::INTERPLAY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(93.286, 61.9)), module, Descartes::INTERPLAY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(113.239, 50.9)), module, Descartes::VARY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(113.239, 61.9)), module, Descartes::VARY_INPUT));

		// Voices
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(11.476, 82.9)), module, Descartes::FILL_K_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(11.476, 93.9)), module, Descartes::FILL_K_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(31.429, 82.9)), module, Descartes::FILL_S_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(31.429, 93.9)), module, Descartes::FILL_S_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(51.381, 82.9)), module, Descartes::FILL_H_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(51.381, 93.9)), module, Descartes::FILL_H_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(73.334, 82.9)), module, Descartes::HAND_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(73.334, 93.9)), module, Descartes::HAND_DENSITY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(93.286, 82.9)), module, Descartes::BELL_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(93.286, 93.9)), module, Descartes::BELL_DENSITY_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(113.239, 82.9)), module, Descartes::SHAKER_DENSITY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(113.239, 93.9)), module, Descartes::SHAKER_DENSITY_INPUT));

		// Fills
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(132.225, 29.8)), module,
			Descartes::FILL_PARAM, Descartes::FILL_BUTTON_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(144.675, 29.8)), module, Descartes::FILL_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(132.225, 48.8)), module, Descartes::FILL_EVERY_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(144.675, 48.8)), module, Descartes::FILL_EVERY_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(132.225, 67.8)), module, Descartes::FILL_LENGTH_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(144.675, 67.8)), module, Descartes::FILL_LENGTH_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(132.225, 86.8)), module, Descartes::FILL_TYPE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(144.675, 86.8)), module, Descartes::FILL_TYPE_INPUT));
		FillDisplay* display = createWidget<FillDisplay>(mm2px(Vec(127.425, 93.3)));
		display->box.size = mm2px(Vec(21.265, 5.5));
		display->module = module;
		addChild(display);

		// Outputs
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(7.725, 112.5)), module, Descartes::K_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(7.725, 106.3)), module, Descartes::K_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(20.175, 112.5)), module, Descartes::ACC_K_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(20.175, 106.3)), module, Descartes::ACC_K_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(32.625, 112.5)), module, Descartes::S_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(32.625, 106.3)), module, Descartes::S_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(45.075, 112.5)), module, Descartes::ACC_S_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(45.075, 106.3)), module, Descartes::ACC_S_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(57.525, 112.5)), module, Descartes::H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(57.525, 106.3)), module, Descartes::H_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(69.975, 112.5)), module, Descartes::ACC_H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(69.975, 106.3)), module, Descartes::ACC_H_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(82.425, 112.5)), module, Descartes::HAND_HI_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(82.425, 106.3)), module, Descartes::HAND_HI_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(94.875, 112.5)), module, Descartes::HAND_LO_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(94.875, 106.3)), module, Descartes::HAND_LO_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(107.325, 112.5)), module, Descartes::BELL_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(107.325, 106.3)), module, Descartes::BELL_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(119.775, 112.5)), module, Descartes::SHAKER_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(119.775, 106.3)), module, Descartes::SHAKER_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(132.225, 112.5)), module, Descartes::BAR_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(132.225, 106.3)), module, Descartes::BAR_LIGHT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(144.675, 112.5)), module, Descartes::FILL_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(144.675, 106.3)), module, Descartes::FILL_LIGHT));
	}

	// A fill type Random leaves out when checked
	struct FillSkipItem : MenuItem {
		Descartes* module = nullptr;
		int kind = 0;

		void step() override {
			rightText = CHECKMARK(module->fillSkips.load() >> kind & 1);
			MenuItem::step();
		}
		void onAction(const ActionEvent& e) override {
			withMenuUndo(module, "change random fill skips", [=]() { module->fillSkips = module->fillSkips.load() ^ (1u << kind); });
#ifndef METAMODULE
			e.unconsume();  // the menu stays open, to check several
#endif
		}
	};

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
		menu->addChild(createSubmenuItem("Random fill skips", "", [=](Menu* sub) {
			for (int k = 0; k < descartes::kNumFillKinds; k++) {
				FillSkipItem* item = createMenuItem<FillSkipItem>(descartes::kFillNames[k]);
				item->module = module;
				item->kind = k;
				sub->addChild(item);
			}
		}));
		menu->addChild(createBoolMenuItem("Euclidean mode", "",
			[=]() { return module->euclidean.load(); },
			[=](bool b) { withMenuUndo(module, "change Euclidean mode", [=]() { module->euclidean = b; }); }));
	}
};

Model* modelDescartes = createModel<Descartes, DescartesWidget>("Descartes");
