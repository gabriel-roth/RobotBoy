#pragma once
#include "../plugin.hpp"
#include "ExpanderLink.hpp"

// How a looper and its expanders find each other. A looper can have one on
// each side, or two in a row on the same side.
// dynamic_cast, not model ==: MetaModule SDK < 2.4 leaves model unset.
namespace loooop {

constexpr int kExpanderReach = 2;   // modules from the looper

inline Module* neighbor(Module* m, bool left) {
	return left ? m->leftExpander.module : m->rightExpander.module;
}

// The looper an expander works for: the one on its left, else on its right,
// directly or past another expander.
inline const LooperHost* findLooper(Module* self) {
	for (bool left : {true, false}) {
		Module* m = self;
		for (int i = 0; i < kExpanderReach; i++) {
			m = neighbor(m, left);
			if (!m)
				break;
			if (const LooperHost* host = dynamic_cast<const LooperHost*>(m))
				return host;
			if (!dynamic_cast<LooperExpander*>(m))
				break;
		}
	}
	return nullptr;
}

// A looper's record of the modules around it: the two next to it, and the one
// past each of those that is an expander.
struct ExpanderChain {
	Module* near[2] = {};
	Module* far[2] = {};
	bool passes[2] = {};   // near is an expander, so far counts

	// Reads the chain and calls visit(module) for each expander, nearest
	// first, the right side before the left.
	template <class Visit>
	void read(Module* self, Visit&& visit) {
		for (bool left : {false, true}) {
			near[left] = neighbor(self, left);
			LooperExpander* e = near[left] ? dynamic_cast<LooperExpander*>(near[left]) : nullptr;
			passes[left] = e != nullptr;
			far[left] = e ? neighbor(near[left], left) : nullptr;
			if (e)
				visit(e);
			if (far[left])
				if (LooperExpander* e2 = dynamic_cast<LooperExpander*>(far[left]))
					visit(e2);
		}
	}

	// Everything is still where read() found it. Only compares pointers, and
	// follows one only once a live link shows it's still there.
	bool intact(Module* self) const {
		for (bool left : {false, true})
			if (neighbor(self, left) != near[left] || (passes[left] && neighbor(near[left], left) != far[left]))
				return false;
		return true;
	}
};

} // namespace loooop
