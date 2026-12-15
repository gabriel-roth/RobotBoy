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

struct Descartes : Module, CalqueSource {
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
	dsp::ClockDivider lightDivider;
	dsp::ClockDivider expanderDivider;
	dsp::ClockDivider previewDivider;
	bool calqueAttached = false;
	// The knobs as they are now, for the preview (playback reads `settings`,
	// latched on the clock)
	descartes::Settings liveSettings;
	float lightTimer[OUTPUTS_LEN] = {};

	// Context menu settings, saved with the patch. Written by the UI thread,
	// applied by process().
	std::atomic<int> resolution{0};  // 0/1/2 = 4/8/24 PPQN
	std::atomic<bool> gateMode{false};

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
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		json_t* resJ = json_object_get(rootJ, "resolution");
		resolution = resJ ? clamp((int) json_integer_value(resJ), 0, 2) : 0;
		gateMode = json_is_true(json_object_get(rootJ, "gateMode"));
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
		auto shows = [this](Module* m) {
			Calque* c = dynamic_cast<Calque*>(m);
			return c && !c->isBypassed() && c->source() == static_cast<CalqueSource*>(this);
		};
		bool attached = shows(rightExpander.module) || shows(leftExpander.module);
		// Publish at once on attaching, not up to 32 samples later
		if (attached && !calqueAttached)
			previewDivider.reset();
		calqueAttached = attached;
	}

	void publishPreview() {
		readSettings(liveSettings);
		// Worked out first, so the seqlock's write window is only the copy
		CalqueSnapshot p;
		transport.engine().preview(liveSettings, p.preview);
		p.playStep = transport.engine().lastStep();
		p.euclidean = liveSettings.euclidean;
		snapshot.begin();
		snapshot.data = p;
		snapshot.end();
	}

	void process(const ProcessArgs& args) override {
		transport.setResolution(resolution.load(std::memory_order_relaxed));
		transport.setGateMode(gateMode.load(std::memory_order_relaxed));

		bool resetRise = resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f);
		dsp::SchmittTrigger::Event clock = clockTrigger.processEvent(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		bool clockRise = clock == dsp::SchmittTrigger::TRIGGERED;
		bool clockFall = clock == dsp::SchmittTrigger::UNTRIGGERED;
		// The knobs are read once per clock, when a step may be evaluated
		if (clockRise)
			readSettings(settings);

		descartes::TransportOut o = transport.process(clockRise, clockFall, resetRise, settings);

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
	}
};

Model* modelDescartes = createModel<Descartes, DescartesWidget>("Descartes");
