#pragma once
#include "StepSequence.hpp"
#include "WeaverPresetFiles.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Mockingbird's saved sequences: naming, what a file holds, and matching.
namespace shapes {

// N from "Sequence N.json", or -1
inline int sequenceNumber(const std::string& name) {
	std::string s = lowerCase(name);
	const std::string pre = "sequence ";
	if (s.size() < pre.size() + 6 || s.compare(0, pre.size(), pre) != 0 || !isPresetFileName(s))
		return -1;
	std::string digits = s.substr(pre.size(), s.size() - pre.size() - 5);
	if (digits.empty() || digits.size() > 6)
		return -1;
	for (char c : digits)
		if (!std::isdigit((unsigned char) c))
			return -1;
	return atoi(digits.c_str());
}

// SAVE's file name: one past the highest "Sequence N" in the folder
inline std::string nextSequenceName(const std::vector<std::string>& names) {
	int highest = 0;
	for (const std::string& s : names)
		highest = std::max(highest, sequenceNumber(s));
	char buf[32];
	snprintf(buf, sizeof buf, "Sequence %03d.json", highest + 1);
	return buf;
}

// What SAVE keeps: the first length steps (all when length is 0 or more
// than there are), with the rest of the take's data
inline StepSequence sequenceToSave(const StepSequence& s, int length) {
	StepSequence out = s;
	int n = std::clamp(s.count, 0, kMaxSteps);
	if (length > 0 && length < n)
		n = length;
	out.count = n;
	for (int i = n; i < kMaxSteps; i++) {
		out.values[i] = 0.f;
		out.durations[i] = 0.f;
		out.trigOff[i] = false;
	}
	return out;
}

// The same steps: values, durations and trigger flags. The matching set and the take's
// tempo data don't count, as no edit shows them.
inline bool sameSteps(const StepSequence& a, const StepSequence& b) {
	if (a.count != b.count)
		return false;
	int n = std::clamp(a.count, 0, kMaxSteps);
	for (int i = 0; i < n; i++)
		if (a.values[i] != b.values[i] || a.durations[i] != b.durations[i] || a.trigOff[i] != b.trigOff[i])
			return false;
	return true;
}

// Where Previous / Next go from: the matching entry, else the one named
// current, else -1 (then Next starts at the first and Previous at the last)
inline int stepIndex(int matching, int currentIndex, int n, int delta) {
	int i = matching >= 0 ? matching : currentIndex;
	if (n <= 0)
		return -1;
	if (i < 0)
		return delta > 0 ? 0 : n - 1;
	return ((i + delta) % n + n) % n;
}

}  // namespace shapes
