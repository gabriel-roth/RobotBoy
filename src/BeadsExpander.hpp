#pragma once
#include "shared/ExpanderRow.hpp"

// Marks what can stand in a row beside Particules or Retours, in any order and
// on either side: Lucarne, Cuckoo and Frames.
struct BeadsExpander {
	virtual ~BeadsExpander() = default;
};

constexpr int kBeadsReach = 4;   // modules from the host: one of each, and a second Lucarne

using BeadsRow = robotboy::ExpanderRow<BeadsExpander, kBeadsReach>;

// The module one of them works for, by type: the one on its left, else right.
template <class Host>
Host* findBeadsHost(const Module* self) {
	return robotboy::findHost<Host, BeadsExpander, kBeadsReach>(self);
}
