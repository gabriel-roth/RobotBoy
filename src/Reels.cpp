#include "Reels.hpp"
#include "FolderAccess.hpp"
#include "ShapeGenerator.hpp"
#include "shapes/TakeFile.hpp"
#include "loooop/ExpanderChain.hpp"
#include <osdialog.h>
#ifdef METAMODULE
#include "filesystem/async_filebrowser.hh"
#include "patch/patch_file.hh"
#include "system/time.hh"
#endif

using loooop::ReelsFiles;
using loooop::kReelsSlots;

static std::string saveFolder() {
#ifdef METAMODULE
	const std::string dir = driveFolder("RobotBoy/Reels");
	return dir.empty() ? "" : dialogFolder(dir);   // the drive's root if folders can't be made
#else
	const std::string dir = asset::user("RobotBoy/Reels");
	return ensureDirectory(dir) ? dir : "";
#endif
}

// Where a file from another computer or drive may be: MetaModule and VCV
// have different paths, so it's looked for by name.
static std::vector<std::string> elsewhere(const std::string& path) {
	const std::string name = path.substr(path.find_last_of("/\\") + 1);
	std::vector<std::string> places;
#ifdef METAMODULE
	const std::string patch = MetaModule::Patch::get_dir();
	if (!patch.empty())
		places.push_back(patch + (patch.back() == '/' ? "" : "/") + name);
	for (const char* root : {"sdc:/", "usb:/"}) {
		if (shapes::isVolumePath(path))
			places.push_back(root + path.substr(5));
		places.push_back(std::string(root) + "RobotBoy/Reels/" + name);
	}
#else
	places.push_back(asset::user("RobotBoy/Reels/" + name));
#endif
	return places;
}

Reels::Reels() : files(board, kMemory, {saveFolder, fileNames, elsewhere, [this](const std::string& s) { say(s); },
		[](const std::string& path) { system::remove(path); }}) {
	config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
	configButton(TAKE_PARAM, "Take");
	configButton(PREV_PARAM, "Previous");
	configButton(NEXT_PARAM, "Next");
	configButton(RANDOM_PARAM, "Random");
	configButton(SAVE_PARAM, "Save");
	configButton(LOAD_PARAM, "Load");
	configButton(CLEAR_PARAM, "Clear slot");
	ParamQuantity* select = configParam<SelectQuantity>(SELECT_PARAM, 0.f, 1.f, 0.f, "Select");
	select->randomizeEnabled = false;
#ifdef METAMODULE
	// It shows a knob's plain value, never getDisplayValue's
	select->unit = "%";
	select->displayMultiplier = 100.f;
#endif
	configInput(TAKE_INPUT, "Take trigger");
	configInput(PREV_INPUT, "Previous trigger");
	configInput(NEXT_INPUT, "Next trigger");
	configInput(RANDOM_INPUT, "Random trigger");
	configInput(SAVE_INPUT, "Save trigger");
	configInput(SELECT_INPUT, "Select CV");
#ifdef METAMODULE
	worker.start();
#else
	worker = std::thread([this]() {
		while (!stopWorker.load())
			if (!files.step())
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
		files.finishWriting();
	});
#endif
}

Reels::~Reels() {
#ifdef METAMODULE
	worker.stop();
#else
	stopWorker.store(true);
	worker.join();
#endif
}

void Reels::press(int button) {
	switch (button) {
		case TAKE_PARAM: deck.live(); break;
		case PREV_PARAM: deck.step(-1); break;
		case NEXT_PARAM: deck.step(1); break;
		case RANDOM_PARAM: deck.shuffle(random::u32()); break;
		case SAVE_PARAM: deck.save(*this); break;
		case LOAD_PARAM: dialogRequest.store(FIRST_EMPTY); break;
		case CLEAR_PARAM: deck.empty(); break;
	}
}

void Reels::process(const ProcessArgs& args) {
	const bool settling = settleTime > 0.f;
	if (settling)
		settleTime -= args.sampleTime;
	for (int i = 0; i < kTriggers; i++)
		if (triggers[i].process(inputs[i].getVoltage(), 0.1f, 1.f) && !settling)
			press(i);

	if (--countdown > 0)
		return;
	countdown = kControlInterval;
	rate.store(args.sampleRate, std::memory_order_relaxed);
	files.setRate(args.sampleRate);
	host.store(loooop::findLooper(this), std::memory_order_relaxed);
	// The looper answers every control block of its own; allow it a few
	unserved = served.exchange(false, std::memory_order_relaxed) ? 0 : std::min(unserved + 1, 8);
	const bool answered = unserved < 8;
	attached.store(answered, std::memory_order_relaxed);

	for (int i = 0; i < kButtons; i++)
		if (buttons[i].process(params[i].getValue() > 0.5f) && !settling)
			press(i);
	const int click = clicked.exchange(kNothing, std::memory_order_relaxed);
	if (click == -1)
		deck.live();
	else if (click >= 0)
		deck.select(click);
	// As Frames': SELECT covers the slots with files, and when those change,
	// what it points at does too, but only a turn or a new voltage chooses.
	// The CV adds to the knob, 10 V for all of it.
	const uint32_t slots = board.filled.load(std::memory_order_relaxed);
	const bool changed = slots != selectSlots;
	if (changed)
		selector.resize(loooop::countSlots(selectSlots = slots));
	const float wanted = loooop::slotAt(slots, params[SELECT_PARAM].getValue() + inputs[SELECT_INPUT].getVoltage() * 0.1f);
	if (settling || changed)
		selector.prime(wanted, 0.f);
	else if (selector.process(wanted, 0.f)) {
		const int slot = loooop::nthSlot(slots, selector.number());
		if (slot >= 0)
			deck.select(slot);
	}
	deck.update(*this, answered, LoopEngine::Arrive(arrive.load(std::memory_order_relaxed)));
}

// Bypassed, it leaves the looper to its own recording
void Reels::processBypass(const ProcessArgs& args) {
	Module::processBypass(args);
	host.store(nullptr, std::memory_order_relaxed);
	attached.store(false, std::memory_order_relaxed);
	served.store(false, std::memory_order_relaxed);
}

// Empties the slots. The files stay, and so does the looper's recording.
void Reels::onReset(const ResetEvent& e) {
	Module::onReset(e);
	arrive = int(LoopEngine::Arrive::Restart);
	for (int i = 0; i < kSlots; i++)
		files.set(i, "");
}

json_t* Reels::dataToJson() {
	json_t* rootJ = json_object();
	json_t* slotsJ = json_array();
	for (int i = 0; i < kSlots; i++)
		json_array_append_new(slotsJ, json_string(files.entry(i).path.c_str()));
	json_object_set_new(rootJ, "slots", slotsJ);
	json_object_set_new(rootJ, "current", json_integer(board.current));
	json_object_set_new(rootJ, "switching", json_integer(arrive));
	return rootJ;
}

void Reels::dataFromJson(json_t* rootJ) {
	if (json_t* slotsJ = json_object_get(rootJ, "slots")) {
		for (int i = 0; i < kSlots; i++) {
			const char* s = json_string_value(json_array_get(slotsJ, i));
			const std::string path = s ? s : "";
			if (path != files.entry(i).path)   // an undo leaves the others alone
				files.set(i, path);
		}
		if (json_t* j = json_object_get(rootJ, "current"))
			board.restore.store(clamp((int) json_integer_value(j), -1, kSlots - 1), std::memory_order_release);
	}
	if (json_t* j = json_object_get(rootJ, "switching"))
		arrive = clamp((int) json_integer_value(j), 0, 2);
}

// A setting's undo step doesn't bring back other files
void Reels::filterMenuUndoJson(json_t* moduleJ) {
	json_t* dataJ = json_object_get(moduleJ, "data");
	json_object_del(dataJ, "slots");
	json_object_del(dataJ, "current");
}

#ifndef METAMODULE
// TAKE goes in the patch's storage when Rack quits or saves the patch, and
// comes back when it's opened.
void Reels::onAdd(const AddEvent& e) {
	Module::onAdd(e);
	const std::string path = livePath();
	if (system::isFile(path))
		files.restoreLive(path);
}

// On the UI thread, while the audio may be running
void Reels::onSave(const SaveEvent& e) {
	Module::onSave(e);
	try {
		keepLive();
	}
	catch (std::exception& ex) {
		WARN("Reels: couldn't keep the live recording: %s", ex.what());
	}
}

void Reels::keepLive() {
	const std::string path = livePath();
	const bool waiting = board.liveWaiting.load(std::memory_order_acquire);
	const loooop::LooperHost* looper = loooop::findLooper(this);
	const LoopEngine* engine = looper ? looper->loop() : nullptr;

	std::vector<float> samples;
	uint32_t version = 0;
	int64_t looperId = -1;
	bool recording = false;
	if (engine) {
		version = engine->takeVersion();
		recording = engine->isRecording();
		looperId = dynamic_cast<const Module*>(looper)->id;
		const bool have = looperId == keptLooper && version == keptVersion;
		const uint32_t origin = engine->takeOrigin();
		const bool restored = origin != 0 && origin == board.liveId.load(std::memory_order_acquire);
		if (engine->takeLength() > 0 && !recording && (have || restored) && system::isFile(path))
			return;
		// An overdub on a slot is still being copied: a few seconds at most
		uint32_t left = engine->framesToCopy();
		for (int still = 0; left > 0 && still < 20;) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			const uint32_t now = engine->framesToCopy();
			still = now == left ? still + 1 : 0;
			left = now;
		}
		engine->readTake(samples);
	}
	if (samples.empty()) {
		if (!waiting) {   // else it's the one still to come back
			files.forgetLive();
			system::remove(path);
		}
		return;
	}

	float peak = 0.f;
	for (float v : samples)
		if (std::isfinite(v))
			peak = std::max(peak, std::fabs(v));
	createPatchStorageDirectory();
	const std::string unfinished = path + ".tmp";
	loooop::WavWriter file;
	const size_t frames = samples.size() / 2;
	if (!file.open(unfinished, uint32_t(std::lround(APP->engine->getSampleRate())), uint32_t(frames), peak)
			|| !file.write(samples.data(), frames) || !file.close())
		throw Exception("can't write %s", unfinished.c_str());
	system::remove(path);
	system::rename(unfinished, path);
	files.forgetLive();
	keptLooper = looperId;
	keptVersion = recording || engine->isRecording() ? 0 : version;
}

struct SlotChange : history::ModuleAction {
	int slot = 0;
	std::string before, after;
	void put(const std::string& path) {
		if (Reels* m = dynamic_cast<Reels*>(APP->engine->getModule(moduleId)))
			m->files.set(slot, path);
	}
	void undo() override { put(before); }
	void redo() override { put(after); }
};
#endif

void Reels::setSlot(int i, const std::string& path) {
#ifndef METAMODULE
	SlotChange* h = new SlotChange;
	h->name = path.empty() ? "clear slot" : "load WAV";
	h->moduleId = id;
	h->slot = i;
	h->before = files.entry(i).path;
	h->after = path;
	APP->history->push(h);
#endif
	files.set(i, path);
}

std::string Reels::browseFolder() const {
	const int current = board.current;
	for (int k = -1; k < kSlots; k++) {
		const int i = k < 0 ? current : k;
		const std::string path = i < 0 ? "" : files.entry(i).path;
		const size_t cut = path.find_last_of("/\\");
		if (cut == std::string::npos)
			continue;
		const std::string dir = path.substr(0, cut + 1);
		if (isFolder(dir))
			return dir;
	}
	return saveFolder();
}

// A file dialog for a slot, or for a folder to fill the empty ones from. On
// MetaModule it's opened from the file thread, as it looks at the drives.
static void openDialog(Reels* m, int request) {
	if (request == Reels::NO_DIALOG)
		return;
	const int slot = request == Reels::FIRST_EMPTY ? m->files.firstEmpty() : request;
	if (request != Reels::FOLDER_DIALOG && slot < 0) {
		m->say("SLOTS FULL");
		return;
	}
	const std::string dir = m->browseFolder();
	osdialog_filters* filters = osdialog_filters_parse("WAV:wav,WAV");
#ifdef METAMODULE
	if (request == Reels::FOLDER_DIALOG)
		async_open_dir(dir, "Load folder", [m](char* path) {
			if (!path)
				return;
			m->files.loadFolder(path);
			std::free(path);
		});
	else
		async_osdialog_file(OSDIALOG_OPEN, dir.c_str(), nullptr, filters, [m, slot](char* path) {
			if (!path)
				return;
			m->setSlot(slot, path);
			std::free(path);
		});
#else
	char* path = request == Reels::FOLDER_DIALOG
		? osdialog_file(OSDIALOG_OPEN_DIR, dir.c_str(), nullptr, nullptr)
		: osdialog_file(OSDIALOG_OPEN, dir.c_str(), nullptr, filters);
	if (path) {
		if (request == Reels::FOLDER_DIALOG)
			m->files.loadFolder(path);
		else
			m->setSlot(slot, path);
		std::free(path);
	}
#endif
	osdialog_filters_free(filters);
}

#ifdef METAMODULE
// Every 0.5 ms or so. The screen and knobs wait while a pass runs, so after
// one it rests as long as it took.
void Reels::filePass() {
	const uint32_t start = MetaModule::System::get_ticks();
	if (int32_t(start - restUntil) < 0)
		return;
	openDialog(this, dialogRequest.exchange(NO_DIALOG));
	const bool more = files.step();
	const uint32_t end = MetaModule::System::get_ticks();
	restUntil = end + (more ? end - start : 5);
}
#endif

// The slots, with TAKE, the looper's own recording, above them. The one
// that's playing is filled in; one it's about to switch to is outlined.
struct ReelsDisplay : shapeui::Screen {
	Reels* module = nullptr;
	static constexpr int kRows = kReelsSlots + 1;

	float rowHeight() const { return box.size.y * 0.96f / kRows; }
	// The slot there, -1 for TAKE
	int slotAt(Vec pos) const {
		return clamp(int((pos.y - box.size.y * 0.02f) / rowHeight()), 0, kRows - 1) - 1;
	}

	void text(NVGcontext* vg, float x, float y, float px, int align, NVGcolor color, const std::string& s) {
		shapeui::fontSize(vg, px);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, shapeui::screenColor(color));
		nvgText(vg, x, y, s.c_str(), nullptr);
	}

	static std::string duration(double seconds) {
		if (seconds < 9.95)
			return string::f("%.1f S", seconds);
		const int s = int(seconds + 0.5);
		return string::f("%d:%02d", s / 60, s % 60);
	}
	static std::string title(const std::string& path) {
		std::string name = path.substr(path.find_last_of("/\\") + 1);
		return name.size() > 4 ? name.substr(0, name.size() - 4) : name;
	}

	struct Row {
		std::string name, note;
		bool muted = false, alarm = false;
	};
	Row live() const {
		if (!module)
			return {"TAKE", "UNSAVED 0:12"};
		if (!module->attached)
			return {"TAKE", "NO LOOPER", true};
		if (module->recording)
			return {"TAKE", "RECORDING", false, true};
		const uint32_t frames = module->takeFrames;
		if (frames == 0)
			return {"TAKE", "EMPTY", true};
		const std::string length = duration(frames / std::max(module->rate.load(), 1.f));
		return {"TAKE", module->board.saving ? "SAVING" : module->board.unsaved ? "UNSAVED " + length : length};
	}
	Row slot(int i) const {
		if (!module) {   // in the module browser, an example
			static const Row example[] = {{"DRONE IN D", "1:04"}, {"PIANO LOOP", "8.0 S"}, {"RAIN", "2:31"}, {"LOOP 001", "0:12"}};
			return i < 4 ? example[i] : Row{};
		}
		const ReelsFiles::Entry e = module->files.entry(i);
		const std::string name = title(e.path);
		switch (e.state) {
			case ReelsFiles::EMPTY: return {};
			case ReelsFiles::LOADING: return {name, "LOADING", true};
			case ReelsFiles::READY: return {name, duration(e.seconds)};
			case ReelsFiles::MISSING: return {name, "NOT FOUND", true, true};
			case ReelsFiles::BAD_FILE: return {name, "CAN'T READ", true, true};
			case ReelsFiles::NO_ROOM: return {name, "NO ROOM", true, true};
		}
		return {};
	}

	void drawScreen(NVGcontext* vg) override {
		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);
		const float w = box.size.x, h = box.size.y, rowH = rowHeight(), top = h * 0.02f;
		const float inset = w * 0.02f, left = w * 0.045f, right = w - left, px = rowH * 0.74f;
		const float nameX = left + shapeui::textWidth(px, 2);
		const int current = module ? module->board.current.load() : 0;
		const bool switching = module && module->board.switching;
		const NVGcolor alarm = nvgRGB(0xf0, 0x6a, 0x5e);

		for (int i = -1; i < kReelsSlots; i++) {
			const Row row = i < 0 ? live() : slot(i);
			const float y = top + rowH * (i + 1), middle = y + rowH * 0.5f;
			if (i == current) {
				nvgBeginPath(vg);
				nvgRect(vg, inset, y + rowH * 0.05f, w - 2.f * inset, rowH * 0.9f);
				const NVGcolor color = shapeui::screenColor(nvgRGB(0x3f, 0x55, 0x66));
				if (switching) {
					nvgStrokeColor(vg, color);
					nvgStrokeWidth(vg, h * 0.008f);
					nvgStroke(vg);
				}
				else {
					nvgFillColor(vg, color);
					nvgFill(vg);
				}
			}
			const bool on = i == current && !switching;
			const NVGcolor muted = on ? nvgRGB(0xc4, 0xcc, 0xd4) : shapeui::mutedColor();
			if (i >= 0)
				text(vg, left, middle, px, NVG_ALIGN_LEFT, muted, std::to_string(i + 1));
			// The name gets what the note leaves
			const float room = right - (i < 0 ? left : nameX) - shapeui::textWidth(px, row.note.size() + 1);
			const size_t fits = std::max(1, int(room / shapeui::textWidth(px, 1)));
			std::string name = shapes::screenText(row.name, 200);
			if (name.size() > fits)
				name = name.substr(0, fits > 2 ? fits - 2 : fits) + (fits > 2 ? ".." : "");
			if (i < 0) {   // TAKE isn't a slot: dark on a light label
				nvgBeginPath(vg);
				nvgRoundedRect(vg, inset, y + rowH * 0.075f, 2.f * (left - inset) + shapeui::textWidth(px, name.size()), rowH * 0.85f, rowH * 0.13f);
				nvgFillColor(vg, shapeui::screenColor(nvgRGB(0xa3, 0xab, 0xb4)));
				nvgFill(vg);
			}
			text(vg, i < 0 ? left : nameX, middle, px, NVG_ALIGN_LEFT,
				i < 0 ? shapeui::backgroundColor() : row.muted ? muted : shapeui::inkColor(), name);
			text(vg, right, middle, px, NVG_ALIGN_RIGHT, row.alarm ? alarm : muted, row.note);
		}

		char said[41];
		if (module && module->message.get(said, system::getTime())) {
			const float y = top + rowH * (kRows - 1);
			nvgBeginPath(vg);
			nvgRect(vg, inset, y, w - 2.f * inset, rowH);
			nvgFillColor(vg, shapeui::screenColor(nvgRGB(0xe6, 0xe8, 0xeb)));
			nvgFill(vg);
			const std::string s = said;
			// A long one is drawn smaller, down to what still reads
			const float size = clamp(px * (right - left) / shapeui::textWidth(px, std::max<size_t>(s.size(), 1)), px * 0.7f, px);
			text(vg, w / 2.f, y + rowH * 0.5f, size, NVG_ALIGN_CENTER, shapeui::backgroundColor(), s);
		}
	}

#ifndef METAMODULE
	void onButton(const ButtonEvent& e) override {
		if (module && e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			const int i = slotAt(e.pos);
			if (i < 0 || module->files.entry(i).state != ReelsFiles::EMPTY)
				module->clicked = i;
			else
				module->dialogRequest = i;
			e.consume(this);
			return;
		}
		Screen::onButton(e);
	}
	// The first file goes in the slot it's dropped on, the rest in empty ones
	void onPathDrop(const PathDropEvent& e) override {
		if (!module)
			return;
		int i = std::max(slotAt(e.pos), 0);
		for (const std::string& path : shapes::sortedWavNames(e.paths)) {
			if (i < 0) {
				module->say("SLOTS FULL");
				break;
			}
			module->setSlot(i, path);
			i = module->files.firstEmpty();
		}
		e.consume(this);
	}
#endif
};

struct ReelsWidget : ModuleWidget {
	ReelsWidget(Reels* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Reels.svg")));

		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Positions match panel-specs/reels.yaml. The display is 4:3, to fill
		// MetaModule's screen
		ReelsDisplay* display = createWidget<ReelsDisplay>(mm2px(Vec(1.5f, 10.4f)));
		display->box.size = mm2px(Vec(52.88f, 39.66f));
		display->radiusMm = 2.f;   // as the plates
		display->module = module;
		addChild(display);

		using R = Reels;
		static constexpr float x[4] = {8.2f, 21.1f, 34.f, 46.9f};
		static constexpr float control[2] = {67.5f, 101.3f}, jack[2] = {79.5f, 113.3f};
		// TAKE, PREV, NEXT and SELECT over SAVE, LOAD, CLEAR and RANDOM
		static constexpr int column[R::kButtons] = {0, 1, 2, 3, 0, 1, 2};   // in ParamId order
		for (int i = 0; i < R::kButtons; i++) {   // LOAD and CLEAR, the last two, have no jacks
			const float at = x[column[i]];
			const int row = i >= R::RANDOM_PARAM;
			addParam(createParamCentered<VCVButton>(mm2px(Vec(at, control[row])), module, i));
			if (i < R::kTriggers)
				addInput(createInputCentered<PJ301MPort>(mm2px(Vec(at, jack[row])), module, i));
		}
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x[3], control[0])), module, R::SELECT_PARAM));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x[3], jack[0])), module, R::SELECT_INPUT));
	}

#ifndef METAMODULE
	void step() override {
		if (Reels* m = getModule<Reels>())
			openDialog(m, m->dialogRequest.exchange(Reels::NO_DIALOG));
		ModuleWidget::step();
	}
#endif

	void appendContextMenu(Menu* menu) override {
		Reels* module = getModule<Reels>();
		if (!module)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("When switching", {"Restart now", "Keep position", "Wait for loop end"},
			[=]() { return size_t(module->arrive.load()); },
			[=](size_t i) { withMenuUndo(module, "change switching", [=]() { module->arrive = int(i); }); }));
		menu->addChild(new MenuSeparator);
		bool any = false;
		for (int i = 0; i < kReelsSlots; i++) {
			const ReelsFiles::Entry e = module->files.entry(i);
			const bool empty = e.state == ReelsFiles::EMPTY;
			any |= !empty;
			menu->addChild(createSubmenuItem(string::f("Slot %d", i + 1), empty ? "" : ReelsDisplay::title(e.path), [=](Menu* sub) {
				sub->addChild(createMenuItem("Play", "", [=]() { module->clicked = i; }, empty));
				sub->addChild(createMenuItem("Load...", "", [=]() { module->dialogRequest = i; }));
				sub->addChild(createMenuItem("Reload", "", [=]() { module->files.set(i, module->files.entry(i).path); }, empty));
				sub->addChild(createMenuItem("Clear", "", [=]() { module->setSlot(i, ""); }, empty));
			}));
		}
		menu->addChild(createMenuItem("Load folder...", "", [=]() { module->dialogRequest = int(Reels::FOLDER_DIALOG); }));
		menu->addChild(createMenuItem("Clear all slots", "", [=]() {
			for (int i = 0; i < kReelsSlots; i++)
				if (module->files.entry(i).state != ReelsFiles::EMPTY)
					module->setSlot(i, "");
		}, !any));
	}
};

Model* modelReels = createModel<Reels, ReelsWidget>("Reels");
