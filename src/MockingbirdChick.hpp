#pragma once
#include "plugin.hpp"

#include <atomic>

// Mockingbird Chick: eight more edit cursors for Mockingbird, each with a
// Select knob, an Edit knob and CV, and an on/off button. Chicks go to
// Mockingbird's right; the second Chick to the first's right. Mockingbird
// reads their controls at its control rate and tells each Chick its place in
// the chain (MockingbirdChick.cpp has the widget).

// EDIT is relative: where the knob sits is worth nothing to undo, so its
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
		history::State* h = APP->history;
		if (!module || h->actions.empty() || h->actionIndex != (int) h->actions.size())
			return;
		history::ParamChange* pc = dynamic_cast<history::ParamChange*>(h->actions.back());
		if (!pc || pc->moduleId != module->id || pc->paramId != paramId)
			return;
		h->actions.pop_back();
		h->actionIndex--;
		delete pc;
	}
	void step() override {
		RoundBlackKnob::step();
		dropParamChange();
	}
};

namespace chick {

constexpr int kChannels = 8;
constexpr int kMaxChicks = 2;
constexpr int kCursors = kChannels * kMaxChicks;
// Select's knob: steps 1..kSelectSteps from the Chick's first step
constexpr int kSelectSteps = 64;

// The channel colors on the display: eight hues washed 40% toward white
// (ledColor below has the buttons' LEDs)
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

// The same hues for the buttons' LEDs, unwashed: a small glowing light reads
// paler than the display's flat color, so it starts from the saturated hue
inline NVGcolor ledColor(int channel) {
	static const uint8_t rgb[kChannels][3] = {
		{0xff, 0x55, 0x55},  // red
		{0xff, 0x9a, 0x3c},  // orange
		{0xff, 0xe0, 0x4a},  // yellow
		{0x7c, 0xe0, 0x5a},  // green
		{0x34, 0xe0, 0xc0},  // teal
		{0xb4, 0x50, 0xff},  // violet
		{0xff, 0x5f, 0xd8},  // magenta
		{0xff, 0xb0, 0xb8},  // rose
	};
	const uint8_t* c = rgb[clamp(channel, 0, kChannels - 1)];
	return nvgRGB(c[0], c[1], c[2]);
}

}  // namespace chick

struct MockingbirdChick : Module {
	enum ParamId {
		ENUMS(SELECT_PARAM, chick::kChannels),
		ENUMS(EDIT_PARAM, chick::kChannels),
		ENUMS(ON_PARAM, chick::kChannels),
		PARAMS_LEN
	};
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
	std::atomic<int> heartbeat{0};
	// Raised when an Edit knob is set without a turn (Initialize, a double
	// click, a typed value, a patch or preset load): Mockingbird takes it as
	// a new reference, not an edit
	std::atomic<bool> rereference[chick::kChannels];

	int lightCount = 0;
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
				m->rereference[paramId - EDIT_PARAM].store(true);
		}
		void setDisplayValueString(std::string text) override {
			flag();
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
			std::string n = std::to_string(i + 1);
			ParamQuantity* sel = configParam<SelectQuantity>(SELECT_PARAM + i, 1.f, (float) chick::kSelectSteps, (float) (i + 1), "Select " + n);
			sel->snapEnabled = true;
			sel->randomizeEnabled = false;
			configParam<EditQuantity>(EDIT_PARAM + i, 0.f, 1.f, 0.5f, "Edit " + n)->randomizeEnabled = false;
			configSwitch(ON_PARAM + i, 0.f, 1.f, 1.f, "Channel " + n, {"Off", "On"})->randomizeEnabled = false;
			configInput(EDIT_INPUT + i, "Edit " + n + " CV");
		}
	}

	void flagAll() {
		for (int i = 0; i < chick::kChannels; i++)
			rereference[i].store(true);
	}

	void onReset(const ResetEvent& e) override {
		flagAll();
		Module::onReset(e);
		flagAll();
	}

	void fromJson(json_t* rootJ) override {
		flagAll();
		Module::fromJson(rootJ);
		flagAll();
	}

	// The brightness that makes a bezel LED channel show the display's level.
	// Rack screen-blends the light over the button's grey cap (#5B..#6C) and
	// shows each channel at the square root of its brightness, so undo both.
	static float ledLevel(float target) {
		constexpr float kCapGrey = 0.39f;
		float l = clamp((target - kCapGrey) / (1.f - kCapGrey), 0.f, 1.f);
		return l * l;
	}

	bool on(int channel) {
		return params[ON_PARAM + channel].getValue() > 0.5f;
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

		if (++lightCount < 64)
			return;
		lightCount = 0;
		for (int i = 0; i < chick::kChannels; i++) {
			NVGcolor c = chick::ledColor(i);
			float b = (active && on(i)) ? 1.f : 0.f;
			lights[ON_LIGHT + 3 * i + 0].setBrightness(b * ledLevel(c.r));
			lights[ON_LIGHT + 3 * i + 1].setBrightness(b * ledLevel(c.g));
			lights[ON_LIGHT + 3 * i + 2].setBrightness(b * ledLevel(c.b));
		}
	}
};
