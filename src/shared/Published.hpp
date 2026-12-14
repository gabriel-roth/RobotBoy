// A seqlock for values one thread writes and others read whole (Mockingbird's
// snapshot, Descartes's pattern preview for Calque).
#pragma once

#include <atomic>
#include <cstdint>
#ifndef METAMODULE
#include <thread>
#endif

// Gives a spinning thread's core away where there are threads to give it to
static inline void spinYield() {
#ifndef METAMODULE
	std::this_thread::yield();
#endif
}

// A value one thread writes and others read whole: readers retry while a
// write is under way.
template <typename T>
struct Published {
	std::atomic<uint32_t> version{0};
	T data;

	// Writer only: write data between begin() and end()
	void begin() {
		version.store(version.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
	}
	void end() {
		version.store(version.load(std::memory_order_relaxed) + 1, std::memory_order_release);
	}
	// False when every try met a write in progress
	bool read(T& out) const {
		for (int tries = 0; tries < 1000; tries++) {
			uint32_t v0 = version.load(std::memory_order_acquire);
			if (v0 & 1) {
				spinYield();
				continue;
			}
			out = data;
			std::atomic_thread_fence(std::memory_order_acquire);
			if (version.load(std::memory_order_relaxed) == v0)
				return true;
		}
		return false;
	}
};
