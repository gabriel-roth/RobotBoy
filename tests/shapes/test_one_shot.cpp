// OneShot tests: the count of shots, which the random values go by.
#include "shapes/OneShot.hpp"
#include <cassert>
#include <cstdio>

using namespace shapes;

int main() {
	OneShot s;
	auto step = [&](bool on, double t, bool reset, bool wrapped) { return s.process(on, IdleOutput::Zero, t, reset, wrapped); };

	step(false, 0.0, true, false);
	step(false, 0.0, true, false);
	assert(s.count() == 0);  // off, every reset replays the same sequence

	step(true, 0.5, false, false);
	assert(s.count() == 0);
	for (int shot = 1; shot <= 3; shot++) {
		step(true, 0.0, true, false);
		assert(s.count() == shot);  // on, each reset is a new shot
		step(true, 0.5, false, false);
		assert(step(true, 1.0, false, true).ended);
		step(true, 1.5, false, false);
		assert(s.count() == shot);  // held through its end
	}
	step(true, 0.0, true, false);
	step(true, 0.0, true, false);
	assert(s.count() == 5);  // also one that cuts the last short

	step(false, 0.0, true, false);
	assert(s.count() == 0);

	std::printf("test_one_shot: ok\n");
	return 0;
}
