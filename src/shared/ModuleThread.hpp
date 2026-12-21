// MetaModule: a module's background work, run about every 0.5 ms until stop().
// Unlike a bare AsyncThread, stop() waits for a pass under way, so a
// destructor that calls it first can then free what the pass uses.
#pragma once
#ifdef METAMODULE

#include "shared/PassGate.hpp"
#include "threads/async_thread.hh"

#include <utility>

class ModuleThread {
public:
	ModuleThread(CoreProcessor* module, Callback&& work)
		: work(std::move(work)), gate(PassGate::acquire()), thread(module, [g = gate]() {
			if (g)
				g->run();
		}) {}
	~ModuleThread() {
		stop();
		if (gate)
			gate->release();
	}
	ModuleThread(const ModuleThread&) = delete;
	ModuleThread& operator=(const ModuleThread&) = delete;

	void start() {
		if (!gate)
			return;
		gate->open(this, [](void* self) { ((ModuleThread*) self)->work(); });
		thread.start();
	}

	// Call first in the module's destructor
	void stop() {
		thread.stop();
		if (gate)
			gate->close();
	}

private:
	Callback work;
	PassGate* gate;
	MetaModule::AsyncThread thread;
};

#endif
