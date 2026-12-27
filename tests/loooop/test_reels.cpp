// Reels and a looper together: choosing slots, recording over them, saving
#include "../../src/loooop/ReelsFiles.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <unistd.h>

using namespace loooop;
namespace fs = std::filesystem;

static int failures = 0;
static void check(bool ok, const std::string& name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name.c_str());
	failures += !ok;
}
static std::string dir;

// A file that holds `level` throughout
static std::string file(const std::string& name, float level, size_t frames = 4800, int rate = 48000) {
	const std::string path = dir + "/" + name;
	fs::create_directories(fs::path(path).parent_path());
	WavWriter w;
	std::vector<float> v(2 * frames, level);
	w.open(path, rate, uint32_t(frames), std::fabs(level));
	w.write(v.data(), frames);
	w.close();
	return path;
}

struct Rig {
	LoopEngine engine{1};
	ReelsServer server;
	ReelsLink link;
	SlotBoard board;
	ReelsDeck deck{board};
	std::string said;
	std::vector<std::string> spare;   // for `elsewhere`
	ReelsFiles files;
	LoopEngine::Arrive arrive = LoopEngine::Arrive::Restart;
	bool attached = true;
	std::array<LoopEngine::HeadOut, 4> out{};

	explicit Rig(size_t limit = 100000000) : files(board, limit, {
		[] { fs::create_directories(dir + "/saves"); return dir + "/saves"; },
		[](const std::string& d) {
			std::vector<std::string> n;
			std::error_code e;
			for (auto& f : fs::directory_iterator(d, e)) n.push_back(f.path().filename().string());
			return n;
		},
		[this](const std::string&) { return spare; },
		[this](const std::string& s) { said = s; },
		[](const std::string& p) { fs::remove(p); }}) {
		engine.reset(48000.f, 10.f);
		files.setRate(48000.f);
	}
	void block(float in = 0.f) {
		server.serve(engine, attached ? &link : nullptr);
		engine.setSmoothJumps(server.active());
		for (int i = 0; i < 32; i++)
			engine.process(in, in, out);
		deck.update(link, attached, arrive);
	}
	void run(int blocks = 40, float in = 0.f) {
		while (blocks--)
			block(in);
	}
	void work(int most = 100000) {
		while (files.step() && most--) {}
	}
	// Both, till everything has settled
	void settle() {
		for (int i = 0; i < 300; i++) {
			work(200);
			run(4);
		}
	}
	void record(float level, int blocks = 100) {
		engine.toggleRecord();
		run(blocks, level);
		engine.toggleRecord();
		run(20);
	}
	float now() const { return out[0].l; }
	bool plays(float level) const { return std::fabs(now() - level) < 2e-3f; }
	int current() const { return board.current; }
};

static void choosing() {
	Rig r;
	for (int i : {0, 2, 5})
		r.files.set(i, file("c" + std::to_string(i) + ".wav", 0.1f * (i + 1)));
	r.record(0.9f);
	r.settle();
	check(r.plays(0.9f) && r.current() == -1, "loading changes nothing");
	r.deck.step(1); r.run();
	check(r.plays(0.1f) && r.current() == 0, "NEXT from TAKE is the first slot");
	r.deck.step(1); r.run();
	check(r.plays(0.3f) && r.current() == 2, "NEXT skips empty slots");
	r.deck.step(1); r.deck.step(1); r.run();
	check(r.plays(0.1f), "and wraps, two presses at once counting twice");
	r.deck.step(-1); r.run();
	check(r.plays(0.6f), "PREV wraps the other way");
	r.deck.live(); r.run();
	check(r.plays(0.9f) && r.current() == -1, "TAKE");
	r.deck.step(-1); r.run();
	check(r.plays(0.6f), "PREV from TAKE is the last");
	bool moved = true;
	uint32_t rng = 7;
	int seen = 0;
	for (int i = 0; i < 60; i++) {
		const int was = r.current();
		r.deck.shuffle(rng = rng * 1664525u + 1013904223u);
		r.run(2);
		moved &= r.current() != was;
		seen |= 1 << r.current();
	}
	check(moved && seen == 0b100101, "RANDOM never repeats, and gets to every slot");
	r.deck.select(1); r.run();
	check(r.current() != 1, "an empty slot can't be chosen");
	r.deck.select(2); r.run(); r.deck.empty(); r.settle();
	check(r.current() == 5 && r.plays(0.6f) && r.files.entry(2).state == ReelsFiles::EMPTY && fs::exists(dir + "/c2.wav"), "CLEAR empties the slot, keeps the file, and moves on");
	r.files.set(5, ""); r.settle();
	check(r.current() == -1 && r.plays(0.9f), "emptying the one that's playing goes to TAKE");
	r.deck.step(1); r.run(); r.deck.empty(); r.settle();
	check(r.current() == -1 && r.plays(0.9f), "so does clearing the last");
	r.deck.step(1); r.settle();
	check(r.said == "NO FILES LOADED", "then there are no more");
}

static void selecting() {
	check(countSlots(0b100101) == 3 && nthSlot(0b100101, 0) == 0 && nthSlot(0b100101, 1) == 2 && nthSlot(0b100101, 2) == 5, "SELECT counts only the slots with files");
	check(nthSlot(0b100101, 3) == -1 && nthSlot(0, 0) == -1, "and there's nothing past them");
	check(slotAt(0b100101, 0.f) == 0.f && slotAt(0b100101, 0.5f) == 1.f && slotAt(0b100101, 1.f) == 2.f, "a full turn covers them");
	check(slotAt(0, 1.f) == 0.f && slotAt(0b100, 1.f) == 0.f, "none or one: there's nowhere to turn to");
	Rig r;
	for (int i : {1, 6})
		r.files.set(i, file("s" + std::to_string(i) + ".wav", 0.1f));
	r.run();
	check(r.board.filled == 0b1000010u && r.board.loaded == 0u, "files on their way count");
	bool steady = true;
	for (int i = 0; i < 300; i++) {
		r.work(1);
		r.run(1);
		steady &= r.board.filled == 0b1000010u;
	}
	r.settle();
	check(steady && r.board.loaded == 0b1000010u, "and go on counting as they arrive");
	r.files.set(1, ""); r.settle();
	check(r.board.filled == 0b1000000u, "an emptied slot doesn't");
}

static void loading() {
	Rig r;
	r.record(0.9f);
	r.files.set(3, file("l3.wav", 0.4f));
	r.deck.select(3); r.run();
	check(r.current() == 3 && r.plays(0.9f), "a slot that's loading: the old loop plays on");
	r.settle();
	check(r.plays(0.4f), "until it's ready");
	r.files.set(3, file("l3b.wav", 0.5f)); r.run();
	check(r.plays(0.4f), "a new file for the slot playing: the same");
	r.settle();
	check(r.plays(0.5f) && r.current() == 3, "until that's ready");
	r.files.set(3, dir + "/gone.wav"); r.settle();
	check(r.files.entry(3).state == ReelsFiles::MISSING && r.said == "NOT FOUND: gone.wav" && r.current() == -1, "a missing file is named, and TAKE plays");
	r.spare = {dir + "/nor/this.wav", dir + "/l3.wav"};
	r.files.set(3, dir + "/gone.wav"); r.settle();
	check(r.files.entry(3).state == ReelsFiles::READY && r.files.entry(3).path == dir + "/l3.wav", "unless it turns up elsewhere");
	r.files.set(4, file("l4.wav", 0.2f)); r.deck.select(4); r.run(3);
	r.engine.toggleRecord(); r.run(20); r.engine.toggleRecord(); r.settle();
	check(r.current() == -1, "recording calls off a slot that hasn't loaded yet");
	r.engine.clear(); r.settle();

	r.files.setRate(96000.f);
	r.engine.setSampleRate(96000.f);
	r.deck.select(4); r.run(); r.settle();
	check(r.files.entry(4).state == ReelsFiles::READY && r.engine.loopLength() == 9600 && r.plays(0.2f), "a new sample rate loads them again");

}

static void folders() {
	Rig f;
	for (const char* n : {"b.wav", "A.wav", "d.WAV", "c.wav", "e.wav", "f.wav", "g.wav", "h.wav", "i.wav", "j.wav", ".hidden.wav", "notes.txt"})
		file(std::string("folder/") + n, 0.1f);
	f.files.set(1, dir + "/folder/c.wav");
	f.files.loadFolder(dir + "/folder"); f.settle();
	std::string got;
	for (int i = 0; i < 8; i++)
		got += fs::path(f.files.entry(i).path).stem().string();
	check(got == "Acbdefgh" && f.said == "2 FILES LEFT OUT", "a folder fills the empty slots by name: " + got);
	f.files.loadFolder(dir + "/nowhere"); f.settle();
	check(f.said == "NO WAV FILES THERE", "an empty folder");

}

static void limits() {   // plugin-wide, so on its own
	SharedBlock::sweep();
	Rig s(2 * 4 * 4800);
	for (int i = 0; i < 3; i++)
		s.files.set(i, file("s" + std::to_string(i) + ".wav", 0.1f));
	s.settle();
	check(s.files.entry(1).state == ReelsFiles::READY && s.files.entry(2).state == ReelsFiles::NO_ROOM && s.said == "NO ROOM: s2.wav", "a file that doesn't fit is refused by name");
	s.files.set(0, ""); s.settle();
	check(s.files.entry(2).state == ReelsFiles::READY, "and loads once there's room");
}

static void recording() {
	Rig r;
	r.files.set(0, file("r0.wav", 0.2f));
	r.files.set(1, file("long.wav", 0.3f, 48000 * 11));
	r.record(0.9f);
	r.deck.step(1); r.settle();
	r.engine.setWriteMode(LoopEngine::WriteMode::Add);
	r.engine.toggleRecord(); r.run(300, 0.1f);
	check(r.current() == -1 && r.engine.isRecording(), "Record on a slot goes to TAKE");
	r.deck.step(1); r.run(5);
	check(r.current() == 0 && r.board.switching && r.engine.isRecording(), "NEXT meanwhile waits");
	r.engine.toggleRecord(); r.run();
	check(r.plays(0.2f) && !r.board.switching, "for the overdub to end");
	r.deck.live(); r.run();
	check(r.now() > 0.25f && r.board.unsaved, "which is in TAKE, unsaved");
	r.deck.select(1); r.run(); r.engine.toggleRecord(); r.settle();
	check(!r.engine.isRecording() && r.said == "TOO LONG TO OVERDUB" && r.plays(0.3f), "a slot too long to overdub says so");
	r.engine.clear(); r.run();
	check(r.current() == -1 && !r.engine.hasLoop() && r.files.entry(0).state == ReelsFiles::READY, "Clear goes to TAKE and leaves the slots");
}

static void saving() {
	Rig r;
	r.deck.save(r.link); r.settle();
	check(r.said == "NOTHING TO SAVE", "nothing to save");
	r.files.set(0, file("v0.wav", 0.2f)); r.files.set(2, file("v2.wav", 0.4f));
	r.settle();
	r.engine.toggleRecord(); r.run(100, 0.7f);
	r.deck.save(r.link); r.run(10, 0.7f); r.work();
	check(r.board.saving && r.said != "SAVING", "SAVE waits for the recording to end");
	r.engine.toggleRecord();
	r.settle();
	check(r.said == "SAVED Loop 001.wav" && fs::exists(dir + "/saves/Loop 001.wav"), "then saves it");
	check(r.current() == 1 && r.plays(0.7f) && r.engine.takeLength() == 0 && !r.board.unsaved, "it's in the first empty slot, playing, and TAKE is empty");
	r.deck.step(1); r.run();
	check(r.plays(0.4f), "NEXT goes on from there");
	r.deck.live(); r.run(); r.record(0.6f); r.deck.save(r.link); r.run(3); r.work(3); r.run(30);
	r.deck.step(-1); r.run(3); r.settle();
	check(r.said == "SAVED Loop 002.wav" && r.current() == 2 && r.plays(0.4f) && r.engine.takeLength() == 0, "choosing another slot while it saves");
	check(r.files.entry(3).state == ReelsFiles::READY && r.files.entry(3).path == dir + "/saves/Loop 002.wav", "the next empty slot has it");

	for (int i = 0; i < 8; i++)
		r.files.set(i, dir + "/v0.wav");
	r.settle();
	r.deck.live(); r.run(); r.record(0.5f); r.deck.save(r.link); r.settle();
	check(r.said == "SLOTS FULL. SAVED Loop 003.wav" && r.current() == -1 && r.plays(0.5f) && !r.board.unsaved, "with no slot free it stays in TAKE, saved");
	r.deck.save(r.link); r.settle();
	check(r.said == "ALREADY SAVED", "and isn't saved twice");
	r.engine.toggleRecord(); r.run(20, 0.1f); r.engine.toggleRecord(); r.run();
	check(r.board.unsaved, "an overdub makes it unsaved again");

	Rig o;
	o.record(0.5f, 1000);
	o.deck.save(o.link); o.run(4); o.work(); o.run(4);
	o.engine.toggleRecord(); o.run(40, 0.1f); o.engine.toggleRecord(); o.settle();
	check(o.current() == 0 && o.engine.takeLength() == 0 && o.said == "SAVED Loop 004.wav", "an overdub while it's being copied is saved too");

	Rig a;
	a.record(0.5f, 200);
	a.deck.save(a.link); a.run(3); a.work(); a.run(500);
	for (int i = 0; i < 6; i++) a.files.step();   // copied, now writing
	a.engine.toggleRecord(); a.run(40, 0.1f); a.engine.toggleRecord(); a.settle();
	check(a.current() == -1 && a.board.unsaved && a.files.entry(0).state == ReelsFiles::READY, "one after that leaves the take in TAKE, unsaved, and the copy in its slot");

	Rig c;
	c.record(0.5f, 1000); c.deck.save(c.link); c.run(4); c.work(); c.run(4); c.engine.clear(); c.settle();
	check(!c.board.saving, "Clear calls it off");
}

static void moving() {
	Rig r;
	r.files.set(0, file("m0.wav", 0.2f));
	r.record(0.9f); r.settle(); r.deck.step(1); r.run();
	r.attached = false; r.run();
	check(r.plays(0.9f), "without Reels the looper plays its own recording");
	r.attached = true; r.run();
	check(r.plays(0.2f) && r.current() == 0, "and the slot again when it's back");

	Rig p;   // a patch opening
	p.files.set(0, dir + "/m0.wav"); p.files.set(4, file("m4.wav", 0.5f)); p.board.restore = 4;
	p.settle();
	check(p.current() == 4 && p.plays(0.5f), "a patch opens on its slot");
	p.board.restore = 6; p.run();
	check(p.current() == 4, "one that's empty changes nothing");

	LoopEngine e{1};   // outlives its Reels
	e.reset(48000.f, 1.f);
	{
		Rig q;
		q.files.set(0, dir + "/m0.wav"); q.settle();
		ReelsServer s;
		std::array<LoopEngine::HeadOut, 4> out;
		for (int i = 0; i < 400; i++) {
			s.serve(e, &q.link);
			e.process(0, 0, out);
			q.deck.update(q.link, true, LoopEngine::Arrive::Restart);
			if (i == 200) q.deck.step(1);
		}
	}
	SharedBlock::sweep();
	check(e.playingSlot() != 0 && std::fabs(e.process(0.f) - 0.2f) < 1e-3f, "a slot outlives its Reels while the looper plays it");
}

// Three threads at once, for ThreadSanitizer as much as for the result
static void together() {
	Rig r;
	std::atomic<bool> stop{false};
	std::thread worker([&] { while (!stop) if (!r.files.step()) std::this_thread::sleep_for(std::chrono::microseconds(200)); });
	std::thread audio([&] {
		uint32_t rng = 3;
		for (int i = 0; !stop; i++) {
			rng = rng * 1664525u + 1013904223u;
			switch (rng >> 24) {
				case 1: r.deck.step(1); break;
				case 2: r.deck.step(-1); break;
				case 3: r.deck.shuffle(rng); break;
				case 4: r.deck.save(r.link); break;
				case 5: r.deck.empty(); break;
				case 6: case 7: r.engine.toggleRecord(); break;
				case 8: r.deck.live(); break;
				case 9: r.engine.clear(); break;
				case 10: r.attached = !r.attached; break;
				case 11: r.arrive = LoopEngine::Arrive(rng >> 8 & 1); break;
			}
			r.block(0.1f);
			if (!std::isfinite(r.now())) { check(false, "finite"); break; }
		}
	});
	const std::string a = file("t0.wav", 0.2f), b = file("t1.wav", 0.3f, 30000, 44100);
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
	for (int i = 0; std::chrono::steady_clock::now() < end; i++) {
		r.files.set(i % 8, i % 5 == 4 ? "" : i % 2 ? a : b);
		if (i % 50 == 0) r.files.loadFolder(dir + "/folder");
		r.files.entry((i + 3) % 8);
		r.files.setRate(i % 200 < 100 ? 48000.f : 44100.f);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	stop = true;
	audio.join();
	worker.join();
	r.attached = true;
	r.settle();
	check(true, "all of it at once for four seconds");
}

// TAKE kept with the patch
static void keeping() {
	Rig r;
	r.files.set(3, file("k3.wav", 0.4f));
	r.board.restore = 3;
	r.files.restoreLive(file("live.wav", 0.7f, 9600));
	check(r.board.liveWaiting, "TAKE is on its way");
	r.settle();
	check(!r.board.liveWaiting && r.engine.takeLength() == 9600 && r.engine.takeOrigin() == r.board.liveId, "TAKE comes back");
	check(r.current() == 3 && r.plays(0.4f), "without leaving the patch's slot");
	check(r.board.unsaved, "and counts as unsaved");
	r.deck.live(); r.settle();
	check(r.plays(0.7f), "then it plays");
	r.engine.setSampleRate(44100.f); r.files.setRate(44100.f); r.settle();
	check(r.engine.takeLength() == 8820 && r.plays(0.7f), "a new sample rate loads it again");
	r.engine.clear(); r.settle();
	r.engine.setSampleRate(48000.f); r.files.setRate(48000.f); r.settle();
	check(r.engine.takeLength() == 0, "but not once it's cleared");
	r.record(0.2f);
	r.files.restoreLive(dir + "/live.wav"); r.settle();
	check(!r.board.liveWaiting && r.plays(0.2f), "and never over a recording");
	r.engine.clear(); r.settle();
	r.files.restoreLive(dir + "/gone.wav"); r.settle();
	check(!r.board.liveWaiting && r.engine.takeLength() == 0, "a missing file isn't waited for");
	Rig apart;
	apart.attached = false;
	apart.files.restoreLive(dir + "/live.wav"); apart.settle();
	check(apart.board.liveWaiting, "it waits for a looper");
	apart.attached = true; apart.settle();
	check(!apart.board.liveWaiting && apart.plays(0.7f), "and goes to it");
}

int main() {
	char name[] = "/tmp/reels-test-XXXXXX";
	dir = mkdtemp(name);
	choosing();
	selecting();
	loading();
	folders();
	limits();
	recording();
	saving();
	keeping();
	moving();
	together();
	SharedBlock::sweep();
	check(LoopSlot::bytesUsed() == 0, "nothing left behind");
	fs::remove_all(dir);
	std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures != 0;
}
