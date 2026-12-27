#pragma once
#include "plugin.hpp"
#include "BeadsExpander.hpp"
#include "shapes/ScaleQuantizer.hpp"
#include "shapes/StepSequence.hpp"
#include "shared/Published.hpp"

#include <atomic>

// Cuckoo: on either side of Mockingbird, or right of its last Chick, a button and trigger that give Mockingbird a
// new random value on every step, LENGTH left alone. RANGE sets how far the
// values spread inside Mockingbird's Range; BASE sets the lowest value (both
// with CV). "Limit to pitch range" (menu, on by default) keeps them to 0-6
// octaves from C1-C5, in semitones. NOTES picks how many of the scale's notes
// in there RANDOM uses, and BIAS makes low or high ones likelier (both with
// CV); the notes display shows them. SCALE and ROOT (with
// CV) set Mockingbird's output quantizer settings while Cuckoo is attached;
// they stay once it goes. Attaching fills a sequence of fewer than 16 steps
// with 0 V steps. Mockingbird does the work (Mockingbird.cpp): it looks for
// a new request every sample, reads the scale each control block, and tells
// Cuckoo its Range and when it made a sequence (Cuckoo.cpp has the widget).
//
// Beside a Particules (left or right, directly or past a Lucarne, unless a
// Mockingbird has it): SCALE
// and ROOT set Particules' Lock pitch (its own 8 modes over SCALE's travel),
// and RANDOM picks a chord of that mode for the grains to snap to (the
// menu picks which of button and trigger clear a chord instead, back to the
// whole mode), voiced
// over the window RANGE and BASE set inside the Pitch knob's +-24 semitones
// (Particules.cpp does the work).
struct Cuckoo : Module, BeadsExpander {
	// Released in 2.7.0: saved patches go by these numbers, so new ones go last
	enum ParamId {
		RANDOM_PARAM,
		RANGE_PARAM,
		BASE_PARAM,
		SCALE_PARAM,
		ROOT_PARAM,
		NOTES_PARAM,
		BIAS_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		RANDOM_INPUT,
		RANGE_INPUT,
		BASE_INPUT,
		SCALE_INPUT,
		ROOT_INPUT,
		NOTES_INPUT,
		BIAS_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		OUTPUTS_LEN
	};
	enum LightId {
		RANDOM_LIGHT,
		LIGHTS_LEN
	};

	// Particules' Lock pitch modes and the semitones its chord window spans
	static constexpr int kLockModes = 8;
	static constexpr float kChordLo = -24.f, kChordHi = 24.f;

	// Cuckoo to Mockingbird: one more on each press or trigger
	std::atomic<uint32_t> requests{0};
	// The presses and triggers alone, counted before requests, so Particules
	// can tell which one a request was for the menu's setting
	std::atomic<uint32_t> presses{0}, triggers{0};
	// Menu, shown beside a Particules: which RANDOM sources clear an active
	// chord instead of picking a new one. Saved as "clearChord".
	enum ClearChord { CLEAR_BUTTON, CLEAR_TRIGGER, CLEAR_BOTH, CLEAR_NEITHER };
	std::atomic<int> clearChord{CLEAR_BUTTON};
	// Menu: RANGE and BASE keep to a useful span of 1 V/octave pitch, for
	// Mockingbird (shapes::cuckooPitchWindow). Saved as "pitchLimits".
	std::atomic<bool> pitchLimits{true};
	// Mockingbird to Cuckoo, each control block while attached: its Range in volts
	std::atomic<int> heartbeat{0};
	// Particules to Cuckoo, the same way (Mockingbird wins if both)
	std::atomic<int> particulesBeat{0};
	std::atomic<float> hostLo{-10.f}, hostHi{10.f};
	// Mockingbird to Cuckoo: one more for each sequence it made
	std::atomic<uint32_t> made{0};
	// Cuckoo to Mockingbird and the readout: SCALE and ROOT with their CV
	// (a shapes::kScales index, 0 Off; a semitone above C)
	std::atomic<int> scale{0};
	std::atomic<int> root{0};
	// The same SCALE travel over Particules' Lock pitch modes (0 Off)
	std::atomic<int> lockMode{0};
	// Particules to the readout: its chord's pitch classes (bits 0-11, bit
	// 0 = C) and lowest one (bits 12-15); 0 = no chord
	std::atomic<uint32_t> chordShown{0};
	// Cuckoo to Mockingbird: RANGE and BASE plus CV / 10 (0-10 V the whole
	// travel), 0..1, written before each request
	std::atomic<float> rangePos{1.f / 6.f}, basePos{0.5f};
	// The same for NOTES, 0..1, and BIAS, -1..1 (its CV / 5: 10 V the whole travel)
	std::atomic<float> notesPos{1.f}, biasPos{0.f};
	// Menu: NOTES takes its notes from equal parts of the window. Saved as
	// "spreadNotes".
	std::atomic<bool> spreadNotes{true};
	// Mockingbird to Cuckoo: its Edit mode, and in Matching the set it holds
	std::atomic<int> hostMode{(int) shapes::EditMode::Chromatic};
	struct MatchingSet {
		int count = 0;
		float values[shapes::kMaxSet] = {};
	};
	Published<MatchingSet> hostSet;
	// Mockingbird to Cuckoo: what the last RANDOM's notes came from, so the
	// display shows the same ones. Saved as "notesSeed".
	std::atomic<uint32_t> notesSeed{0};

	dsp::BooleanTrigger button;
	dsp::SchmittTrigger trigger;
	// Seconds after the module starts during which RANDOM reads as held, so a
	// level already high as a patch loads doesn't replace its sequence (as
	// Mockingbird's settleTime)
	double settleTime = 0.25;
	dsp::PulseGenerator flash;
	uint32_t seenMade = 0;
	int seenBeat = 0, seenParticules = 0;
	int staleSamples = 4096, staleParticules = 4096;
	// Mockingbird attached, for Particules on the other thread
	std::atomic<bool> mockingbirdLinked{false};
	int lightCount = 0;
	int scaleCount = 0;

	// Attached while Mockingbird keeps refreshing the heartbeat
	bool attached() const {
		return staleSamples < 1024 || particules();
	}
	// Serving a Particules (and no Mockingbird)
	bool particules() const {
		return staleParticules < 1024 && staleSamples >= 1024;
	}

	// The values RANDOM picks from, in volts, with Mockingbird's Range lo..hi
	void window(double range, double base, double lo, double hi, double& wLo, double& wHi) const {
		if (pitchLimits.load(std::memory_order_relaxed))
			shapes::cuckooPitchWindow(range, base, lo, hi, wLo, wHi);
		else
			shapes::cuckooWindow(range, base, lo, hi, wLo, wHi);
	}

	// NOTES, BIAS and the scale, as RANDOM uses them
	shapes::PoolOptions poolOptions(double notes) const {
		shapes::PoolOptions o;
		o.notes = notes;
		o.bias = biasPos.load(std::memory_order_relaxed);
		o.spread = spreadNotes.load(std::memory_order_relaxed);
		o.scale = shapes::kScales[clamp(scale.load(std::memory_order_relaxed), 0, shapes::kNumScales - 1)].notes;
		o.root = root.load(std::memory_order_relaxed);
		return o;
	}

	// NOTES as a count of the notes there are
	struct NotesQuantity : ParamQuantity {
		// How many there are to pick from; 0 where a count means nothing
		int size() {
			Cuckoo* c = static_cast<Cuckoo*>(module);
			shapes::EditMode mode = (shapes::EditMode) c->hostMode.load(std::memory_order_relaxed);
			if (c->particules() || mode == shapes::EditMode::Matching)
				return 0;
			double lo, hi;
			c->window(c->params[RANGE_PARAM].getValue(), c->params[BASE_PARAM].getValue(),
				c->hostLo.load(std::memory_order_relaxed), c->hostHi.load(std::memory_order_relaxed), lo, hi);
			return shapes::poolSize(nullptr, 0, lo, hi, mode, c->poolOptions(1.0));
		}
		std::string getDisplayValueString() override {
			int n = module ? size() : 0;
			if (n == 0)
				return string::f("%.0f%%", getValue() * 100.f);
			int m = shapes::poolPicks(getValue(), n);
			return m == n ? "All" : string::f("%d of %d", m, n);
		}
		void setDisplayValueString(std::string s) override {
			int n = module ? size() : 0;
			if (string::lowercase(string::trim(s)) == "all") {
				setValue(1.f);
				return;
			}
			char* end = nullptr;
			double v = std::strtod(s.c_str(), &end);
			if (end == s.c_str())
				return;
			if (n == 0)
				setValue(clamp((float) (v / 100.0), 0.f, 1.f));
			else if (n > 1)
				setValue(clamp((float) ((v - 1.0) / (n - 1)), 0.f, 1.f));
		}
	};

	// RANGE and BASE in semitones and as a note with the pitch limits on.
	// Otherwise in volts (semitones for Particules) while attached, else as
	// percent of their travel. Typed values follow the same units
	struct WindowQuantity : ParamQuantity {
		Cuckoo* cuckoo() {
			return static_cast<Cuckoo*>(module);
		}
		// The host's window in its units: volts for Mockingbird, semitones
		// for Particules
		bool volts(double& lo, double& hi, double& range) {
			Cuckoo* c = cuckoo();
			if (!c || !c->attached())
				return false;
			lo = c->particules() ? kChordLo : c->hostLo.load(std::memory_order_relaxed);
			hi = c->particules() ? kChordHi : c->hostHi.load(std::memory_order_relaxed);
			range = c->params[RANGE_PARAM].getValue() * (hi - lo);
			return true;
		}
		bool pitch() {
			Cuckoo* c = cuckoo();
			return c && c->pitchLimits.load(std::memory_order_relaxed) && !c->particules();
		}
		// With the pitch limits, the window's bottom and top in semitones from C4
		void semitones(double range, double base, int& bottom, int& top) {
			double wLo, wHi;
			cuckoo()->window(range, base, cuckoo()->hostLo.load(std::memory_order_relaxed),
				cuckoo()->hostHi.load(std::memory_order_relaxed), wLo, wHi);
			bottom = (int) std::lround(wLo * 12.0);
			top = (int) std::lround(wHi * 12.0);
		}
		// "C#3" or "Db3" to semitones from C4
		static bool parseNote(const std::string& s, int& semitone) {
			static const int kLetters[7] = {9, 11, 0, 2, 4, 5, 7};   // A to G
			size_t i = s.find_first_not_of(' ');
			if (i == std::string::npos)
				return false;
			int letter = std::toupper((unsigned char) s[i++]) - 'A';
			if (letter < 0 || letter > 6)
				return false;
			int n = kLetters[letter];
			if (i < s.size() && (s[i] == '#' || s[i] == 'b'))
				n += s[i++] == '#' ? 1 : -1;
			char* end = nullptr;
			long octave = std::strtol(s.c_str() + i, &end, 10);
			if (end == s.c_str() + i || octave < -10 || octave > 20)
				return false;
			semitone = n + 12 * ((int) octave - 4);
			return true;
		}
		// The knobs reset to one octave from C3, or a quarter of the full range
		float getDefaultValue() override {
			return paramId == RANGE_PARAM && !pitch() ? 0.25f : ParamQuantity::getDefaultValue();
		}
		std::string getDisplayValueString() override {
			if (pitch()) {
				// RANGE reads what the knobs reach, so less where C8 stops it
				int bottom, top;
				semitones(cuckoo()->params[RANGE_PARAM].getValue(), cuckoo()->params[BASE_PARAM].getValue(), bottom, top);
				if (paramId == RANGE_PARAM)
					return string::f("%d semitone%s", top - bottom, top - bottom == 1 ? "" : "s");
				int octave = (bottom + 120) / 12 - 6;
				return std::string(shapes::kRootNames[(bottom + 120) % 12]) + std::to_string(octave);
			}
			double lo, hi, range;
			if (!volts(lo, hi, range))
				return string::f("%.0f%%", getValue() * 100.f);
			if (cuckoo()->particules()) {
				if (paramId == RANGE_PARAM)
					return string::f("%.0f st", range);
				return string::f("%+.0f st", lo + getValue() * (hi - lo - range));
			}
			if (paramId == RANGE_PARAM)
				return string::f("%.2f V", range);
			return string::f("%+.2f V", lo + getValue() * (hi - lo - range));
		}
		void setDisplayValueString(std::string s) override {
			if (pitch()) {
				// RANGE in semitones, BASE as a note, on the knob's travel
				int b0, b1, top, wanted;
				semitones(0.0, 0.0, b0, top);
				semitones(1.0, 1.0, b1, top);
				if (paramId == RANGE_PARAM) {
					char* numberEnd = nullptr;
					double v = std::strtod(s.c_str(), &numberEnd);
					if (numberEnd != s.c_str())
						setValue(clamp((float) (v / shapes::kCuckooPitchSpan), 0.f, 1.f));
				}
				else if (parseNote(s, wanted) && b1 > b0)
					setValue(clamp((float) (wanted - b0) / (b1 - b0), 0.f, 1.f));
				return;
			}
			double lo, hi, range;
			char* end = nullptr;
			double v = std::strtod(s.c_str(), &end);
			if (end == s.c_str())
				return;
			if (!volts(lo, hi, range)) {
				setValue(clamp((float) (v / 100.0), 0.f, 1.f));
				return;
			}
			double room = paramId == RANGE_PARAM ? hi - lo : hi - lo - range;
			double off = paramId == RANGE_PARAM ? v : v - lo;
			setValue(room > 0.0 ? clamp((float) (off / room), 0.f, 1.f) : 0.f);
		}
	};

	// SCALE's tooltip names Particules' mode while serving one
	struct ScaleQuantity : SwitchQuantity {
		std::string getDisplayValueString() override {
			Cuckoo* c = static_cast<Cuckoo*>(module);
			if (c && c->particules())
				return kLockNames[lockModeAt(getValue())];
			return SwitchQuantity::getDisplayValueString();
		}
	};
	static const char* const kLockNames[kLockModes];
	// A SCALE position (knob plus CV, in kScales steps) on Particules' modes
	static int lockModeAt(float s) {
		int m = (int) std::lround(s * (kLockModes - 1) / (shapes::kNumScales - 1));
		return clamp(m, 0, kLockModes - 1);
	}
	// The SCALE position that picks Lock pitch mode m
	static float lockModePosition(int m) {
		return (float) std::lround((float) m * (shapes::kNumScales - 1) / (kLockModes - 1));
	}

	Cuckoo() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configButton(RANDOM_PARAM, "Random sequence");
		configParam<WindowQuantity>(RANGE_PARAM, 0.f, 1.f, 1.f / 6.f, "Range");
		configParam<WindowQuantity>(BASE_PARAM, 0.f, 1.f, 0.5f, "Base");
		std::vector<std::string> scales;
		for (const shapes::QuantizeScale& sc : shapes::kScales)
			scales.push_back(sc.name);
		configSwitch<ScaleQuantity>(SCALE_PARAM, 0.f, shapes::kNumScales - 1, 0.f, "Scale", scales);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root", std::vector<std::string>(shapes::kRootNames, shapes::kRootNames + 12));
		configParam<NotesQuantity>(NOTES_PARAM, 0.f, 1.f, 1.f, "Notes");
		configParam(BIAS_PARAM, -1.f, 1.f, 0.f, "Bias", "%", 0.f, 100.f);
		configInput(RANDOM_INPUT, "Random sequence trigger");
		configInput(RANGE_INPUT, "Range CV");
		configInput(BASE_INPUT, "Base CV");
		configInput(SCALE_INPUT, "Scale CV");
		configInput(ROOT_INPUT, "Root CV");
		configInput(NOTES_INPUT, "Notes CV");
		configInput(BIAS_INPUT, "Bias CV");
		notesSeed = random::u32();
		updateScale();
	}

	// SCALE plus CV, 0-10 V across the whole list; ROOT plus CV at 1 V/octave,
	// wrapping round the octave
	void updateScale() {
		int n = shapes::kNumScales;
		float sf = params[SCALE_PARAM].getValue();
		if (inputs[SCALE_INPUT].isConnected())
			sf += clamp(inputs[SCALE_INPUT].getVoltage(), -10.f, 10.f) * (n - 1) / 10.f;
		int s = (int) std::lround(params[SCALE_PARAM].getValue());
		if (inputs[SCALE_INPUT].isConnected())
			s += (int) std::lround(inputs[SCALE_INPUT].getVoltage() * (n - 1) / 10.f);
		lockMode.store(lockModeAt(sf), std::memory_order_relaxed);
		int r = (int) std::lround(params[ROOT_PARAM].getValue());
		if (inputs[ROOT_INPUT].isConnected()) {
			float v = clamp(inputs[ROOT_INPUT].getVoltage(), -10.f, 10.f);
			r += (int) std::lround(v * 12.f);
		}
		scale.store(clamp(s, 0, n - 1), std::memory_order_relaxed);
		root.store(((r % 12) + 12) % 12, std::memory_order_relaxed);
	}

	// The settings stay through Initialize, like the other modules' menus
	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "clearChord", json_integer(clearChord.load()));
		json_object_set_new(rootJ, "pitchLimits", json_boolean(pitchLimits.load()));
		json_object_set_new(rootJ, "spreadNotes", json_boolean(spreadNotes.load()));
		json_object_set_new(rootJ, "notesSeed", json_integer(notesSeed.load()));
		return rootJ;
	}
	void dataFromJson(json_t* rootJ) override {
		json_t* j = json_object_get(rootJ, "clearChord");
		clearChord = j ? clamp((int) json_integer_value(j), 0, 3) : (int) CLEAR_BUTTON;
		j = json_object_get(rootJ, "pitchLimits");
		pitchLimits = !j || json_is_true(j);
		j = json_object_get(rootJ, "spreadNotes");
		spreadNotes = !j || json_is_true(j);
		j = json_object_get(rootJ, "notesSeed");
		if (j)
			notesSeed = (uint32_t) json_integer_value(j);
	}

	// A host taking this Cuckoo on: SCALE and ROOT turn to the host's own
	// settings (allowing for their CVs), so attaching changes nothing until
	// they're turned. s: a kScales index, or with lock a Lock pitch mode.
	// Called on the host's thread; the host then leaves the settings alone
	// for a couple of control blocks, while this Cuckoo catches up.
	void adopt(int s, int r, bool lock) {
		int n = shapes::kNumScales;
		float cv = inputs[SCALE_INPUT].isConnected()
			? clamp(inputs[SCALE_INPUT].getVoltage(), -10.f, 10.f) * (n - 1) / 10.f : 0.f;
		float target = lock ? lockModePosition(s) : (float) s;
		float knob = lock ? std::round(target - cv) : target - std::round(cv);
		params[SCALE_PARAM].setValue(clamp(knob, 0.f, (float) (n - 1)));
		int cvRoot = inputs[ROOT_INPUT].isConnected()
			? (int) std::lround(clamp(inputs[ROOT_INPUT].getVoltage(), -10.f, 10.f) * 12.f) : 0;
		params[ROOT_PARAM].setValue((float) ((((r - cvRoot) % 12) + 12) % 12));
		updateScale();
	}

	float position(int param, int input) {
		float v = params[param].getValue();
		if (inputs[input].isConnected())
			v += inputs[input].getVoltage() / 10.f;
		return clamp(v, 0.f, 1.f);
	}

	void process(const ProcessArgs& args) override {
		int beat = heartbeat.load(std::memory_order_relaxed);
		if (beat != seenBeat) {
			seenBeat = beat;
			staleSamples = 0;
		}
		else if (staleSamples < 4096)
			staleSamples++;
		beat = particulesBeat.load(std::memory_order_relaxed);
		if (beat != seenParticules) {
			seenParticules = beat;
			staleParticules = 0;
		}
		else if (staleParticules < 4096)
			staleParticules++;
		mockingbirdLinked.store(staleSamples < 1024, std::memory_order_relaxed);

		rangePos.store(position(RANGE_PARAM, RANGE_INPUT), std::memory_order_relaxed);
		basePos.store(position(BASE_PARAM, BASE_INPUT), std::memory_order_relaxed);
		// A hardware knob at its end or middle may read a hair off
		float notes = position(NOTES_PARAM, NOTES_INPUT);
		notes = notes > 0.995f ? 1.f : notes < 0.005f ? 0.f : notes;
		// Still knobs jitter too: don't let the count flicker between two
		if (std::fabs(notes - notesPos.load(std::memory_order_relaxed)) > 0.001f || notes == 0.f || notes == 1.f)
			notesPos.store(notes, std::memory_order_relaxed);
		float bias = params[BIAS_PARAM].getValue();
		if (inputs[BIAS_INPUT].isConnected())
			bias += inputs[BIAS_INPUT].getVoltage() / 5.f;
		biasPos.store(std::fabs(bias) < 0.02f ? 0.f : clamp(bias, -1.f, 1.f), std::memory_order_relaxed);
		bool settling = settleTime > 0.0;
		if (settling)
			settleTime -= args.sampleTime;
		bool pressed = button.process(settling || params[RANDOM_PARAM].getValue() > 0.5f);
		bool triggered = trigger.process(inputs[RANDOM_INPUT].getVoltage(), 0.1f, 1.f) && !settling;
		if (pressed)
			presses.fetch_add(1, std::memory_order_relaxed);
		if (triggered)
			triggers.fetch_add(1, std::memory_order_relaxed);
		if (pressed || triggered)
			requests.fetch_add(1, std::memory_order_release);

		uint32_t m = made.load(std::memory_order_relaxed);
		if (m != seenMade) {
			seenMade = m;
			flash.trigger(0.1f);
		}
		bool lit = flash.process(args.sampleTime);
		if (++lightCount >= 16) {
			lightCount = 0;
			lights[RANDOM_LIGHT].setBrightness(lit ? 1.f : 0.f);
		}
		// Mockingbird reads it each control block (32 samples)
		if (++scaleCount >= 32) {
			scaleCount = 0;
			updateScale();
		}
	}
};
