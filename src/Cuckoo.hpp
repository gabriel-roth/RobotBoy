#pragma once
#include "plugin.hpp"

#include <atomic>

// Cuckoo: on Mockingbird's left, a button and trigger that give Mockingbird a
// new random sequence of LENGTH steps. RANGE sets how far the values spread
// inside Mockingbird's Range; BASE sets the lowest value. Mockingbird does the
// work (Mockingbird.cpp): it looks for a new request every sample and tells
// Cuckoo its Range and when it made a sequence (Cuckoo.cpp has the widget).
struct Cuckoo : Module {
	// In panel order
	enum ParamId {
		NEW_PARAM,
		RANGE_PARAM,
		BASE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		NEW_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		OUTPUTS_LEN
	};
	enum LightId {
		NEW_LIGHT,
		LIGHTS_LEN
	};

	// Cuckoo to Mockingbird: one more on each press or trigger
	std::atomic<uint32_t> requests{0};
	// Mockingbird to Cuckoo, each control block while attached: its Range in volts
	std::atomic<int> heartbeat{0};
	std::atomic<float> hostLo{-10.f}, hostHi{10.f};
	// Mockingbird to Cuckoo: one more for each sequence it made
	std::atomic<uint32_t> made{0};

	dsp::BooleanTrigger button;
	dsp::SchmittTrigger trigger;
	dsp::PulseGenerator flash;
	uint32_t seenMade = 0;
	int seenBeat = 0;
	int staleSamples = 4096;
	int lightCount = 0;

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
		configButton(NEW_PARAM, "New sequence");
		configParam<WindowQuantity>(RANGE_PARAM, 0.f, 1.f, 0.25f, "Range");
		configParam<WindowQuantity>(BASE_PARAM, 0.f, 1.f, 0.5f, "Base");
		configInput(NEW_INPUT, "New sequence trigger");
	}

	void process(const ProcessArgs& args) override {
		int beat = heartbeat.load(std::memory_order_relaxed);
		if (beat != seenBeat) {
			seenBeat = beat;
			staleSamples = 0;
		}
		else if (staleSamples < 4096)
			staleSamples++;

		bool pressed = button.process(params[NEW_PARAM].getValue() > 0.5f);
		bool triggered = trigger.process(inputs[NEW_INPUT].getVoltage(), 0.1f, 1.f);
		if (pressed || triggered)
			requests.fetch_add(1, std::memory_order_relaxed);

		uint32_t m = made.load(std::memory_order_relaxed);
		if (m != seenMade) {
			seenMade = m;
			flash.trigger(0.1f);
		}
		bool lit = flash.process(args.sampleTime);
		if (++lightCount >= 16) {
			lightCount = 0;
			lights[NEW_LIGHT].setBrightness(lit ? 1.f : 0.f);
		}
	}
};
