#pragma once
#include "../shared/ExpanderRow.hpp"
#include "ExpanderLink.hpp"

// How a looper and its expanders find each other. A looper can have one of
// each, on either side of it, in any order.
namespace loooop {

constexpr int kExpanderReach = 3;   // modules from the looper: one of each expander

// The looper an expander works for: the one on its left, else on its right,
// directly or past other expanders.
inline const LooperHost* findLooper(const Module* self) {
	return robotboy::findHost<const LooperHost, LooperExpander, kExpanderReach>(self);
}

using ExpanderChain = robotboy::ExpanderRow<LooperExpander, kExpanderReach>;

} // namespace loooop
