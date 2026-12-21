// A module's background pass must not outlive the module: PassGate's close()
// waits for a running pass, and a pass that starts later does nothing.
#include "shared/PassGate.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void bump(void* p) {
	++*(int*) p;
}

static std::atomic<bool> entered{false}, leave{false}, left{false};
static void slowPass(void*) {
	entered = true;
	while (!leave)
		std::this_thread::yield();
	left = true;
}

// A stand-in for a module: its pass works on heap memory it owns
struct Owner {
	std::vector<int> data = std::vector<int>(64, 7);
	std::atomic<bool> alive{true};
};
static std::atomic<int> deadPasses{0}, passes{0};
static void useOwner(void* p) {
	Owner* o = (Owner*) p;
	for (int k = 0; k < 20; k++) {
		if (!o->alive)
			deadPasses++;
		for (int& v : o->data)
			v++;
	}
	passes++;
}

int main() {
	{
		int n = 0;
		PassGate gate;
		gate.run();
		CHECK(n == 0);
		gate.open(&n, bump);
		gate.run();
		gate.run();
		CHECK(n == 2);
		gate.close();
		gate.run();
		CHECK(n == 2);
	}
	{
		// close() returns only once the running pass has
		PassGate gate;
		gate.open(&gate, slowPass);
		std::thread runner([&]() { gate.run(); });
		while (!entered)
			std::this_thread::yield();
		std::atomic<bool> closed{false};
		std::thread closer([&]() { gate.close(); closed = true; });
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		CHECK(!closed);
		leave = true;
		closer.join();
		CHECK(left);
		runner.join();
	}
	{
		// A pass that throws still counts as finished
		PassGate gate;
		gate.open(&gate, [](void*) { throw std::runtime_error("x"); });
		try { gate.run(); } catch (std::exception&) {}
		gate.close();
	}
	{
		// The pool: distinct gates, reused once released, null when all are out
		std::vector<PassGate*> all;
		while (PassGate* g = PassGate::acquire())
			all.push_back(g);
		CHECK((int) all.size() == PassGate::kMaxGates);
		all.back()->release();
		CHECK(PassGate::acquire() == all.back());
		for (PassGate* g : all)
			g->release();
	}
	{
		// Owners made and destroyed while another thread keeps running passes
		PassGate* gate = PassGate::acquire();
		std::atomic<bool> stop{false};
		std::thread runner([&]() {
			while (!stop)
				gate->run();
		});
		for (int i = 0; i < 20000 || passes < 100; i++) {
			auto o = std::make_unique<Owner>();
			gate->open(o.get(), useOwner);
			if (i % 3 == 0)
				std::this_thread::yield();
			gate->close();
			o->alive = false;
		}
		stop = true;
		runner.join();
		gate->release();
		CHECK(deadPasses == 0);
	}
	if (!failures)
		std::printf("test_pass_gate: all passed\n");
	return failures != 0;
}
