// WAV files to Reels' slots, and recordings to files
#include "../../src/loooop/SlotFiles.hpp"
#include <cmath>
#include <cstdio>
#include <functional>
#include <filesystem>
#include <unistd.h>

using namespace loooop;

static int failures = 0;
static void check(bool ok, const std::string& name) {
	std::printf("%s %s\n", ok ? "ok:  " : "FAIL:", name.c_str());
	failures += !ok;
}
static std::string dir;
static constexpr size_t kLimit = 200000000;

using Bytes = std::vector<uint8_t>;
static void put(Bytes& b, uint64_t v, int n) {
	for (int i = 0; i < n; i++)
		b.push_back(v >> (8 * i) & 255);
}
static void tag(Bytes& b, const char* t) { b.insert(b.end(), t, t + 4); }

struct Spec {
	int format = 1, bits = 16, channels = 2, rate = 48000;
	size_t frames = 1000;
	std::function<double(size_t, int)> f = [](size_t i, int ch) { return (ch ? -0.5 : 0.5) * std::sin(i * 0.05); };
	bool extensible = false, junk = false;
	int64_t claim = -1;   // the data chunk's size, if not the true one
	float peak = 0.f;     // a PEAK chunk, if not 0
};
static Bytes wav(const Spec& s) {
	Bytes b;
	const int bytes = (s.bits + 7) / 8;
	tag(b, "RIFF"); put(b, 0, 4); tag(b, "WAVE");
	if (s.junk) { tag(b, "JUNK"); put(b, 5, 4); put(b, 0, 6); }   // odd size: padded
	tag(b, "fmt "); put(b, s.extensible ? 40 : 16, 4);
	put(b, s.extensible ? 0xfffe : s.format, 2); put(b, s.channels, 2); put(b, s.rate, 4);
	put(b, s.rate * s.channels * bytes, 4); put(b, s.channels * bytes, 2); put(b, s.bits, 2);
	if (s.extensible) { put(b, 22, 2); put(b, s.bits, 2); put(b, 3, 4); put(b, s.format, 2); put(b, 0, 7); put(b, 0, 7); }
	if (s.peak != 0.f) {
		uint32_t v; std::memcpy(&v, &s.peak, 4);
		tag(b, "PEAK"); put(b, 8 + 8 * s.channels, 4); put(b, 1, 4); put(b, 0, 4);
		for (int i = 0; i < s.channels; i++) { put(b, v, 4); put(b, 0, 4); }
	}
	tag(b, "data"); put(b, s.claim >= 0 ? uint64_t(s.claim) : s.frames * s.channels * bytes, 4);
	for (size_t i = 0; i < s.frames; i++)
		for (int ch = 0; ch < s.channels; ch++) {
			const double v = s.f(i, ch);
			if (s.format == 3 && bytes == 4) { float x = float(v); uint32_t u; std::memcpy(&u, &x, 4); put(b, u, 4); }
			else if (s.format == 3) { uint64_t u; std::memcpy(&u, &v, 8); put(b, u, 8); }
			else {
				const double full = std::ldexp(1.0, s.bits - 1);
				int64_t q = std::llround(std::fmin(std::fmax(v * full, -full), full - 1));
				put(b, uint64_t(bytes == 1 ? q + 128 : q), bytes);
			}
		}
	if (s.junk) { tag(b, "LIST"); put(b, 400, 4); for (int i = 0; i < 400; i++) b.push_back(99); }
	return b;
}
static std::string save(const Bytes& b) {
	const std::string path = dir + "/t.wav";
	FILE* f = std::fopen(path.c_str(), "wb");
	std::fwrite(b.data(), 1, b.size(), f);
	std::fclose(f);
	return path;
}
static LoopSlot* load(const std::string& path, double rate = 48000, SlotLoader::Error* error = nullptr, size_t limit = kLimit) {
	SlotLoader l;
	l.begin(path, rate, limit);
	Step s;
	int steps = 0;
	while ((s = l.step()) == Step::More)
		if (++steps > 1000000) { check(false, "loading ends"); break; }
	if (error)
		*error = l.error();
	return s == Step::Done ? l.take() : nullptr;
}
static float at(const LoopSlot* s, size_t i, int ch) { return s->samples[i * s->channels + (s->channels == 2 ? ch : 0)] * s->scale; }
static double worst(const LoopSlot* s, const std::function<double(size_t, int)>& f, size_t from, size_t to) {
	double w = 0;
	for (size_t i = from; i < to; i++)
		for (int ch = 0; ch < s->channels; ch++)
			w = std::fmax(w, std::fabs(at(s, i, ch) - f(i, ch)));
	return w;
}

static void formats() {
	struct { int format, bits; double error; } kinds[] = {{1, 8, 0.008}, {1, 16, 4e-5}, {1, 24, 4e-5}, {1, 32, 4e-5}, {3, 32, 3e-5}, {3, 64, 3e-5}};
	for (auto k : kinds)
		for (int channels : {1, 2, 6})
			for (bool extra : {false, true}) {
				Spec s;
				s.format = k.format; s.bits = k.bits; s.channels = channels; s.extensible = s.junk = extra; s.frames = 20011;
				LoopSlot* slot = load(save(wav(s)));
				const bool ok = slot && slot->length == s.frames && slot->channels == std::min(channels, 2)
					&& worst(slot, s.f, 0, s.frames) < k.error;
				if (!ok || (channels == 2 && !extra))
					check(ok, std::to_string(k.bits) + (k.format == 3 ? "-bit float" : "-bit PCM") + ", every channel count");
				if (slot) slot->release();
			}
	Spec s;
	s.f = [](size_t i, int ch) { return (int(i * 7919 + ch * 31) % 65536 - 32768) / 32768.0; };
	s.frames = 30000;
	LoopSlot* slot = load(save(wav(s)));
	check(worst(slot, s.f, 0, s.frames) == 0.0, "16-bit files load exactly");
	slot->release();
}

static void levels() {
	auto loud = [](double a) { return [a](size_t i, int ch) { return a * std::sin(i * 0.05 + ch); }; };
	for (float note : {0.f, 3.f, 0.5f, 1e30f})
		for (double a : {3.0, 0.01}) {
			Spec s;
			s.format = 3; s.bits = 32; s.frames = 9000; s.f = loud(a); s.peak = note;
			LoopSlot* slot = load(save(wav(s)));
			const bool honest = note == 0.f || (note == 3.f && a == 3.0) || (note == 0.5f && a == 3.0);
			if (honest)
				check(worst(slot, s.f, 0, s.frames) < a * 3e-5, "float at " + std::to_string(a) + ", peak noted as " + std::to_string(note));
			else
				check(slot && std::isfinite(slot->scale), "a wrong note of the peak loads");
			slot->release();
		}
	Spec s;
	s.format = 3; s.bits = 32;
	s.f = [](size_t i, int) { return i == 5 ? NAN : i == 6 ? INFINITY : 0.5; };
	LoopSlot* slot = load(save(wav(s)));
	check(at(slot, 5, 0) == 0.f && at(slot, 6, 0) == 0.f && std::fabs(at(slot, 7, 0) - 0.5f) < 1e-4f, "NaN and infinity load as silence");
	slot->release();
	s.f = [](size_t, int) { return 0.0; };
	slot = load(save(wav(s)));
	check(slot && at(slot, 3, 0) == 0.f && slot->outline.peak == 0.f, "a silent file is fine");
	slot->release();
}

static void broken() {
	auto error = [](const Bytes& b) { SlotLoader::Error e; LoopSlot* s = load(save(b), 48000, &e); if (s) { s->release(); return SlotLoader::NONE; } return e; };
	Spec s;
	const Bytes good = wav(s);
	SlotLoader::Error e;
	load(dir + "/nothing.wav", 48000, &e);
	check(e == SlotLoader::CANT_OPEN, "no file");
	load(dir, 48000, &e);
	check(e != SlotLoader::NONE, "a folder");
	check(error({}) == SlotLoader::NOT_WAV && error(Bytes(5000, 7)) == SlotLoader::NOT_WAV, "not a WAV");
	Spec z; z.frames = 0;
	check(error(wav(z)) == SlotLoader::EMPTY, "no audio in it");
	Spec odd; odd.format = 2;
	check(error(wav(odd)) == SlotLoader::UNSUPPORTED, "compressed");
	Spec none; none.channels = 0;
	check(error(wav(none)) != SlotLoader::NONE, "no channels");
	for (int64_t claim : {int64_t(0), int64_t(0xffffffff), int64_t(5000000)}) {
		s.claim = claim;
		LoopSlot* slot = load(save(wav(s)));
		check(slot && slot->length == s.frames, "a recording cut off, its size left at " + std::to_string(claim));
		if (slot) slot->release();
	}
	// Any file, cut short or scrambled, loads or doesn't, and never crashes
	Spec f; f.format = 3; f.bits = 32; f.peak = 0.5f; f.junk = true; f.frames = 300;
	const Bytes whole = wav(f);
	uint32_t rng = 1;
	auto next = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
	int loaded = 0;
	for (size_t n = 0; n < 200; n++) loaded += error(Bytes(whole.begin(), whole.begin() + n)) == SlotLoader::NONE;
	for (int i = 0; i < 3000; i++) {
		Bytes b = whole;
		for (int k = 0; k < 3; k++) b[next() % 140] = uint8_t(next());
		loaded += error(b) == SlotLoader::NONE;
	}
	check(loaded > 0, "3,200 damaged files, " + std::to_string(loaded) + " of them playable");
	load(save(good), 48000, &e, 3999);
	check(e == SlotLoader::NO_ROOM, "a file over the limit is refused");
	SharedBlock::sweep();
	check(LoopSlot::bytesUsed() == 0, "nothing is left behind by any of them");
}

static void resampling() {
	for (auto [from, to] : {std::pair(44100, 48000), {96000, 48000}, {48000, 44100}, {22050, 48000}, {192000, 44100}, {8000, 96000}}) {
		const double limit = std::min(from, to) * 0.42;
		double error = 0;
		bool length = true;
		for (double hz : {100.0, 0.5 * limit, limit}) {
			Spec s;
			s.rate = from; s.frames = size_t(from / 3); s.format = 3; s.bits = 32; s.peak = 0.5f;
			s.f = [&](size_t i, int ch) { return 0.5 * std::sin(2 * M_PI * hz * i / from + ch); };
			LoopSlot* slot = load(save(wav(s)), to);
			length &= slot->length == size_t(std::lround(double(s.frames) * to / from));
			const double w = worst(slot, [&](size_t i, int ch) { return 0.5 * std::sin(2 * M_PI * hz * i / to + ch); }, 400, slot->length - 400);
			error = std::fmax(error, w);
			slot->release();
		}
		check(length && error < 0.5 * 3e-3, std::to_string(from) + " to " + std::to_string(to) + ": error " + std::to_string(20 * std::log10(error / 0.5)) + " dB up to " + std::to_string(int(limit)) + " Hz");
	}
	Spec s;
	s.rate = 96000; s.frames = 32000; s.f = [](size_t i, int) { return 0.5 * std::sin(2 * M_PI * 30000.0 * i / 96000); };
	LoopSlot* slot = load(save(wav(s)), 48000);
	check(worst(slot, [](size_t, int) { return 0.0; }, 400, slot->length - 400) < 3e-4, "nothing folds back from above the new range");
	slot->release();
	for (size_t frames : {1, 2, 63, 4096, 4097}) {
		s.frames = frames; s.rate = 44100; s.f = [](size_t, int) { return 0.25; };
		slot = load(save(wav(s)), 48000);
		check(slot && worst(slot, s.f, 0, slot->length) < 1e-3, "a file of " + std::to_string(frames) + " frames is level to its ends");
		if (slot) slot->release();
	}
}

static void outlines() {
	for (size_t frames : {1, 700, 1024, 5000, 200000}) {
		Spec s;
		s.frames = frames; s.f = [&](size_t i, int ch) { return (ch ? 0.25 : 0.5) * double(i + 1) / frames; };
		LoopSlot* slot = load(save(wav(s)));
		const auto& o = slot->outline;
		bool ok = std::fabs(o.peak - 0.5f) < 1e-3f && o.columns[1023].hi[0] == 127 && std::abs(o.columns[1023].hi[1] - 64) <= 1;
		for (int c = 0; c < 1024; c++) {
			const double want = 127.0 * (uint64_t(c) * frames / 1024 + 1) / frames;
			ok &= std::fabs(o.columns[c].lo[0] - want) <= 1.0;
		}
		check(ok, "the outline of " + std::to_string(frames) + " frames");
		slot->release();
	}
}

static void saving() {
	LoopTake* t = LoopTake::make(50000);
	t->length = 47000;
	t->version = 7;
	for (size_t i = 0; i < 2 * t->length; i++)
		t->samples[i] = 1.7f * std::sin(i * 0.013f);
	t->hold();
	TakeSaver saver;
	saver.begin(t);
	while (saver.peakStep() == Step::More) {}
	const std::string path = dir + "/saved.wav";
	check(saver.openFile(path, 44100.0), "the file opens");
	Step s;
	while ((s = saver.fileStep()) == Step::More) {}
	check(s == Step::Done, "and is written");
	WavReader r;
	std::vector<float> back(2 * t->length);
	check(r.open(path) == WavError::None && r.rate == 44100 && r.frames == t->length && r.isFloat, "it reads back");
	check(r.read(back.data(), t->length) == t->length && std::equal(back.begin(), back.end(), t->samples.get()), "exactly");
	check(std::fabs(r.peak - 1.7f) < 1e-4f, "with its peak");
	check(saver.openSlot(kLimit), "a slot too");
	while (saver.slotStep() == Step::More) {}
	LoopSlot* slot = saver.takeSlot();
	LoopSlot* again = load(path, 44100);
	bool same = slot->length == again->length && slot->scale == again->scale;
	for (size_t i = 0; i < 2 * slot->length && same; i++)
		same = slot->samples[i] == again->samples[i];
	check(same && worst(slot, [&](size_t i, int ch) { return t->samples[2 * i + ch]; }, 0, slot->length) < 6e-5, "the same as loading the file, and right");
	slot->release();
	again->release();
	check(!saver.openSlot(1000), "no room for the slot");
	check(!saver.openFile(dir + "/none/x.wav", 48000), "no folder to write to");
	saver.cancel();
	t->release();
	SharedBlock::sweep();
	check(LoopSlot::bytesUsed() == 0, "nothing left behind");
}

int main() {
	char name[] = "/tmp/reels-test-XXXXXX";
	dir = mkdtemp(name);
	formats();
	levels();
	broken();
	resampling();
	outlines();
	saving();
	std::filesystem::remove_all(dir);
	std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures != 0;
}
