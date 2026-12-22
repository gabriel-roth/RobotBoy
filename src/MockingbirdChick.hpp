#pragma once
#include "plugin.hpp"

#include <atomic>

// Chick: eight more edit cursors for Mockingbird, each with a
// Select knob, an Edit knob and CV, and an on/off button. Chicks go to
// Mockingbird's right, each further one to the last's right (up to eight; a
// ninth is ignored); one Cuckoo among them passes the chain on. Mockingbird
// reads their controls at its control rate and tells each Chick its place in
// the chain (MockingbirdChick.cpp has the widget).

// EDIT picks up its step's value: where the knob sits is worth nothing to undo, so its
// moves leave no history
struct EditKnobWidget : RoundBlackKnob {
	EditKnobWidget() {
		// The module reads exactly where the hand put it, with no glide after
		smooth = false;
	}
	// Takes back a ParamChange for EDIT as soon as it's pushed: by a drag, a
	// scroll, a double click, a typed value or Initialize in the knob's menu.
	// Only while it is the newest action and nothing can be redone, so an
	// undone step, a redo or another param's change is never touched.
	void dropParamChange() {
#ifndef METAMODULE
		history::State* h = APP->history;
		if (!module || h->actions.empty() || h->actionIndex != (int) h->actions.size())
			return;
		history::ParamChange* pc = dynamic_cast<history::ParamChange*>(h->actions.back());
		if (!pc || pc->moduleId != module->id || pc->paramId != paramId)
			return;
		h->actions.pop_back();
		h->actionIndex--;
		delete pc;
#endif
	}
	void step() override {
		RoundBlackKnob::step();
		dropParamChange();
	}
};

namespace chick {

constexpr int kChannels = 8;
constexpr int kMaxChicks = 8;
constexpr int kCursors = kChannels * kMaxChicks;
// Select's knob: steps 1..kSelectSteps from the Chick's first step
constexpr int kSelectSteps = 64;
// "No typed value" for the typedVolts slots. Not NaN: under -ffast-math
// (the MetaModule simulator) std::isfinite(NaN) is true.
constexpr float kNoTyped = 1e9f;
// Edit knob/CV range: +- volts, 0 following Mockingbird's Edit knob/CV range
constexpr double kEditSpans[] = {0.0, 0.5, 1.0, 2.0, 3.0, 5.0, 7.0, 10.0};
constexpr int kNumEditSpans = sizeof(kEditSpans) / sizeof(kEditSpans[0]);
inline bool isTyped(float v) {
	return v > -1e8f && v < 1e8f;
}

// The channel colors, the same on the panel's buttons and on the display:
// eight hues washed 40% toward white
inline NVGcolor color(int channel) {
	static const uint8_t rgb[kChannels][3] = {
		{0xff, 0x99, 0x99},  // red
		{0xff, 0xc2, 0x8a},  // orange
		{0xff, 0xec, 0x92},  // yellow
		{0xb0, 0xec, 0x9c},  // green
		{0x85, 0xec, 0xd9},  // teal
		{0xcb, 0xb9, 0xff},  // violet
		{0xff, 0x9f, 0xe8},  // magenta
		{0xff, 0xd0, 0xd4},  // rose
	};
	const uint8_t* c = rgb[clamp(channel, 0, kChannels - 1)];
	return nvgRGB(c[0], c[1], c[2]);
}

}  // namespace chick

// EDIT's tooltip in volts, from the Mockingbird host (Mockingbird.cpp): the
// value knob points at, and the knob position for typed volts. False when
// host isn't a Mockingbird.
// span: the Chick's Edit knob/CV range in +- volts (0: Mockingbird's Edit knob/CV range)
// The module is a Cuckoo (Cuckoo.cpp), which a Chick chain runs through
bool isCuckoo(Module* m);
bool mockingbirdEditText(Module* host, double knob, double span, std::string& out);
bool mockingbirdKnobForVolts(Module* host, float volts, double span, double& knob);

struct MockingbirdChick : Module {
	// In panel order, which is also MetaModule's menu order: the buttons beside
	// the title, then each channel's row (ON, SELECT, EDIT, CV amount)
	enum ParamId {
		// Grouped by kind, not by channel, on purpose. MetaModule's "Automap
		// (new knob set)" maps params to its 12 knobs (A-F, then u-z) in ParamId
		// order and drops the rest, so Edit 1-8 come first, then Select (1-4
		// land on knobs). The on-screen list on MetaModule follows the channel
		// groups and "order" in plugin-mm.json instead. Use onParam() etc.,
		// never offsets. Reordering moves saved patches' values and knob maps.
		ENUMS(EDIT_PARAMS, chick::kChannels),
		ENUMS(SELECT_PARAMS, chick::kChannels),
		SELECT_RESET_PARAM,
		PAGE_DOWN_PARAM,
		PAGE_UP_PARAM,
		ENUMS(ON_PARAMS, chick::kChannels),
		ENUMS(ATTEN_PARAMS, chick::kChannels),
		PARAMS_LEN
	};
	static constexpr int onParam(int channel) {
		return ON_PARAMS + channel;
	}
	static constexpr int selectParam(int channel) {
		return SELECT_PARAMS + channel;
	}
	static constexpr int editParam(int channel) {
		return EDIT_PARAMS + channel;
	}
	static constexpr int attenParam(int channel) {
		return ATTEN_PARAMS + channel;
	}
	// The channel of a per-channel param
	static constexpr int channelOf(int paramId) {
		for (int block : {EDIT_PARAMS, SELECT_PARAMS, ON_PARAMS, ATTEN_PARAMS})
			if (paramId >= block && paramId < block + chick::kChannels)
				return paramId - block;
		return 0;
	}
	enum InputId {
		ENUMS(EDIT_INPUT, chick::kChannels),
		INPUTS_LEN
	};
	enum OutputId {
		OUTPUTS_LEN
	};
	enum LightId {
		ENUMS(ON_LIGHT, chick::kChannels * 3),
		LIGHTS_LEN
	};

	// Written by Mockingbird each control block: this Chick's place in the
	// chain (0 first, 1 second) and the sequence's length. Without a refresh
	// for a while the Chick is out of the chain.
	std::atomic<int> place{-1};
	std::atomic<int> hostCount{0};
	// The step Mockingbird is playing, from 1 (0: none, as while recording)
	std::atomic<int> playStep{0};
	std::atomic<int> heartbeat{0};
	// Raised when an Edit knob is set without a turn (Initialize, a double
	// click, a typed value, a patch or preset load): Mockingbird takes it as
	// a new reference, not an edit
	std::atomic<bool> rereference[chick::kChannels];
	// A value typed into an Edit knob's menu, in volts, for Mockingbird to
	// write to the channel's step (kNoTyped: none)
	std::atomic<float> typedVolts[chick::kChannels];

	int lightCount = 0;
	dsp::BooleanTrigger pageDown, pageUp, selectReset;
	int seenBeat = 0;
	int staleSamples = 0;
	bool active = false;

	// Select shows the step it picks
	struct SelectQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			MockingbirdChick* m = dynamic_cast<MockingbirdChick*>(module);
			int step = (int) std::lround(getValue());
			if (!m || !m->active)
				return string::f("step %d", step);
			step += chick::kChannels * m->place.load(std::memory_order_relaxed);
			int n = m->hostCount.load(std::memory_order_relaxed);
			if (step > n)
				return string::f("step %d (past the end)", step);
			return string::f("step %d of %d", step, n);
		}
		void setDisplayValueString(std::string s) override {
			MockingbirdChick* m = dynamic_cast<MockingbirdChick*>(module);
			char* end = nullptr;
			long v = std::strtol(s.c_str(), &end, 10);
			if (end == s.c_str())
				return;
			if (m && m->active)
				v -= chick::kChannels * m->place.load(std::memory_order_relaxed);
			setValue(clamp((float) v, 1.f, (float) chick::kSelectSteps));
		}
	};

	struct EditQuantity : ParamQuantity {
		void flag() {
			if (MockingbirdChick* m = dynamic_cast<MockingbirdChick*>(module))
				m->rereference[channelOf(paramId)].store(true);
		}
		// The Mockingbird this Chick is attached to: past up to kMaxChicks - 1
		// Chicks and one Cuckoo to the left
		Module* host() {
			if (!module)
				return nullptr;
			Module* m = module->leftExpander.module;
			int chicks = 1;
			bool cuckoo = false;
			while (m) {
				if (dynamic_cast<MockingbirdChick*>(m) && chicks < chick::kMaxChicks)
					chicks++;
				else if (!cuckoo && isCuckoo(m))
					cuckoo = true;
				else
					break;
				m = m->leftExpander.module;
			}
			return m;
		}
		double chickSpan() {
			MockingbirdChick* m = dynamic_cast<MockingbirdChick*>(module);
			return m ? m->editSpan() : 0.0;
		}
		// In volts while attached
		std::string getDisplayValueString() override {
			std::string out;
			if (mockingbirdEditText(host(), getValue(), chickSpan(), out))
				return out;
			return ParamQuantity::getDisplayValueString();
		}
		void setDisplayValueString(std::string text) override {
			flag();
			double knob;
			char* end = nullptr;
			float v = std::strtof(text.c_str(), &end);
			if (end != text.c_str() && mockingbirdKnobForVolts(host(), v, chickSpan(), knob)) {
				setValue((float) knob);
				if (MockingbirdChick* m = dynamic_cast<MockingbirdChick*>(module))
					m->typedVolts[channelOf(paramId)].store(clamp(v, -10.f, 10.f));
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

	MockingbirdChick() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i = 0; i < chick::kChannels; i++) {
			rereference[i].store(false);
			typedVolts[i].store(chick::kNoTyped);
			std::string n = std::to_string(i + 1);
			configSwitch(onParam(i), 0.f, 1.f, 1.f, "Channel " + n, {"Off", "On"})->randomizeEnabled = false;
			ParamQuantity* sel = configParam<SelectQuantity>(selectParam(i), 1.f, (float) chick::kSelectSteps, (float) (i + 1), "Select " + n);
			sel->snapEnabled = true;
			sel->randomizeEnabled = false;
			configParam<EditQuantity>(editParam(i), 0.f, 1.f, 0.5f, "Edit " + n)->randomizeEnabled = false;
			configInput(EDIT_INPUT + i, "Edit " + n + " CV");
			configParam(attenParam(i), 0.f, 1.f, 1.f, "Edit " + n + " CV amount", "%", 0.f, 100.f)->randomizeEnabled = false;
		}
		configButton(SELECT_RESET_PARAM, "Reset all Selects");
		configButton(PAGE_DOWN_PARAM, "All Selects down 8");
		configButton(PAGE_UP_PARAM, "All Selects up 8");
	}

	// Every channel's Select back to its default, the channel number
	void resetSelects() {
		for (int i = 0; i < chick::kChannels; i++)
			params[selectParam(i)].setValue((float) (i + 1));
	}

	// The step channel i's Select picks: plus 8 per Chick before this one while attached
	int selectedStep(int i) {
		int step = clamp((int) std::lround(params[selectParam(i)].getValue()), 1, chick::kSelectSteps);
		if (active)
			step += chick::kChannels * std::max(place.load(std::memory_order_relaxed), 0);
		return step;
	}

	// Every channel's Select moves 8 steps, wrapping within 1-64 so the
	// channels keep their spacing (64 is eight pages of 8)
	void page(int dir) {
		for (int i = 0; i < chick::kChannels; i++) {
			int sel = clamp((int) std::lround(params[selectParam(i)].getValue()), 1, chick::kSelectSteps);
			int moved = ((sel - 1 + dir * chick::kChannels) % chick::kSelectSteps + chick::kSelectSteps) % chick::kSelectSteps + 1;
			params[selectParam(i)].setValue((float) moved);
		}
	}

	void flagAll() {
		for (int i = 0; i < chick::kChannels; i++)
			rereference[i].store(true);
	}

	void onReset(const ResetEvent& e) override {
		flagAll();
		Module::onReset(e);
		editSpanIndex.store(0);
		flagAll();
	}

	// Edit knob/CV range: an index into chick::kEditSpans (0 Follow Mockingbird)
	std::atomic<int> editSpanIndex{0};
	double editSpan() const {
		return chick::kEditSpans[clamp(editSpanIndex.load(std::memory_order_relaxed), 0, chick::kNumEditSpans - 1)];
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "editRange", json_integer(editSpanIndex.load()));
		return rootJ;
	}
	void dataFromJson(json_t* rootJ) override {
		json_t* j = json_object_get(rootJ, "editRange");
		int i = j && json_is_integer(j) ? (int) json_integer_value(j) : 0;
		editSpanIndex.store(i >= 0 && i < chick::kNumEditSpans ? i : 0);
	}

	void fromJson(json_t* rootJ) override {
		flagAll();
		Module::fromJson(rootJ);
		flagAll();
	}

	bool on(int channel) {
		return params[onParam(channel)].getValue() > 0.5f;
	}

	void process(const ProcessArgs& args) override {
		// In the chain while Mockingbird keeps refreshing the heartbeat
		int beat = heartbeat.load(std::memory_order_relaxed);
		if (beat != seenBeat) {
			seenBeat = beat;
			staleSamples = 0;
		}
		else if (staleSamples < 4096)
			staleSamples++;
		active = staleSamples < 1024 && place.load(std::memory_order_relaxed) >= 0;

		if (pageDown.process(params[PAGE_DOWN_PARAM].getValue() > 0.5f))
			page(-1);
		if (pageUp.process(params[PAGE_UP_PARAM].getValue() > 0.5f))
			page(1);
		if (selectReset.process(params[SELECT_RESET_PARAM].getValue() > 0.5f))
			resetSelects();

		if (++lightCount < 64)
			return;
		lightCount = 0;
		for (int i = 0; i < chick::kChannels; i++) {
			float b = (active && on(i)) ? 1.f : 0.f;
#ifdef METAMODULE
			// One light in the channel's color (see MockingbirdChick.cpp)
			lights[ON_LIGHT + 3 * i].setBrightness(b);
			continue;
#endif
			// Rack shows each channel at the square root of its brightness,
			// so square them: over ChickLight's black disc the LED then shows
			// the display's color
			NVGcolor c = chick::color(i);
			lights[ON_LIGHT + 3 * i + 0].setBrightness(b * c.r * c.r);
			lights[ON_LIGHT + 3 * i + 1].setBrightness(b * c.g * c.g);
			lights[ON_LIGHT + 3 * i + 2].setBrightness(b * c.b * c.b);
		}
	}
};
