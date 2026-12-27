#pragma once
#include "../plugin.hpp"

// How a module and its expanders find each other when several stand in a row,
// in any order. Expanders that can share a row carry a marker type; the row
// ends at the first module without it.
// dynamic_cast, not model ==: MetaModule SDK < 2.4 leaves model unset.
namespace robotboy {

inline Module* neighbor(Module* m, bool left) {
	return left ? m->leftExpander.module : m->rightExpander.module;
}

// The host an expander finds on one side, directly or past others with the
// same marker.
template <class Host, class Marker, int kReach>
Host* findHostOn(const Module* self, bool left) {
	Module* m = left ? self->leftExpander.module : self->rightExpander.module;
	for (int i = 0; m && i < kReach; i++, m = neighbor(m, left)) {
		if (Host* host = dynamic_cast<Host*>(m))
			return host;
		if (!dynamic_cast<Marker*>(m))
			break;
	}
	return nullptr;
}

// The host an expander works for: the one on its left, else on its right.
template <class Host, class Marker, int kReach>
Host* findHost(const Module* self) {
	Host* host = findHostOn<Host, Marker, kReach>(self, true);
	return host ? host : findHostOn<Host, Marker, kReach>(self, false);
}

// A host's record of the modules around it: on each side, its expanders and
// the first module that isn't one.
template <class Marker, int kReach>
struct ExpanderRow {
	Module* links[2][kReach] = {};
	int count[2] = {};   // of links looked at, one past the expanders if there's room

	// Reads the row and calls visit(expander) for each, nearest first, the
	// right side before the left.
	template <class Visit>
	void read(Module* self, Visit&& visit) {
		for (bool left : {false, true}) {
			Module* m = self;
			count[left] = 0;
			for (int i = 0; i < kReach; i++) {
				m = links[left][count[left]++] = neighbor(m, left);
				Marker* e = m ? dynamic_cast<Marker*>(m) : nullptr;
				if (!e)
					break;
				visit(e);
			}
		}
	}

	// As read(), but the nearest first whichever side it's on, the left one
	// of two equally near.
	template <class Visit>
	void readNearest(Module* self, Visit&& visit) {
		read(self, [](Marker*) {});
		for (int i = 0; i < kReach; i++)
			for (bool left : {true, false})
				if (i < count[left])
					if (Marker* e = links[left][i] ? dynamic_cast<Marker*>(links[left][i]) : nullptr)
						visit(e);
	}

	// Everything is still where it was read. Only compares pointers, and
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

} // namespace robotboy
