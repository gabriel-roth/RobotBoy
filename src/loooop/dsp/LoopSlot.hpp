#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

// The audio that Reels and a looper share, apart from Rack so the tests can
// reach it.
namespace loooop {

// Memory with several owners on several threads. Whoever holds a reference can
// use it. The last release only puts it on a list, since that may happen on the
// audio thread; sweep(), called from any other thread, frees what's on it.
class SharedBlock {
public:
	void hold() { refs_.fetch_add(1, std::memory_order_relaxed); }
	void release() {
		if (refs_.fetch_sub(1, std::memory_order_acq_rel) != 1)
			return;
		SharedBlock* top = dead().load(std::memory_order_relaxed);
		do
			next_ = top;
		while (!dead().compare_exchange_weak(top, this, std::memory_order_release, std::memory_order_relaxed));
	}
	static void sweep() {
		if (!dead().load(std::memory_order_relaxed))
			return;
		SharedBlock* b = dead().exchange(nullptr, std::memory_order_acquire);
		while (b) {
			SharedBlock* next = b->next_;
			delete b;
			b = next;
		}
	}

protected:
	SharedBlock() = default;   // starts with one reference, its maker's
	virtual ~SharedBlock() = default;
	SharedBlock(const SharedBlock&) = delete;
	SharedBlock& operator=(const SharedBlock&) = delete;

private:
	static std::atomic<SharedBlock*>& dead() {
		static std::atomic<SharedBlock*> list{nullptr};
		return list;
	}
	std::atomic<int> refs_{1};
	SharedBlock* next_ = nullptr;
};

// The highest and lowest sample in each of a loop's columns, for drawing it.
// 127 is the loop's peak.
struct LoopOutline {
	static constexpr int kColumns = 1024;
	struct Column { int8_t lo[2], hi[2]; };
	std::array<Column, kColumns> columns{};
	float peak = 0.f;   // engine units (1 is 5 V)
};

// A loop to play: 16-bit frames and the level they were scaled by. Never
// changes once a looper has it.
class LoopSlot : public SharedBlock {
public:
	// nullptr when there's no memory, or when all the slots together would
	// take more than `limit` bytes.
	static LoopSlot* make(std::size_t frames, int channels, std::size_t limit) {
		const std::size_t samples = frames * channels, bytes = samples * sizeof(int16_t);
		std::size_t used = bytesUsed().load(std::memory_order_relaxed);
		do
			if (frames == 0 || bytes > limit || used > limit - bytes)
				return nullptr;
		while (!bytesUsed().compare_exchange_weak(used, used + bytes, std::memory_order_relaxed));
		LoopSlot* slot = nullptr;
		try {
			slot = new LoopSlot;
			slot->samples.reset(new int16_t[samples]);
		}
		catch (std::bad_alloc&) {
			bytesUsed().fetch_sub(bytes, std::memory_order_relaxed);
			if (slot)
				slot->release();
			return nullptr;
		}
		slot->bytes_ = bytes;
		slot->length = frames;
		slot->channels = channels;
		return slot;
	}
	// What every slot in the plugin takes together
	static std::atomic<std::size_t>& bytesUsed() {
		static std::atomic<std::size_t> n{0};
		return n;
	}

	std::unique_ptr<int16_t[]> samples;   // interleaved
	std::size_t length = 0;               // frames
	int channels = 2;
	float scale = 1.f / 32767.f;          // engine units per step
	LoopOutline outline;

	uint32_t id = nextId();               // never 0
	// For Reels
	uint32_t generation = 0;              // the request that loaded it
	uint32_t takeVersion = 0;             // the recording it's a copy of, or 0
	bool keepPosition = false;            // replaces the same audio

private:
	~LoopSlot() override { bytesUsed().fetch_sub(bytes_, std::memory_order_relaxed); }
	static uint32_t nextId() {
		static std::atomic<uint32_t> last{0};
		uint32_t n;
		do
			n = last.fetch_add(1, std::memory_order_relaxed) + 1;
		while (n == 0 || n == ~0u);
		return n;
	}
	std::size_t bytes_ = 0;
};

// Room for a copy of a looper's recording, which the looper fills a little at
// a time (LoopEngine::copyTake).
class LoopTake : public SharedBlock {
public:
	enum State { WAITING, DONE, FAILED };

	static LoopTake* make(std::size_t frames) {
		LoopTake* take = nullptr;
		try {
			take = new LoopTake;
			take->samples.reset(new float[frames * 2]);
		}
		catch (std::bad_alloc&) {
			if (take)
				take->release();
			return nullptr;
		}
		take->capacity = frames;
		return take;
	}

	std::unique_ptr<float[]> samples;   // interleaved stereo
	std::size_t capacity = 0;           // frames
	std::size_t length = 0;             // set, with version, before DONE
	uint32_t version = 0;               // LoopEngine::takeVersion() when it was copied
	std::atomic<int> state{WAITING};    // the looper sets it once, when it's finished with it
};

} // namespace loooop
