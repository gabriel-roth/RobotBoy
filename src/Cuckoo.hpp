#pragma once
#include "plugin.hpp"
#include "shapes/ScaleQuantizer.hpp"

#include <atomic>

// Cuckoo: on Mockingbird's left, a button and trigger that give Mockingbird a
// new random value on every step, LENGTH left alone. RANGE sets how far the
// values spread inside Mockingbird's Range; BASE sets the lowest value (both
// with CV). SCALE and ROOT (with
// CV) set Mockingbird's output quantizer settings while Cuckoo is attached;
// they stay once it goes. Attaching fills a sequence of fewer than 16 steps
// with 0 V steps. Mockingbird does the work (Mockingbird.cpp): it looks for
// a new request every sample, reads the scale each control block, and tells
// Cuckoo its Range and when it made a sequence (Cuckoo.cpp has the widget).
struct Cuckoo : Module {
	// In panel order (unreleased: no saved patches to keep)
	enum ParamId {
		RANDOM_PARAM,
		RANGE_PARAM,
		BASE_PARAM,
		SCALE_PARAM,
		ROOT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		RANDOM_INPUT,
		RANGE_INPUT,
		BASE_INPUT,
		SCALE_INPUT,
		ROOT_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		OUTPUTS_LEN
	};
	enum LightId {
		RANDOM_LIGHT,
		LIGHTS_LEN
	};

	// Cuckoo to Mockingbird: one more on each press or trigger
	std::atomic<uint32_t> requests{0};
	// Mockingbird to Cuckoo, each control block while attached: its Range in volts
	std::atomic<int> heartbeat{0};
	std::atomic<float> hostLo{-10.f}, hostHi{10.f};
	// Mockingbird to Cuckoo: one more for each sequence it made
	std::atomic<uint32_t> made{0};
	// Cuckoo to Mockingbird and the readout: SCALE and ROOT with their CV
	// (a shapes::kScales index, 0 Off; a semitone above C)
	std::atomic<int> scale{0};
	std::atomic<int> root{0};
	// Cuckoo to Mockingbird: RANGE and BASE plus CV / 10 (0-10 V the whole
	// travel), 0..1, written before each request
	std::atomic<float> rangePos{0.25f}, basePos{0.5f};

	dsp::BooleanTrigger button;
	dsp::SchmittTrigger trigger;
	dsp::PulseGenerator flash;
	uint32_t seenMade = 0;
	int seenBeat = 0;
	int staleSamples = 4096;
	int lightCount = 0;
	int scaleCount = 0;

	// Attached while Mockingbird keeps refreshing the heartbeat
	bool attached() const {
		return staleSamples < 1024;
	}

	// RANGE and BASE in volts while attached, else as percent of their travel;
	// typed values follow the same units
	struct WindowQuantity : ParamQuantity {
		Cuckoo* cuckoo() {
			return static_cast<Cuckoo*>(module);
		}
		bool volts(double& lo, double& hi, double& range) {
			Cuckoo* c = cuckoo();
			if (!c || !c->attached())
				return false;
			lo = c->hostLo.load(std::memory_order_relaxed);
			hi = c->hostHi.load(std::memory_order_relaxed);
			range = c->params[RANGE_PARAM].getValue() * (hi - lo);
			return true;
		}
		std::string getDisplayValueString() override {
			double lo, hi, range;
			if (!volts(lo, hi, range))
				return string::f("%.0f%%", getValue() * 100.f);
			if (paramId == RANGE_PARAM)
				return string::f("%.2f V", range);
			return string::f("%+.2f V", lo + getValue() * (hi - lo - range));
		}
		void setDisplayValueString(std::string s) override {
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

	Cuckoo() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configButton(RANDOM_PARAM, "Random sequence");
		configParam<WindowQuantity>(RANGE_PARAM, 0.f, 1.f, 0.25f, "Range");
		configParam<WindowQuantity>(BASE_PARAM, 0.f, 1.f, 0.5f, "Base");
		std::vector<std::string> scales;
		for (const shapes::QuantizeScale& sc : shapes::kScales)
			scales.push_back(sc.name);
		configSwitch(SCALE_PARAM, 0.f, shapes::kNumScales - 1, 0.f, "Scale", scales);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root", std::vector<std::string>(shapes::kRootNames, shapes::kRootNames + 12));
		configInput(RANDOM_INPUT, "Random sequence trigger");
		configInput(RANGE_INPUT, "Range CV");
		configInput(BASE_INPUT, "Base CV");
		configInput(SCALE_INPUT, "Scale CV (0-10 V spans the list)");
		configInput(ROOT_INPUT, "Root CV (1 V/octave)");
		updateScale();
	}

	// SCALE plus CV, 0-10 V across the whole list; ROOT plus CV at 1 V/octave,
	// wrapping round the octave
	void updateScale() {
		int n = shapes::kNumScales;
		int s = (int) std::lround(params[SCALE_PARAM].getValue());
		if (inputs[SCALE_INPUT].isConnected())
			s += (int) std::lround(inputs[SCALE_INPUT].getVoltage() * (n - 1) / 10.f);
		int r = (int) std::lround(params[ROOT_PARAM].getValue());
		if (inputs[ROOT_INPUT].isConnected()) {
			float v = clamp(inputs[ROOT_INPUT].getVoltage(), -10.f, 10.f);
			r += (int) std::lround(v * 12.f);
		}
		scale.store(clamp(s, 0, n - 1), std::memory_order_relaxed);
		root.store(((r % 12) + 12) % 12, std::memory_order_relaxed);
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

		rangePos.store(position(RANGE_PARAM, RANGE_INPUT), std::memory_order_relaxed);
		basePos.store(position(BASE_PARAM, BASE_INPUT), std::memory_order_relaxed);
		bool pressed = button.process(params[RANDOM_PARAM].getValue() > 0.5f);
		bool triggered = trigger.process(inputs[RANDOM_INPUT].getVoltage(), 0.1f, 1.f);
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
