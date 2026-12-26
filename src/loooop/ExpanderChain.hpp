#pragma once
#include "../plugin.hpp"
#include "ExpanderLink.hpp"

// How a looper and its expanders find each other. A looper can have one of
// each, on either side of it, in any order.
// dynamic_cast, not model ==: MetaModule SDK < 2.4 leaves model unset.
namespace loooop {

constexpr int kExpanderReach = 3;   // modules from the looper: one of each expander

inline Module* neighbor(Module* m, bool left) {
	return left ? m->leftExpander.module : m->rightExpander.module;
}

// The looper an expander works for: the one on its left, else on its right,
// directly or past other expanders.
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

// A looper's record of the modules around it: on each side, its expanders and
// the first module that isn't one.
struct ExpanderChain {
	Module* links[2][kExpanderReach] = {};
	int count[2] = {};   // of links looked at, one past the expanders if there's room

	// Reads the chain and calls visit(module) for each expander, nearest
	// first, the right side before the left.
	template <class Visit>
	void read(Module* self, Visit&& visit) {
		for (bool left : {false, true}) {
			Module* m = self;
			count[left] = 0;
			for (int i = 0; i < kExpanderReach; i++) {
				m = links[left][count[left]++] = neighbor(m, left);
				LooperExpander* e = m ? dynamic_cast<LooperExpander*>(m) : nullptr;
				if (!e)
					break;
				visit(e);
			}
		}
	}

	// Everything is still where read() found it. Only compares pointers, and
	// follows one only once a live link shows it's still there.
	bool intact(Module* self) const {
		for (bool left : {false, true}) {
			Module* m = self;
			for (int i = 0; i < count[left]; i++) {
				if (neighbor(m, left) != links[left][i])
					return false;
				m = links[left][i];   // all but the last are expanders
			}
		}
		return true;
	}
};

} // namespace loooop
