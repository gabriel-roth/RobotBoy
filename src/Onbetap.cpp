#include "plugin.hpp"
#include "onbetap/OnbetapFilter.hpp"
#include "onbetap/engine.hpp"
#include "onbetap/drive.hpp"
#include "onbetap/amp_drive.hpp"
#include "onbetap/voicing.hpp"
#include "onbetap/new_voicing.hpp"

// Onbetap: Polivoks-style multimode filter.
//
// Nonlinear TPT two-integrator core (OnbetapFilter), oversampled 2x or 4x,
// one core per stereo side per voice (OnbetapPool, up to 16 voices).
// Cutoff, resonance and drive targets are computed at ~2.5 ms intervals
// (modulate()); the audio path only slews them and runs the oversampled
// solve. Mode switching crossfades over 5 ms, except in Vintage character,
// which switches hard like the factory panel switch. See Filters.md
// (Onbetap: Sources) for the circuit references behind the model.
//
// Drive (classic): onbetap/drive.hpp maps the knob to the core's input gain,
// a constant output makeup and a push into the output VCA, which saturates
// at 9·tanhish(v/9). The new voicing has its own gentler Drive law, no push
// and a 10 V VCA ceiling (new_voicing.hpp).
//
// Amp drive (onbetap/amp_drive.hpp): a post-filter gain stage, 0 to +19 dB
// into a soft saturator, ahead of the output VCA. Skipped at 0.
//
// Voicing: classic (the shipped DSP, kept for old patches) or new (default
// for new instances), matched to Cherry Audio Filtomika: onbetap/
// new_voicing.hpp holds its control laws, OnbetapFilter::processGNew its
// resonance limiter, engine.hpp processSide<true> its taps and output stage.
// modulate() and process() are templated on the voicing so the classic
// instantiation keeps the shipped codegen.

static constexpr float kCLag = 0.25f;              // phase-lag correction: k -= kCLag·cutoffLagCorr(fc)
static constexpr float kOnsetTrim = 0.045f;        // moves the self-oscillation onset from res ~0.72 to ~0.84
static constexpr float kVintageDriftScale = 0.12f; // DriftWalker scale (octaves)
static constexpr float kVintageOffset = 0.03f;     // node offset at 750 Hz, scales with log2 fc
static constexpr float kDcBlockHz = 1.6f;
static constexpr float kModeHysteresis = 0.1f; // Mode CV, in modes (V at full trim)

struct Onbetap : Module {
	enum ParamId {
		CUTOFF_PARAM,
		RES_PARAM,         // Resonance (labelled "Q" on the panel)
		DRIVE_PARAM,
		MODE_PARAM,        // 0=LP 1=BP 2=HP 3=Notch 4=Peak
		CUTOFF_CV_PARAM,   // Cutoff CV attenuverter
		RES_CV_PARAM,      // Resonance CV attenuverter
		DRIVE_CV_PARAM,    // Drive CV attenuverter
		AMP_DRIVE_PARAM,   // post-filter Amp drive (appended: keeps old patch indices)
		AMP_DRIVE_CV_PARAM,// Amp drive CV attenuverter
		MODE_CV_PARAM,     // Mode CV attenuverter (appended)
		PARAMS_LEN
	};
	enum InputId {
		AUDIO_L_INPUT,
		AUDIO_R_INPUT,
		CUTOFF_INPUT,
		RES_INPUT,
		DRIVE_INPUT,
		AMP_DRIVE_INPUT,
		MODE_INPUT,        // Mode CV (appended)
		INPUTS_LEN
	};
	enum OutputId {
		AUDIO_L_OUTPUT,
		AUDIO_R_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		LIGHTS_LEN
	};

	// Character: false = Tamed (stable, playable), true = Vintage (drifty,
	// untuned self-oscillation). New modules start Vintage; patches saved
	// without the key (before the key existed) stay Tamed.
	bool vintageDrift = true;

	// Voicing: true = new, false = classic (JSON "voicing", voicing.hpp).
	bool voicingNew = onbetap::kDefaultVoicingNew;

	onbetap::OnbetapPool pool;
	onbetap::DriftWalker driftL{0x0B617A01u};
	onbetap::DriftWalker driftR{0x0B617A02u};

	// Oversampling, 2x ("CPU efficient") or 4x ("High quality"). The menu
	// sets oversample; process() applies it, since the filter and FIR
	// histories have to be reset on the audio thread.
	static constexpr int kDefaultOversample = 2;
	int oversample = kDefaultOversample;
	int activeOversample = kDefaultOversample;

	int modulationSteps = 100, steps = 100;
	float sampleRate = 44100.f;
	float dither = 1e-9f;

	// Mode crossfade (5 ms): current/target mode + ramp position
	int modeCurrent = 0, modeTarget = 0;
	float modeXf = 1.f, modeXfStep = 1.f;

	Onbetap() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		configParam(CUTOFF_PARAM, std::log2(20.f), std::log2(20000.f), std::log2(1000.f),
		            "Cutoff", " Hz", 2.f);
		configParam(CUTOFF_CV_PARAM, -1.f, 1.f, 1.f, "Cutoff CV", "x");
		configParam(RES_PARAM, 0.f, 1.f, 0.65f, "Resonance", "%", 0.f, 100.f);
		configParam(RES_CV_PARAM, -1.f, 1.f, 1.f, "Resonance CV", "x");
		configParam(DRIVE_PARAM, 0.f, 1.f, 0.f, "Drive", "%", 0.f, 100.f);
		configParam(DRIVE_CV_PARAM, -1.f, 1.f, 1.f, "Drive CV", "x");
		configParam(AMP_DRIVE_PARAM, 0.f, 1.f, 0.6f, "Amp drive", "%", 0.f, 100.f);
		configParam(AMP_DRIVE_CV_PARAM, -1.f, 1.f, 1.f, "Amp drive CV", "x");
		configSwitch(MODE_PARAM, 0.f, 4.f, 0.f, "Mode",
		             {"Lowpass", "Bandpass", "Highpass", "Notch", "Peak"});

		configInput(AUDIO_L_INPUT, "Audio L");
		configInput(AUDIO_R_INPUT, "Audio R");
		configInput(CUTOFF_INPUT, "Cutoff CV");
		configInput(RES_INPUT, "Resonance CV");
		configInput(DRIVE_INPUT, "Drive CV");
		configInput(AMP_DRIVE_INPUT, "Amp drive CV");
		configParam(MODE_CV_PARAM, -1.f, 1.f, 1.f, "Mode CV", "x");
		configInput(MODE_INPUT, "Mode CV");

		configOutput(AUDIO_L_OUTPUT, "Audio L");
		configOutput(AUDIO_R_OUTPUT, "Audio R");

		configBypass(AUDIO_L_INPUT, AUDIO_L_OUTPUT);
		configBypass(AUDIO_R_INPUT, AUDIO_R_OUTPUT);

		// Rack sends a sample-rate change after construction; this covers
		// hosts that don't.
		configureRates(44100.f);
	}

	void configureRates(float fs) {
		sampleRate = fs;
		float alpha = robotboy::smootherAlpha(fs, 0.005f);
		for (auto& v : pool.voices)
			v.setRates(alpha, kDcBlockHz, fs);
		modulationSteps = (int)(fs * 0.0025f);
		steps = modulationSteps;   // modulate on the next process()
		modeXfStep = 1.f / (0.005f * fs);
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		configureRates(e.sampleRate);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		pool.resetAll();
		driftL.reset();
		driftR.reset();
		steps = modulationSteps;
	}

	void modulate() {
		if (voicingNew)
			modulateImpl<true>();
		else
			modulateImpl<false>();
	}

	template <bool New>
	void modulateImpl() {
		float fsOs = sampleRate * activeOversample;

		// Drift (Vintage only), per side. Both walkers advance every block
		// so toggling Character mid-patch stays deterministic.
		float dL = driftL.step(0.0025f, kVintageDriftScale);
		float dR = driftR.step(0.0025f, kVintageDriftScale);
		if (!vintageDrift)
			dL = dR = 0.f;

		float cutoffLog = params[CUTOFF_PARAM].getValue();
		float resKnob = params[RES_PARAM].getValue();
		float driveKnob = params[DRIVE_PARAM].getValue();
		float cutoffAtten = params[CUTOFF_CV_PARAM].getValue();
		float resAtten = params[RES_CV_PARAM].getValue();
		float driveAtten = params[DRIVE_CV_PARAM].getValue();
		bool cutoffCvConnected = inputs[CUTOFF_INPUT].isConnected();
		bool resCvConnected = inputs[RES_INPUT].isConnected();
		bool driveCvConnected = inputs[DRIVE_INPUT].isConnected();
		float ampKnob = params[AMP_DRIVE_PARAM].getValue();
		float ampAtten = params[AMP_DRIVE_CV_PARAM].getValue();
		bool ampCvConnected = inputs[AMP_DRIVE_INPUT].isConnected();

		// Mode target (snap knob plus CV at 1 V per mode, channel 0, clamped
		// to the ends); start a crossfade on change. With CV patched, the
		// mode only moves once the position is kModeHysteresis past the
		// halfway point, so a noisy CV doesn't chatter at a boundary.
		float modePos = params[MODE_PARAM].getValue();
		int m;
		if (inputs[MODE_INPUT].isConnected()) {
			modePos = clamp(modePos + params[MODE_CV_PARAM].getValue()
			                * inputs[MODE_INPUT].getVoltage(), 0.f, 4.f);
			m = (std::fabs(modePos - (float)modeTarget) > 0.5f + kModeHysteresis)
			    ? (int)std::round(modePos) : modeTarget;
		} else {
			m = (int)std::round(modePos);
		}
		if (m != modeTarget) {
			modeCurrent = modeTarget;
			modeTarget = m;
			modeXf = 0.f;
		}

		for (int c = 0; c < pool.activeVoices; c++) {
			onbetap::OnbetapVoice& v = pool.voices[c];
			v.sanitize();

			// The g target carries the L drift; R applies its own as a ratio
			// (rGRatio), so poly voices share one target.
			float voiceLog = cutoffLog;
			if (cutoffCvConnected)
				voiceLog += cutoffAtten * inputs[CUTOFF_INPUT].getPolyVoltage(c);
			float res = resKnob;
			if (resCvConnected)
				res += resAtten * inputs[RES_INPUT].getPolyVoltage(c) * 0.2f;
			res = clamp(res, 0.f, 1.f);

			// New: a resonance-dependent pitch offset on the label
			// (new_voicing.hpp).
			float fcLog = New ? onbetap::NewVoicing::newCutoffLog(voiceLog, res, fsOs) : voiceLog;
			float fc = std::exp2(fcLog + dL);
			v.gTarget = onbetap::OnbetapFilter::cutoffToG(fc, fsOs);

			// Classic: reverse-log damping map plus the onset trim; minimum
			// resonance is Q≈1. New: the fitted taper.
			float k = New ? onbetap::NewVoicing::newResK(res)
			              : -0.06f + 1.08f * std::pow(1.f - res, 2.3f) + kOnsetTrim;
			// Phase-lag correction, evaluated at the calibration reference
			// rate so it doesn't depend on oversampling or host rate.
			v.kTarget = k - kCLag * onbetap::cutoffLagCorr(fc);

			float drive = driveKnob;
			if (driveCvConnected)
				drive += driveAtten * inputs[DRIVE_INPUT].getPolyVoltage(c) * 0.2f;
			drive = clamp(drive, 0.f, 1.f);
			onbetap::DriveGains gains = New ? onbetap::NewVoicing::newDriveGains(drive)
			                                : onbetap::driveGains(drive);
			v.driveTarget = gains.driveScale;
			v.makeupTarget = gains.makeup;
			v.pushTarget = gains.vcaPush;

			// Amp drive: ±10 V CV × attenuverter spans the knob's range.
			float amp = ampKnob;
			if (ampCvConnected)
				amp += ampAtten * inputs[AMP_DRIVE_INPUT].getPolyVoltage(c) * 0.1f;
			float ampGain = onbetap::AmpDrive::gainFor(amp);   // clamps to [0, 1]
			v.l.amp.setGainTarget(ampGain);
			v.r.amp.setGainTarget(ampGain);

			// Character: integrator mismatch and a cutoff-scaled node offset.
			if (vintageDrift) {
				v.l.filter.setMismatch(onbetap::kMismatchL1, onbetap::kMismatchL2);
				v.r.filter.setMismatch(onbetap::kMismatchR1, onbetap::kMismatchR2);
				float offset = kVintageOffset * (voiceLog - std::log2(750.f)) * 0.25f;
				v.l.filter.setOffset(offset);
				v.r.filter.setOffset(-0.8f * offset);
				v.rGRatio = std::exp2(dR - dL);
			}
			else {
				v.l.filter.setMismatch(0.f, 0.f);
				v.r.filter.setMismatch(0.f, 0.f);
				v.l.filter.setOffset(0.f);
				v.r.filter.setOffset(0.f);
				v.rGRatio = 1.f;
			}
			float boost = clamp(onbetap::OnbetapFilter::kLeakCornerHz / fc,
			                    1.f, onbetap::OnbetapFilter::kLeakBoostMax);
			float leak = 2.f * float(M_PI) * onbetap::OnbetapFilter::kLeakPoleHz / fsOs * boost;
			v.l.filter.setLeak(leak);
			v.r.filter.setLeak(leak);
		}
	}

	void process(const ProcessArgs& args) override {
		if (oversample != activeOversample) {
			activeOversample = oversample;
			pool.resetAll();
			steps = modulationSteps;
		}

		int voices = std::max({1, inputs[AUDIO_L_INPUT].getChannels(),
		                       inputs[AUDIO_R_INPUT].getChannels()});
		pool.setVoices(voices);
		outputs[AUDIO_L_OUTPUT].setChannels(voices);
		outputs[AUDIO_R_OUTPUT].setChannels(voices);

		if (++steps >= modulationSteps) {
			steps = 0;
			modulate();
		}
		if (modeXf < 1.f)
			modeXf = std::min(1.f, modeXf + modeXfStep);
		dither = -dither;

		if (voicingNew)
			processVoices<true>(voices);
		else
			processVoices<false>(voices);
	}

	template <bool New>
	void processVoices(int voices) {
		bool rConnected = inputs[AUDIO_R_INPUT].isConnected();
		const onbetap::TapMix mix{modeCurrent, modeTarget, modeXf, vintageDrift};

		for (int c = 0; c < voices; c++) {
			onbetap::OnbetapVoice& v = pool.voices[c];
			float g = v.gSlew.process(v.gTarget);
			float kBase = v.kSlew.process(v.kTarget);
			float drive = v.driveSlew.process(v.driveTarget);
			float makeup = v.makeupSlew.process(v.makeupTarget);
			float push = v.pushSlew.process(v.pushTarget);
			float kEff = std::max(kBase, -0.31f);   // denominator guard floor

			float inL = inputs[AUDIO_L_INPUT].getPolyVoltage(c) + dither;
			float outL = onbetap::processSide<New>(v.l, activeOversample, inL, g, kEff, drive, makeup, push, mix);
			outputs[AUDIO_L_OUTPUT].setVoltage(outL, c);

			// An unpatched R input is normalled to L: mirror L instead of
			// running the core again (in Vintage a mono patch loses the L/R
			// decorrelation, which it doesn't need).
			float outR = outL;
			if (rConnected) {
				float inR = inputs[AUDIO_R_INPUT].getPolyVoltage(c) + dither;
				outR = onbetap::processSide<New>(v.r, activeOversample, inR, g * v.rGRatio, kEff, drive, makeup, push, mix);
			}
			outputs[AUDIO_R_OUTPUT].setVoltage(outR, c);
		}
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "vintageDrift", json_boolean(vintageDrift));
		json_object_set_new(rootJ, "oversample", json_integer(oversample));
		json_object_set_new(rootJ, "voicing", json_integer(onbetap::voicingToJson(voicingNew)));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		json_t* vintageJ = json_object_get(rootJ, "vintageDrift");
		vintageDrift = vintageJ ? json_boolean_value(vintageJ) : false;
		// Older patches may say 1x, which is no longer offered; they get 2x.
		json_t* oversampleJ = json_object_get(rootJ, "oversample");
		if (oversampleJ) {
			int os = (int)json_integer_value(oversampleJ);
			oversample = (os == 2 || os == 4) ? os : kDefaultOversample;
		}
		// No "voicing" key = a patch from before the voicings: classic.
		json_t* voicingJ = json_object_get(rootJ, "voicing");
		int voicing = voicingJ ? (int)json_integer_value(voicingJ) : 0;
		voicingNew = onbetap::voicingFromJson(voicingJ ? &voicing : nullptr);
		steps = modulationSteps;   // modulate on the next process()
	}
};

struct OnbetapWidget : ModuleWidget {
	OnbetapWidget(Onbetap* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Onbetap.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions mirror res/Onbetap.svg (panel-specs/onbetap.yaml): one
		// row per control, knob -> attenuverter -> CV jack.
		// Filter plate: Cutoff, Q.
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(21.00, 23.700)), module, Onbetap::CUTOFF_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(34.00, 23.700)), module, Onbetap::CUTOFF_CV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.00, 23.700)), module, Onbetap::CUTOFF_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(21.00, 36.200)), module, Onbetap::RES_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(34.00, 36.200)), module, Onbetap::RES_CV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.00, 36.200)), module, Onbetap::RES_INPUT));

		// Drive plate: Drive, Amp drive.
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(21.00, 56.050)), module, Onbetap::DRIVE_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(34.00, 56.050)), module, Onbetap::DRIVE_CV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.00, 56.050)), module, Onbetap::DRIVE_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(21.00, 68.550)), module, Onbetap::AMP_DRIVE_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(34.00, 68.550)), module, Onbetap::AMP_DRIVE_CV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.00, 68.550)), module, Onbetap::AMP_DRIVE_INPUT));

		// Mode hero (snapping, via configSwitch).
		addParam(createParamCentered<RoundBigBlackKnob>(mm2px(Vec(17.00, 93.400)), module, Onbetap::MODE_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(34.00, 95.000)), module, Onbetap::MODE_CV_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(44.00, 95.000)), module, Onbetap::MODE_INPUT));

		// Stereo audio I/O.
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(9.35, 114.017)), module, Onbetap::AUDIO_L_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(19.05, 114.017)), module, Onbetap::AUDIO_R_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(31.75, 114.017)), module, Onbetap::AUDIO_L_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(41.45, 114.017)), module, Onbetap::AUDIO_R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Onbetap* module = getModule<Onbetap>();
		if (!module)
			return;

		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Voicing",
			{"New", "Classic"},
			[=]() { return onbetap::voicingToMenuIndex(module->voicingNew); },
			[=](int i) {
				withMenuUndo(module, "set voicing", [=]() {
					module->voicingNew = onbetap::voicingFromMenuIndex(i);
					module->steps = module->modulationSteps;   // modulate on the next process()
				});
			}));
		menu->addChild(createIndexSubmenuItem("Character",
			{"Tamed (stable)", "Vintage (drift)"},
			[=]() { return module->vintageDrift ? 1 : 0; },
			[=](int i) {
				withMenuUndo(module, "change character", [=]() { module->vintageDrift = (i == 1); });
			}));
		menu->addChild(createIndexSubmenuItem("Oversampling",
			{"CPU efficient (2x)", "High quality (4x)"},
			[=]() { return module->oversample == 4 ? 1 : 0; },
			[=](int i) {
				withMenuUndo(module, "set oversampling", [=]() { module->oversample = (i == 1) ? 4 : 2; });
			}));
	}
};

Model* modelOnbetap = createModel<Onbetap, OnbetapWidget>("Onbetap");
