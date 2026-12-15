#include "plugin.hpp"
#include "Calque.hpp"
#include "DescartesTuning.hpp"
#include "descartes/Transport.hpp"
#include <atomic>

// Descartes: a topographic drum sequencer (Grids' pattern generator, see
// src/descartes/NOTICE.md) with four learned percussion outputs behind RATIO (HAND HI,
// HAND LO, BELL, SHAKER).
// The engine and transport are Rack-free (src/descartes/); this reads the
// knobs once per clock, detects the edges and drives the jacks and lights.
// While a Calque shows it, it also publishes a preview of the bar with the
// knobs as they are now (CalqueSnapshot).

// FREEZE as dataToJson saves it, published by process() (toJson runs while
// the audio thread steps)
struct FreezeSave {
	bool frozen = false;
	descartes::FrozenState state;
	descartes::HeldChannel channels[descartes::kNumChannels];
};

struct Descartes : Module, CalqueSource, MenuUndoFilter {
	enum ParamId {
		X_PARAM,
		Y_PARAM,
		CHAOS_PARAM,
		FILL_K_PARAM,
		FILL_S_PARAM,
		FILL_H_PARAM,
		RATIO_PARAM,
		HAND_DENSITY_PARAM,
		BELL_DENSITY_PARAM,
		SHAKER_DENSITY_PARAM,
		INTERPLAY_PARAM,
		JITTER_PARAM,
		MODE_PARAM,
		FREEZE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		X_INPUT,
		Y_INPUT,
		CHAOS_INPUT,
		FILL_K_INPUT,
		FILL_S_INPUT,
		FILL_H_INPUT,
		RATIO_INPUT,
		CLOCK_INPUT,
		RESET_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		K_OUTPUT,
		S_OUTPUT,
		H_OUTPUT,
		ACC_K_OUTPUT,
		ACC_S_OUTPUT,
		ACC_H_OUTPUT,
		HAND_HI_OUTPUT,
		HAND_LO_OUTPUT,
		BELL_OUTPUT,
		SHAKER_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		K_LIGHT,
		S_LIGHT,
		H_LIGHT,
		ACC_K_LIGHT,
		ACC_S_LIGHT,
		ACC_H_LIGHT,
		HAND_HI_LIGHT,
		HAND_LO_LIGHT,
		BELL_LIGHT,
		SHAKER_LIGHT,
		FREEZE_LIGHT,
		LIGHTS_LEN
	};

	// Seconds a light stays lit after its output goes high (a 1 ms trigger
	// would be invisible)
	static constexpr float kLightHold = 0.05f;
	static constexpr int kLightDivision = 16;
	// Samples between checks for a Calque, and between previews while one
	// is attached
	static constexpr int kExpanderDivision = 256;
	static constexpr int kPreviewDivision = 32;

	descartes::Transport transport;
	descartes::Settings settings;
	dsp::SchmittTrigger clockTrigger;
	dsp::SchmittTrigger resetTrigger;
	dsp::BooleanTrigger freezeTrigger;
	float freezeBlink = 0.f;  // seconds, for the pending-unfreeze blink
	dsp::ClockDivider lightDivider;
	dsp::ClockDivider expanderDivider;
	dsp::ClockDivider previewDivider;
	bool calqueAttached = false;
	// The Calques showing this module, as of the last check: each is used
	// only while it is still that neighbor
	Calque* calques[2] = {};   // right, left
	// Held channels reloaded from a patch wait this long (seconds) for a
	// Calque before they are released
	static constexpr float kCalqueWait = 5.f;
	// Once it is there, time for a gate to come back up through its cable
	static constexpr float kGateWait = 0.1f;
	float calqueWait = 0.f;
	// The knobs as they are now, for the preview (playback reads `settings`,
	// latched on the clock)
	descartes::Settings liveSettings;
	float lightTimer[OUTPUTS_LEN] = {};

	// Context menu settings, saved with the patch. Written by the UI thread,
	// applied by process().
	std::atomic<int> resolution{0};  // 0/1/2 = 4/8/24 PPQN
	std::atomic<bool> gateMode{false};
	std::atomic<bool> waitForBar{true};  // unfreeze at the next bar start
	Published<FreezeSave> freezeSave;
	uint32_t savedFreezeVersion = 0xFFFFFFFFu;  // the engine's, last published

	Descartes() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(X_PARAM, 0.f, 1.f, 0.5f, "Map X", "%", 0.f, 100.f);
		configParam(Y_PARAM, 0.f, 1.f, 0.5f, "Map Y", "%", 0.f, 100.f);
		configParam(CHAOS_PARAM, 0.f, 1.f, 0.f, "Chaos", "%", 0.f, 100.f);
		configParam(FILL_K_PARAM, 0.f, 1.f, 0.5f, "Fill K", "%", 0.f, 100.f);
		configParam(FILL_S_PARAM, 0.f, 1.f, 0.5f, "Fill S", "%", 0.f, 100.f);
		configParam(FILL_H_PARAM, 0.f, 1.f, 0.5f, "Fill H", "%", 0.f, 100.f);
		configParam(RATIO_PARAM, 0.f, 1.f, 0.5f, "Ratio", "%", 0.f, 100.f);
		configParam(HAND_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Hand density", "%", 0.f, 100.f);
		configParam(BELL_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Bell density", "%", 0.f, 100.f);
		configParam(SHAKER_DENSITY_PARAM, 0.f, 1.f, 0.5f, "Shaker density", "%", 0.f, 100.f);
		configParam(INTERPLAY_PARAM, 0.f, 1.f, 0.5f, "Interplay", "%", 0.f, 200.f);
		configParam(JITTER_PARAM, 0.f, 1.f, 0.f, "Jitter", "%", 0.f, 100.f);
		configSwitch(MODE_PARAM, 0.f, 1.f, 0.f, "Mode", {"Map", "Euclidean"});
		configButton<LitButtonQuantity<>>(FREEZE_PARAM, "Freeze")->text = [this]() {
			return std::string("Freeze: ") + litOnOff(this, FREEZE_LIGHT);
		};

		configInput(X_INPUT, "Map X CV");
		configInput(Y_INPUT, "Map Y CV");
		configInput(CHAOS_INPUT, "Chaos CV");
		configInput(FILL_K_INPUT, "Fill K CV");
		configInput(FILL_S_INPUT, "Fill S CV");
		configInput(FILL_H_INPUT, "Fill H CV");
		configInput(RATIO_INPUT, "Ratio CV");
		configInput(CLOCK_INPUT, "Clock");
		configInput(RESET_INPUT, "Reset");

		configOutput(K_OUTPUT, "K");
		configOutput(S_OUTPUT, "S");
		configOutput(H_OUTPUT, "H");
		configOutput(ACC_K_OUTPUT, "K accent");
		configOutput(ACC_S_OUTPUT, "S accent");
		configOutput(ACC_H_OUTPUT, "H accent");
		configOutput(HAND_HI_OUTPUT, "Hand hi");
		configOutput(HAND_LO_OUTPUT, "Hand lo");
		configOutput(BELL_OUTPUT, "Bell");
		configOutput(SHAKER_OUTPUT, "Shaker");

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
		calqueWait = kCalqueWait;
		publishFreeze();
	}

	// Knob + CV / 10 V, clamped to 0-1, as an 8-bit value like Grids' ADC
	uint8_t readControl(int param, int input) {
		float v = params[param].getValue() + inputs[input].getVoltage() / 10.f;
		v = clamp(v, 0.f, 1.f);
		return (uint8_t) std::round(v * 255.f);
	}

	void readSettings(descartes::Settings& s) {
		s.x = readControl(X_PARAM, X_INPUT);
		s.y = readControl(Y_PARAM, Y_INPUT);
		s.chaos = readControl(CHAOS_PARAM, CHAOS_INPUT);
		s.fill[0] = readControl(FILL_K_PARAM, FILL_K_INPUT);
		s.fill[1] = readControl(FILL_S_PARAM, FILL_S_INPUT);
		s.fill[2] = readControl(FILL_H_PARAM, FILL_H_INPUT);
		s.ratio = readControl(RATIO_PARAM, RATIO_INPUT);
		s.interplay = uint8_t(clamp(params[INTERPLAY_PARAM].getValue(), 0.f, 1.f) * 200.f + 0.5f);
		s.jitter = uint8_t(clamp(params[JITTER_PARAM].getValue(), 0.f, 1.f) * descartes::kJitterMax + 0.5f);
		s.euclidean = params[MODE_PARAM].getValue() > 0.5f;
	}

	// Is a Descartes Tuning on either side, and not bypassed? Its knobs set
	// the engine's Tuning; with none, the defaults. The density knobs here
	// set the per-output density scales (noon = the default scale). Read
	// here, every kExpanderDivision samples, with no pointer kept between
	// checks.
	void checkTuning() {
		DescartesTuning* t = dynamic_cast<DescartesTuning*>(rightExpander.module);
		if (!t || t->isBypassed())
			t = dynamic_cast<DescartesTuning*>(leftExpander.module);
		if (t && t->isBypassed())
			t = nullptr;
		descartes::Tuning tuning;
		if (t)
			t->readTuning(tuning);
		using namespace descartes;
		const Tuning def;
		uint8_t hand = densityScaleFromKnob(params[HAND_DENSITY_PARAM].getValue(), def.densityScale[kHandHi]);
		tuning.densityScale[kHandHi] = hand;
		tuning.densityScale[kHandLo] = hand;
		tuning.densityScale[kBell] = densityScaleFromKnob(params[BELL_DENSITY_PARAM].getValue(), def.densityScale[kBell]);
		tuning.densityScale[kShaker] =
			densityScaleFromKnob(params[SHAKER_DENSITY_PARAM].getValue(), def.densityScale[kShaker]);
		transport.engine().setTuning(tuning);
	}

	// Is a Calque on either side showing this module, and not bypassed? (A
	// Calque between two Descartes shows the left one.)
	void checkCalque() {
		auto shows = [this](Module* m) -> Calque* {
			Calque* c = dynamic_cast<Calque*>(m);
			return c && !c->isBypassed() && c->source() == static_cast<CalqueSource*>(this) ? c : nullptr;
		};
		calques[0] = shows(rightExpander.module);
		calques[1] = shows(leftExpander.module);
		bool attached = calques[0] || calques[1];
		// Publish at once on attaching, not up to 32 samples later
		if (attached && !calqueAttached)
			previewDivider.reset();
		calqueAttached = attached;
	}

	// Calque's FREEZE buttons and gates into the engine. Read every sample, so
	// they act at most a sample late, like a cable.
	void readChannelFreeze(float dt) {
		descartes::Engine& e = transport.engine();
		int wanted = -1;
		Module* const neighbors[2] = {rightExpander.module, leftExpander.module};
		for (int i = 0; i < 2; i++) {
			if (!calques[i] || calques[i] != neighbors[i])
				continue;
			int w = calques[i]->wantedFreeze.load(std::memory_order_relaxed);
			if (w >= 0)
				wanted = wanted < 0 ? w : wanted | w;
		}
		if (wanted >= 0) {
			if (calqueWait > 0.f) {
				calqueWait = std::min(calqueWait, kGateWait) - dt;
				wanted |= e.heldChannels();
			}
		} else {
			// No Calque (or one that hasn't run yet): nothing is wanted, once
			// a reloaded patch has had time to bring its Calque back
			if (calqueWait > 0.f) {
				calqueWait -= dt;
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
		CalqueSnapshot p;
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

		readChannelFreeze(args.sampleTime);

		bool resetRise = resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f);
		dsp::SchmittTrigger::Event clock = clockTrigger.processEvent(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		bool clockRise = clock == dsp::SchmittTrigger::TRIGGERED;
		bool clockFall = clock == dsp::SchmittTrigger::UNTRIGGERED;
		// The knobs are read once per clock, when a step may be evaluated
		if (clockRise)
			readSettings(settings);

		descartes::TransportOut o = transport.process(clockRise, clockFall, resetRise, settings);
		// After the press and the tick, which can freeze or unfreeze
		publishFreeze();
		channelsHeld.store(engine.heldChannels(), std::memory_order_relaxed);
		channelsReleasing.store(engine.releasingChannels(), std::memory_order_relaxed);

		if (expanderDivider.process()) {
			checkCalque();
			checkTuning();
		}
		if (calqueAttached && previewDivider.process())
			publishPreview();

		// Engine bits: triggers 0-6 = K, S, H, HAND HI, HAND LO, BELL, SHAKER;
		// accents 0-2 = K, S, H
		const bool high[OUTPUTS_LEN] = {
			bool(o.triggers & 0x01), bool(o.triggers & 0x02), bool(o.triggers & 0x04),
			bool(o.accents & 0x01), bool(o.accents & 0x02), bool(o.accents & 0x04),
			bool(o.triggers & 0x08), bool(o.triggers & 0x10), bool(o.triggers & 0x20), bool(o.triggers & 0x40),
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

		// Positions from panel-specs/descartes.yaml: columns 8.745 / 23.235 /
		// 37.725 / 52.215 / 66.705, rows 21 to 114 every 15.5, lights at +5.2,
		// -4.2.
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(8.745, 21.0)), module, Descartes::X_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(23.235, 21.0)), module, Descartes::Y_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(37.725, 21.0)), module, Descartes::CHAOS_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(52.215, 21.0)), module, Descartes::RATIO_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(66.705, 21.0)), module, Descartes::HAND_DENSITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(66.705, 36.5)), module, Descartes::BELL_DENSITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(66.705, 52.0)), module, Descartes::SHAKER_DENSITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(66.705, 67.5)), module, Descartes::INTERPLAY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(66.705, 83.0)), module, Descartes::JITTER_PARAM));

		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(8.745, 36.5)), module, Descartes::FILL_K_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(23.235, 36.5)), module, Descartes::FILL_S_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(37.725, 36.5)), module, Descartes::FILL_H_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(52.215, 36.5)), module, Descartes::MODE_PARAM));

		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(8.745, 52.0)), module, Descartes::X_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(23.235, 52.0)), module, Descartes::Y_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(37.725, 52.0)), module, Descartes::CHAOS_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(52.215, 52.0)), module, Descartes::RATIO_INPUT));

		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(8.745, 67.5)), module, Descartes::FILL_K_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(23.235, 67.5)), module, Descartes::FILL_S_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(37.725, 67.5)), module, Descartes::FILL_H_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(52.215, 67.5)), module, Descartes::CLOCK_INPUT));

		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(8.745, 83.0)), module, Descartes::HAND_HI_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(23.235, 83.0)), module, Descartes::HAND_LO_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(37.725, 83.0)), module, Descartes::BELL_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(52.215, 83.0)), module, Descartes::SHAKER_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(13.945, 78.8)), module, Descartes::HAND_HI_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(28.435, 78.8)), module, Descartes::HAND_LO_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(42.925, 78.8)), module, Descartes::BELL_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(57.415, 78.8)), module, Descartes::SHAKER_LIGHT));

		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(8.745, 98.5)), module, Descartes::K_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(23.235, 98.5)), module, Descartes::S_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(37.725, 98.5)), module, Descartes::H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(13.945, 94.3)), module, Descartes::K_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(28.435, 94.3)), module, Descartes::S_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(42.925, 94.3)), module, Descartes::H_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(52.215, 98.5)), module, Descartes::RESET_INPUT));
		addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(mm2px(Vec(66.705, 98.5)), module,
			Descartes::FREEZE_PARAM, Descartes::FREEZE_LIGHT));

		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(8.745, 114.0)), module, Descartes::ACC_K_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(23.235, 114.0)), module, Descartes::ACC_S_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(37.725, 114.0)), module, Descartes::ACC_H_OUTPUT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(13.945, 109.8)), module, Descartes::ACC_K_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(28.435, 109.8)), module, Descartes::ACC_S_LIGHT));
		addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(42.925, 109.8)), module, Descartes::ACC_H_LIGHT));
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
	}
};

Model* modelDescartes = createModel<Descartes, DescartesWidget>("Descartes");
