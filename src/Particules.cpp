#include "BeadsModule.hpp"
#include "host/pitch_lock.h"
#include "Cuckoo.hpp"
#include "loooop/Keyframes.hpp"
#include "shapes/StepSequence.hpp"

// Particules: the granular mode of Mutable Instruments Beads. The panel is
// Beads' own, with a CV input and trimpot for Feedback, Dry/wet and Reverb
// where Beads has one assignable CV.

// Seconds for the grain light to fade after a flash.
static constexpr float kGrainLightDecay = 0.08f;
// Beads' Seed button (ui.cc): holding it this long locks it again.
static constexpr float kSeedLongPress = 4.f;
// Period of the locked Seed light's slow pulse (ui.cc: a 2048 ms triangle).
static constexpr float kSeedPulsePeriod = 2.048f;

struct Particules : BeadsModule, loooop::KeyframeHost {
	enum ParamId {
		FREEZE_PARAM,
		QUALITY_PARAM,
		TIME_PARAM,
		DENSITY_PARAM,
		PITCH_PARAM,
		SIZE_PARAM,
		SHAPE_PARAM,
		FEEDBACK_PARAM,
		REVERB_PARAM,
		DRY_WET_PARAM,
		TIME_AR_PARAM,
		PITCH_AR_PARAM,
		SIZE_AR_PARAM,
		SHAPE_AR_PARAM,
		FEEDBACK_CV_PARAM,
		REVERB_CV_PARAM,
		DRY_WET_CV_PARAM,
		SEED_PARAM,   // added later; appended so older patches still load
		PARAMS_LEN
	};
	enum InputId {
		IN_L_INPUT,
		IN_R_INPUT,
		FREEZE_INPUT,
		SEED_INPUT,
		TIME_INPUT,
		DENSITY_INPUT,
		PITCH_INPUT,
		SIZE_INPUT,
		SHAPE_INPUT,
		FEEDBACK_INPUT,
		REVERB_INPUT,
		DRY_WET_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		OUT_L_OUTPUT,
		OUT_R_OUTPUT,
		GATE_OUTPUT,   // added later; appended so older patches still load
		OUTPUTS_LEN
	};
	enum LightId {
		QUALITY_R_LIGHT,
		QUALITY_G_LIGHT,
		QUALITY_B_LIGHT,
		FREEZE_LIGHT,
		GRAIN_LIGHT,
		SEED_LIGHT,
		LIGHTS_LEN
	};

	// Beads' Seed button. Locked (the default) is Beads' normal state:
	// Density alone makes grains, and a patched Seed input is a clock to
	// divide or a trigger to gate by probability. A press unlocks it and
	// makes grains while held (with Seed patched, while either is high); a
	// 4-second hold locks it again. Saved as "seedState": 0 = locked, 1 =
	// unlocked.
	bool seedLocked = true;
	bool seedHeld = false;   // pressed, and not yet held long enough to lock
	float seedHoldTime = 0.f;
	float seedPulsePhase = 0.f;
	dsp::BooleanTrigger seedButton;

	// Lock pitch: a robotboy_beads::PitchLockMode (0 = off, 1-2 = octaves
	// (+ fifths), 3-7 = scales); the root applies to the scale modes only. The
	// menu sets scaleChanged; the next engine block applies the change.
	int pitchScale = 0;
	int pitchRoot = 0;
	std::atomic<bool> scaleChanged{true};
	robotboy_beads::ScalePitchLock pitchLock;

	// The expanders around it (BeadsExpander.hpp), read every 32 samples
	BeadsRow row;

	// The nearest Frames that has chosen this module. It saves these knobs as
	// keyframes and recalls them, as a looper's (LooperModule.hpp).
	static constexpr int kLinkInterval = 32;   // samples between looks at the row
	static constexpr int kKeyframeParams[loooop::GK_KNOBS] = {
		TIME_PARAM, DENSITY_PARAM, PITCH_PARAM, SIZE_PARAM, SHAPE_PARAM, FEEDBACK_PARAM, REVERB_PARAM, DRY_WET_PARAM,
		TIME_AR_PARAM, PITCH_AR_PARAM, SIZE_AR_PARAM, SHAPE_AR_PARAM, FEEDBACK_CV_PARAM, REVERB_CV_PARAM, DRY_WET_CV_PARAM,
	};
	loooop::KeyframeLink* keyframes = nullptr;
	uint32_t recallsSeen = 0;
	loooop::KeyframeGlide keyframeGlide;

	// The nearest Cuckoo (the left one of two; not one a Mockingbird has). While attached its SCALE and ROOT set Lock pitch, which keeps
	// them once it goes, and its RANDOM picks a chord of the Lock pitch mode
	// (chordSeed), voiced over its RANGE/BASE window; the chord applies only
	// while a Cuckoo is attached. Saved as "cuckooChord".
	Cuckoo* cuckoo = nullptr;
	uint32_t cuckooSeen = 0, cuckooPresses = 0, cuckooTriggers = 0;
	std::atomic<bool> cuckooLinked{false};   // for the menu
	int cuckooAdopting = 0;   // link calls left before reading a new Cuckoo's SCALE/ROOT
	dsp::ClockDivider linkDivider;
	bool hasChord = false;
	uint32_t chordSeed = 0;
	int chordLo = -6, chordHi = 6;   // semitones, from RANGE and BASE
	// What the pitch lock was last set to, to rebuild it on a change
	struct LockKey {
		int scale = -1, root = -1;
		bool chord = false;
		uint32_t seed = 0;
		int lo = 0, hi = 0;
		bool operator==(const LockKey& o) const {
			return scale == o.scale && root == o.root && chord == o.chord && seed == o.seed && lo == o.lo && hi == o.hi;
		}
	};
	LockKey lockKey;
	uint32_t chordShown = 0;   // for Cuckoo's readout (Cuckoo::chordShown)

	// Beads' pot and CV conditioning (cv_reader.cc), once per engine block.
	robotboy_beads::RandomizedChannel time, size, shape, pitch;
	robotboy_beads::PotChannel densityPot;
	robotboy_beads::CvChannel densityCv, feedbackCv, dryWetCv, reverbCv;

	dsp::BooleanTrigger grainTrigger;
	float grainLight = 0.f;

	Particules() : BeadsModule(beads::Processor::MODE_GRANULAR) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		// configSwitch doesn't disable randomization (only configButton
		// does), so without this Ctrl+R could latch Freeze.
		LitSwitchQuantity* freezeQ = configSwitch<LitSwitchQuantity>(FREEZE_PARAM, 0.f, 1.f, 0.f, "Freeze", {"Off", "On"});
		freezeQ->randomizeEnabled = false;
		// The light, so the FREEZE gate counts too
		freezeQ->text = [this]() { return std::string("Freeze: ") + litOnOff(this, FREEZE_LIGHT); };
		configQuality();
		configButton<LitButtonQuantity<>>(SEED_PARAM, "Seed (hold 4 s to lock)")->text = [this]() {
			return std::string("Seed: ") + (seedLocked ? "Locked" : "Unlocked");
		};
		configParam(DENSITY_PARAM, 0.f, 1.f, 0.5f, "Density");
		configParam(TIME_PARAM, 0.f, 1.f, 0.5f, "Time");
		configParam<PitchParamQuantity>(PITCH_PARAM, 0.f, 1.f, 0.5f, "Pitch");
		configParam(SIZE_PARAM, -1.f, 1.f, 0.f, "Size");
		configParam(SHAPE_PARAM, 0.f, 1.f, 0.5f, "Shape");
		configParam(FEEDBACK_PARAM, 0.f, 1.f, 0.f, "Feedback");
		configParam(DRY_WET_PARAM, 0.f, 1.f, 0.5f, "Dry/wet");
		configParam(REVERB_PARAM, 0.f, 1.f, 0.f, "Reverb");
		configParam(TIME_AR_PARAM, -1.f, 1.f, 0.f, "Time attenurandomizer");
		configParam(SIZE_AR_PARAM, -1.f, 1.f, 0.f, "Size attenurandomizer");
		configParam(SHAPE_AR_PARAM, -1.f, 1.f, 0.f, "Shape attenurandomizer");
		configParam(PITCH_AR_PARAM, -1.f, 1.f, 0.f, "Pitch attenurandomizer");
		configParam(FEEDBACK_CV_PARAM, -1.f, 1.f, 0.f, "Feedback CV amount");
		configParam(DRY_WET_CV_PARAM, -1.f, 1.f, 0.f, "Dry/wet CV amount");
		configParam(REVERB_CV_PARAM, -1.f, 1.f, 0.f, "Reverb CV amount");

		configInput(IN_L_INPUT, "Audio L");
		configInput(IN_R_INPUT, "Audio R");
		configInput(FREEZE_INPUT, "Freeze gate");
		configInput(SEED_INPUT, "Seed/clock");
		configInput(TIME_INPUT, "Time CV");
		configInput(DENSITY_INPUT, "Density CV");
		configInput(PITCH_INPUT, "1V/octave pitch");
		configInput(SIZE_INPUT, "Size CV");
		configInput(SHAPE_INPUT, "Shape CV");
		configInput(FEEDBACK_INPUT, "Feedback CV");
		configInput(REVERB_INPUT, "Reverb CV");
		configInput(DRY_WET_INPUT, "Dry/wet CV");
		configOutput(OUT_L_OUTPUT, "Audio L");
		configOutput(OUT_R_OUTPUT, "Audio R");
		configOutput(GATE_OUTPUT, "Grain gate");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
		// The Freeze, Quality and Seed lights sit in their buttons, which
		// have their own tooltips.
		configLight(GRAIN_LIGHT, "Grain");

		time.Init(robotboy_beads::RandomizedChannel::kTime);
		size.Init(robotboy_beads::RandomizedChannel::kSizeShape);
		shape.Init(robotboy_beads::RandomizedChannel::kSizeShape);
		pitch.Init(robotboy_beads::RandomizedChannel::kPitch);
		densityPot.Init(robotboy_beads::PotLaw::kNormal, robotboy_beads::kPotLp, 0.f);
		robotboy_beads::InitDensityCv(&densityCv);
		robotboy_beads::InitMixCv(&feedbackCv);
		robotboy_beads::InitMixCv(&dryWetCv);
		robotboy_beads::InitMixCv(&reverbCv);
		linkDivider.setDivision(kLinkInterval);
	}

	loooop::Keyframe readKnobs() {
		loooop::Keyframe f;
		f.heads = loooop::kFromParticules;
		for (int k = 0; k < loooop::GK_KNOBS; k++)
			f.values[k] = params[kKeyframeParams[k]].getValue();
		return f;
	}

	void publishKnobs() {
		loooop::KeyframeLink::write(keyframes->now, keyframes->nowHeads, readKnobs());
		keyframes->gliding.store(keyframeGlide.active(), std::memory_order_relaxed);
	}

	// Every 32 samples: find the Cuckoo and the Frames, and move a glide on.
	void linkExpanders(const ProcessArgs& args) {
		Cuckoo* foundCuckoo = nullptr;
		loooop::KeyframeLink* foundKeyframes = nullptr;
		row.readNearest(this, [&](BeadsExpander* e) {
			Cuckoo* c = foundCuckoo ? nullptr : dynamic_cast<Cuckoo*>(e);
			// One between two Particules works for the one on its left
			if (c && !c->mockingbirdLinked.load(std::memory_order_relaxed) && findBeadsHost<Particules>(c) == this)
				foundCuckoo = c;
			loooop::KeyframeLink* k = foundKeyframes ? nullptr : dynamic_cast<loooop::KeyframeLink*>(e);
			if (k && k->grainHost.load(std::memory_order_relaxed) == this)
				foundKeyframes = k;
		});
		linkCuckoo(foundCuckoo);
		// What it recalled before now doesn't matter
		if (foundKeyframes && foundKeyframes != keyframes)
			recallsSeen = foundKeyframes->recalls.load(std::memory_order_relaxed);
		keyframes = foundKeyframes;
		if (keyframeGlide.active())
			keyframeGlide.step(readKnobs(), kLinkInterval * args.sampleTime, [this](int h, int k, float v) {
				params[kKeyframeParams[loooop::Keyframe::index(h, k)]].setValue(v);
			});
		if (keyframes)
			publishKnobs();
	}

	// Moves the knobs to a keyframe, or sets off a glide to it. One that came
	// from a looper does nothing.
	void recallKeyframe() {
		recallsSeen = keyframes->recalls.load(std::memory_order_acquire);
		const loooop::Keyframe f = loooop::KeyframeLink::read(keyframes->target, keyframes->targetHeads);
		if (!f.fromParticules())
			return;
		const int mask = keyframes->recallGrainKnobs.load(std::memory_order_relaxed);
		const float seconds = keyframes->glideSeconds.load(std::memory_order_relaxed);
		if (seconds > 0.f)
			keyframeGlide.begin(readKnobs(), f, mask, seconds);
		else {
			keyframeGlide.stop();
			for (int k = 0; k < loooop::GK_KNOBS; k++)
				if (loooop::recalls(mask, k))
					params[kKeyframeParams[k]].setValue(f.values[k]);
		}
		publishKnobs();
	}

	// With the Cuckoo linkExpanders found, or null: keep its heartbeat going, and take
	// its SCALE, ROOT and window. A newly found Cuckoo first turns SCALE and
	// ROOT to match Lock pitch, and its earlier presses don't count.
	void linkCuckoo(Cuckoo* c) {
		if (c != cuckoo) {
			cuckoo = c;
			if (c) {
				cuckooSeen = c->requests.load(std::memory_order_relaxed);
				cuckooPresses = c->presses.load(std::memory_order_relaxed);
				cuckooTriggers = c->triggers.load(std::memory_order_relaxed);
				// It takes on our Lock pitch rather than overwriting it
				c->adopt(pitchScale, pitchRoot, true);
				cuckooAdopting = 2;
			}
		}
		cuckooLinked.store(c != nullptr, std::memory_order_relaxed);
		if (!c)
			return;
		c->particulesBeat.fetch_add(1, std::memory_order_relaxed);
		c->chordShown.store(chordShown, std::memory_order_relaxed);
		int mode = c->lockMode.load(std::memory_order_relaxed);
		int root = c->root.load(std::memory_order_relaxed);
		if (cuckooAdopting > 0)
			cuckooAdopting--;
		else if (mode != pitchScale || root != pitchRoot) {
			pitchScale = mode;
			pitchRoot = root;
			scaleChanged = true;
		}
		double lo, hi;
		shapes::cuckooWindow(c->rangePos.load(std::memory_order_relaxed), c->basePos.load(std::memory_order_relaxed),
			Cuckoo::kChordLo, Cuckoo::kChordHi, lo, hi);
		chordLo = (int) std::lround(lo);
		chordHi = (int) std::lround(hi);
	}

	// Each sample: a RANDOM press or trigger since the last look gives a new
	// chord, or clears the chord if there is one and Cuckoo's "Second Random
	// clears chord" names that source (nothing while Lock pitch is Off). Only while that Cuckoo is still
	// in the row: a removed one has already left the expander slots.
	void takeCuckoo() {
		if (!cuckoo || !row.intact(this))
			return;
		uint32_t r = cuckoo->requests.load(std::memory_order_acquire);
		if (r == cuckooSeen)
			return;
		cuckooSeen = r;
		// Presses and triggers are counted first, so they're seen with the request
		uint32_t p = cuckoo->presses.load(std::memory_order_relaxed);
		uint32_t t = cuckoo->triggers.load(std::memory_order_relaxed);
		bool pressed = p != cuckooPresses, triggered = t != cuckooTriggers;
		cuckooPresses = p;
		cuckooTriggers = t;
		if (pitchScale == robotboy_beads::kPitchOff)
			return;
		int clear = cuckoo->clearChord.load(std::memory_order_relaxed);
		bool clears = (pressed && (clear == Cuckoo::CLEAR_BUTTON || clear == Cuckoo::CLEAR_BOTH))
			|| (triggered && (clear == Cuckoo::CLEAR_TRIGGER || clear == Cuckoo::CLEAR_BOTH));
		if (clears && hasChord)
			hasChord = false;
		else {
			chordSeed = random::u32();
			hasChord = true;
		}
		cuckoo->made.fetch_add(1, std::memory_order_relaxed);
	}

	// What the Beads firmware reads from its pots and jacks each block
	// (beads.cc), from this panel.
	void ReadControls(robotboy_beads::BlockControls* c) override {
		readSharedControls(c);
		LockKey key;
		key.scale = pitchScale;
		key.root = pitchRoot;
		key.chord = hasChord && cuckoo;
		if (key.chord) {
			key.seed = chordSeed;
			key.lo = chordLo;
			key.hi = chordHi;
		}
		if (scaleChanged.exchange(false) || !(key == lockKey)) {
			lockKey = key;
			pitchLock.Set(pitchScale, pitchRoot);
			if (key.chord)
				pitchLock.SetChord(chordSeed, chordLo, chordHi);
			int lowest = 0;
			uint16_t mask = pitchLock.ChordClasses(&lowest);
			chordShown = mask ? mask | ((uint32_t)lowest << 12) : 0;
		}

		auto knob = [&](int id) { return params[id].getValue(); };
		// The attenurandomizers (and Size) run -1..1; Beads' pots run 0..1.
		auto bipolar = [&](int id) { return (params[id].getValue() + 1.f) * 0.5f; };
		auto patched = [&](int id) { return inputs[id].isConnected(); };
		auto cv = [&](int id) { return inputs[id].getVoltage() * 0.2f; };

		c->parameters.time = time.Process(knob(TIME_PARAM), bipolar(TIME_AR_PARAM), patched(TIME_INPUT), cv(TIME_INPUT));
		c->parameters.size = size.Process(bipolar(SIZE_PARAM), bipolar(SIZE_AR_PARAM), patched(SIZE_INPUT), cv(SIZE_INPUT));
		c->parameters.shape = shape.Process(knob(SHAPE_PARAM), bipolar(SHAPE_AR_PARAM), patched(SHAPE_INPUT), cv(SHAPE_INPUT));
		c->parameters.pitch = pitch.Process(knob(PITCH_PARAM), bipolar(PITCH_AR_PARAM), patched(PITCH_INPUT),
			inputs[PITCH_INPUT].getVoltage() * 12.f);
		c->parameters.monophonic_mode = false;
		c->parameters.pitch_lock = pitchLock.hook();

		c->density.base = densityPot.Process(knob(DENSITY_PARAM));
		// beads.cc zeroes an unpatched Density CV, to ignore ADC noise.
		c->density.cv = patched(DENSITY_INPUT) ? densityCv.Process(cv(DENSITY_INPUT)) : 0.f;

		c->mix.feedback = robotboy_beads::MixParameter(knob(FEEDBACK_PARAM),
			feedbackCv.Process(cv(FEEDBACK_INPUT)), knob(FEEDBACK_CV_PARAM));
		c->mix.dry_wet = robotboy_beads::MixParameter(knob(DRY_WET_PARAM),
			dryWetCv.Process(cv(DRY_WET_INPUT)), knob(DRY_WET_CV_PARAM));
		c->mix.reverb_amount = robotboy_beads::MixParameter(knob(REVERB_PARAM),
			reverbCv.Process(cv(REVERB_INPUT)), knob(REVERB_CV_PARAM));
		c->mix.output_gate = false;

		c->seed_patched = patched(SEED_INPUT);
		c->seed_button = seedLocked ? beads::SEED_BUTTON_STATE_LOCKED
			: seedHeld ? beads::SEED_BUTTON_STATE_ON
			: beads::SEED_BUTTON_STATE_OFF;
	}

	void process(const ProcessArgs& args) override {
		const Gates gates = processGates();
		if (linkDivider.process())
			linkExpanders(args);
		takeCuckoo();
		// The row first: a removed Frames has already left it
		if (keyframes && row.intact(this) && keyframes->recalls.load(std::memory_order_relaxed) != recallsSeen)
			recallKeyframe();

		// Seed button (ui.cc): a press unlocks it and holds; a 4 s hold
		// locks it again (and ends the hold, though the button is still down).
		const bool seedPressed = params[SEED_PARAM].getValue() > 0.5f;
		if (seedButton.process(seedPressed)) {
			seedLocked = false;
			seedHeld = true;
			seedHoldTime = 0.f;
		}
		if (seedPressed && seedHeld) {
			seedHoldTime += args.sampleTime;
			if (seedHoldTime >= kSeedLongPress) {
				seedLocked = true;
				seedHeld = false;
			}
		}
		if (!seedPressed)
			seedHeld = false;

		const robotboy_beads::HostFrameOut out = processEngine(args, gates);

		// Grain light: a flash per grain, brighter the more grains sound.
		if (grainTrigger.process(out.gate))
			grainLight = std::min(1.f, 0.4f + 0.1f * host.active_grains());
		grainLight = std::max(0.f, grainLight - args.sampleTime / kGrainLightDecay);

		if (lightDivider.process()) {
			const float lightTime = args.sampleTime * lightDivider.getDivision();
			updateSharedLights(gates.frozen);
			lights[GRAIN_LIGHT].setBrightness(grainLight);
			// Seed light (ui.cc): a slow pulse while locked; while unlocked,
			// lit while the button or the Seed input is high.
			seedPulsePhase += lightTime / kSeedPulsePeriod;
			seedPulsePhase -= std::floor(seedPulsePhase);
			const float triangle = 1.f - std::fabs(2.f * seedPulsePhase - 1.f);
			lights[SEED_LIGHT].setBrightness(seedLocked ? 0.25f + 0.75f * triangle
				: (seedHeld || gates.seed) ? 1.f : 0.f);
		}
	}

	void onReset(const ResetEvent& e) override {
		BeadsModule::onReset(e);
		keyframeGlide.stop();
		seedLocked = true;
		seedHeld = false;
		pitchScale = 0;
		pitchRoot = 0;
		scaleChanged = true;
		hasChord = false;
	}

	json_t* dataToJson() override {
		json_t* rootJ = BeadsModule::dataToJson();
		json_object_set_new(rootJ, "seedState", json_integer(seedLocked ? 0 : 1));
		json_object_set_new(rootJ, "pitchScale", json_integer(pitchScale));
		json_object_set_new(rootJ, "pitchRoot", json_integer(pitchRoot));
		if (hasChord)
			json_object_set_new(rootJ, "cuckooChord", json_integer(chordSeed));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		BeadsModule::dataFromJson(rootJ);
		// Before 2.2 "seedState" was the Seed CV mode: Triggers (0) loads
		// locked and Gates (1) unlocked, the closest Beads behavior.
		json_t* j = json_object_get(rootJ, "seedState");
		seedLocked = j ? json_integer_value(j) == 0 : true;
		pitchScale = 0;
		if ((j = json_object_get(rootJ, "pitchScale")))
			pitchScale = clamp((int)json_integer_value(j), 0, 7);
		else if ((j = json_object_get(rootJ, "pitchLock")))   // before the scale modes
			pitchScale = clamp((int)json_integer_value(j), 0, 2);
		j = json_object_get(rootJ, "pitchRoot");
		pitchRoot = j ? clamp((int)json_integer_value(j), 0, 11) : 0;
		j = json_object_get(rootJ, "cuckooChord");
		hasChord = j != nullptr;
		chordSeed = j ? (uint32_t)json_integer_value(j) : 0;
		scaleChanged = true;
		// "grainTriggerOut" (an old Out R option) is ignored: the grain gate
		// has its own output now.
	}
};

static_assert(Particules::FREEZE_PARAM == BeadsModule::FREEZE_PARAM && Particules::QUALITY_PARAM == BeadsModule::QUALITY_PARAM);
static_assert(Particules::IN_L_INPUT == BeadsModule::IN_L_INPUT && Particules::IN_R_INPUT == BeadsModule::IN_R_INPUT
	&& Particules::FREEZE_INPUT == BeadsModule::FREEZE_INPUT && Particules::SEED_INPUT == BeadsModule::SEED_INPUT);
static_assert(Particules::OUT_L_OUTPUT == BeadsModule::OUT_L_OUTPUT && Particules::OUT_R_OUTPUT == BeadsModule::OUT_R_OUTPUT
	&& Particules::GATE_OUTPUT == BeadsModule::GATE_OUTPUT);
static_assert(Particules::QUALITY_R_LIGHT == BeadsModule::QUALITY_R_LIGHT && Particules::FREEZE_LIGHT == BeadsModule::FREEZE_LIGHT);

struct ParticulesWidget : ModuleWidget {
	ParticulesWidget(Particules* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Particules.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Top row: Freeze jack and button, Quality, Seed button and jack.
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(11.9, 15.875)), module, Particules::FREEZE_INPUT));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(mm2px(Vec(20.4, 15.875)), module, Particules::FREEZE_PARAM, Particules::FREEZE_LIGHT));
		addParam(createQualityParamCentered(mm2px(Vec(38.1, 15.875)), module));
		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<WhiteLight>>>(mm2px(Vec(55.8, 15.875)), module, Particules::SEED_PARAM, Particules::SEED_LIGHT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(64.3, 15.875)), module, Particules::SEED_INPUT));

		// Time, Density, Pitch, Size: knob, CV jack, attenurandomizer (the
		// grain light sits in Density's trimpot slot).
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(12.6, 42.088)), module, Particules::TIME_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(29.6, 42.088)), module, Particules::DENSITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(46.6, 42.088)), module, Particules::PITCH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(63.6, 42.088)), module, Particules::SIZE_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(12.6, 53.746)), module, Particules::TIME_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(29.6, 53.746)), module, Particules::DENSITY_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(46.6, 53.746)), module, Particules::PITCH_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(63.6, 53.746)), module, Particules::SIZE_INPUT));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(12.6, 62.746)), module, Particules::TIME_AR_PARAM));
		addChild(createLightCentered<MediumLight<WhiteLight>>(mm2px(Vec(29.6, 62.746)), module, Particules::GRAIN_LIGHT));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(46.6, 62.746)), module, Particules::PITCH_AR_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(63.6, 62.746)), module, Particules::SIZE_AR_PARAM));

		// Shape, Feedback, Reverb, Dry/wet: knob, CV jack, trimpot.
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(12.6, 82.096)), module, Particules::SHAPE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(29.6, 82.096)), module, Particules::FEEDBACK_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(46.6, 82.096)), module, Particules::REVERB_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(63.6, 82.096)), module, Particules::DRY_WET_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(12.6, 92.696)), module, Particules::SHAPE_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(29.6, 92.696)), module, Particules::FEEDBACK_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(46.6, 92.696)), module, Particules::REVERB_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(63.6, 92.696)), module, Particules::DRY_WET_INPUT));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(12.6, 101.696)), module, Particules::SHAPE_AR_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(29.6, 101.696)), module, Particules::FEEDBACK_CV_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(46.6, 101.696)), module, Particules::REVERB_CV_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(63.6, 101.696)), module, Particules::DRY_WET_CV_PARAM));

		// Audio I/O and the grain gate.
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(15.25, 114.3)), module, Particules::IN_L_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(24.95, 114.3)), module, Particules::IN_R_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(38.1, 114.3)), module, Particules::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(51.25, 114.3)), module, Particules::OUT_L_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(60.95, 114.3)), module, Particules::OUT_R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Particules* module = getModule<Particules>();
		if (!module)
			return;

		menu->addChild(new MenuSeparator);
		appendBeadsMenu(menu, module);

		// An attached Cuckoo sets these, and they stay when it goes
		if (module->cuckooLinked.load(std::memory_order_relaxed)) {
			int m = clamp(module->pitchScale, 0, Cuckoo::kLockModes - 1);
			std::string text = Cuckoo::kLockNames[m];
			if (m >= robotboy_beads::kPitchChromatic)
				text += std::string(" on ") + shapes::kRootNames[clamp(module->pitchRoot, 0, 11)];
			menu->addChild(createMenuLabel("Lock pitch: " + text + ", set by Cuckoo"));
			menu->addChild(createClearBufferItem(module));
			return;
		}

		menu->addChild(createIndexSubmenuItem("Lock pitch",
			{"Off", "Octaves", "Octaves + 5ths", "Chromatic", "Major", "Minor", "Major pentatonic", "Minor pentatonic"},
			[=]() { return module->pitchScale; },
			[=](int i) {
				withMenuUndo(module, "change pitch lock", [=]() {
					module->pitchScale = i;
					module->scaleChanged = true;
				});
			}));
		// Greyed out unless a scale mode was selected when the menu opened.
		MenuItem* rootItem = createIndexSubmenuItem("Root",
			{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"},
			[=]() { return module->pitchRoot; },
			[=](int i) {
				withMenuUndo(module, "change scale root", [=]() {
					module->pitchRoot = i;
					module->scaleChanged = true;
				});
			});
		rootItem->disabled = module->pitchScale < robotboy_beads::kPitchChromatic;
		menu->addChild(rootItem);

		menu->addChild(createClearBufferItem(module));
	}
};

Model* modelParticules = createModel<Particules, ParticulesWidget>("Particules");
