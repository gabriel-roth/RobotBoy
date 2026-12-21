// Keeps a module's background pass from outliving the module. MetaModule runs
// AsyncThreads on one core while another may destroy the module, and
// AsyncThread::stop() doesn't wait for a pass that has already begun, so the
// pass would go on in freed memory.
//
// The thread's callback holds only a gate, which is never freed. close()
// shuts out new passes and waits for the running one.
#pragma once

#include <atomic>

struct PassGate {
	// As many as the firmware has async tasks
	static constexpr int kMaxGates = 64;

	// Lets passes through: each calls pass(owner)
	void open(void* newOwner, void (*newPass)(void*)) {
		pass = newPass;
		owner.store(newOwner);
	}

	// Once this returns, no pass is using the owner and none will.
	// Not to be called from the pass itself.
	void close() {
		owner.store(nullptr);
		while (running.load()) {
		}
	}

	// The background thread's callback
	void run() {
		// Announced before looking at owner, and close() clears owner before
		// looking here (all sequentially consistent): one always sees the other
		if (running.exchange(true))
			return;
		struct Done {
			std::atomic<bool>& flag;
			~Done() {
				flag.store(false);
			}
		} done{running};
		if (void* o = owner.load())
			pass(o);
	}

	// A gate from the pool; nullptr when they're all in use
	static PassGate* acquire() {
		static PassGate gates[kMaxGates];
		for (PassGate& g : gates)
			if (!g.taken.exchange(true))
				return &g;
		return nullptr;
	}
	void release() {
		close();
		taken.store(false);
	}

private:
	std::atomic<void*> owner{nullptr};
	void (*pass)(void*) = nullptr;
	std::atomic<bool> running{false};
	std::atomic<bool> taken{false};
};
