#pragma once
#include "StepDetector.hpp"
#include "StepSequence.hpp"
#include "WeaverPresetFiles.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Mockingbird's saved sequences: naming, what a file holds, and matching.
namespace shapes {

// Longest recording a patch may claim, in seconds
constexpr double kMaxLogSeconds = 1e5;

// A sequence's fields as a patch or sequence file holds them. A key that's
// missing or not a number keeps its default here; arrays end at the first
// entry that isn't a finite number.
struct SequenceFields {
	std::vector<double> values, durations, set;
	std::vector<long long> trigOff;  // step indices; only integer entries
	double tempoBpm = 120.0, refBpm = 0.0, swing = 0.5;
	bool grid = true, trigRow = false;
};

// What a patch or file stores for s
inline SequenceFields fieldsOf(const StepSequence& s) {
	SequenceFields f;
	int n = std::clamp(s.count, 0, kMaxSteps);
	f.values.assign(s.values, s.values + n);
	f.durations.assign(s.durations, s.durations + n);
	f.set.assign(s.set, s.set + std::clamp(s.setCount, 0, kMaxSet));
	for (int i = 0; i < n; i++)
		if (s.trigOff[i])
			f.trigOff.push_back(i);
	f.tempoBpm = s.tempoBpm;
	f.refBpm = s.refBpm;
	f.swing = s.swing;
	f.grid = s.grid;
	f.trigRow = s.trigRow;
	return f;
}

// The sequence the fields describe, with anything out of range brought in:
// longer arrays are cut to fit, a missing duration is a sixteenth at the
// stored tempo, and a refBpm that isn't positive is 0 (unknown)
inline StepSequence sequenceFrom(const SequenceFields& f) {
	StepSequence s;
	s.tempoBpm = std::clamp(std::isfinite(f.tempoBpm) ? f.tempoBpm : 120.0, 1.0, 1000.0);
	s.refBpm = std::isfinite(f.refBpm) && f.refBpm > 0.0 ? f.refBpm : 0.0;
	s.swing = std::clamp(std::isfinite(f.swing) ? (float) f.swing : 0.5f, 0.5f, 0.75f);
	s.grid = f.grid;
	int n = std::min((int) f.values.size(), kMaxSteps);
	for (int i = 0; i < n; i++)
		s.values[i] = std::clamp((float) f.values[i], -10.f, 10.f);
	s.count = n;
	float step = (float) (60.0 / (4.0 * s.tempoBpm));
	int d = (int) f.durations.size();
	for (int i = 0; i < n; i++)
		s.durations[i] = i < d && f.durations[i] > 0.0 ? (float) std::min(f.durations[i], 3600.0) : step;
	// Re-added one by one, so the set is sorted and spaced as edits expect
	int m = std::min((int) f.set.size(), kMaxSet);
	if (m == 0)
		resetMatchingSet(s);
	for (int i = 0; i < m; i++)
		addToSet(s, std::clamp((float) f.set[i], -10.f, 10.f));
	for (long long i : f.trigOff)
		if (i >= 0 && i < n)
			s.trigOff[i] = true;
	// A step with its trigger off always shows the dots (sequence files leave trigRow out)
	s.trigRow = f.trigRow || anyTrigOff(s);
	return s;
}

// The recording's log from a patch: times and values pair up to the shorter
// array, a missing end (NaN) is the last event's time, and times are capped
// at kMaxLogSeconds. False, and an empty log, if the times run backward.
inline bool logFrom(const std::vector<double>& times, const std::vector<double>& values, double end,
                    EventLog& log, double& logEnd) {
	log.count = 0;
	logEnd = 0.0;
	int n = std::min({(int) times.size(), (int) values.size(), kMaxEvents});
	for (int i = 0; i < n; i++)
		if (times[i] < 0.0 || (i > 0 && times[i] < times[i - 1]))
			return false;
	if (!std::isfinite(end))
		end = n > 0 ? times[n - 1] : 0.0;
	for (int i = 0; i < n; i++) {
		log.times[i] = std::min(times[i], kMaxLogSeconds);
		log.values[i] = std::clamp((float) values[i], -10.f, 10.f);
	}
	end = std::min(end, kMaxLogSeconds);
	logEnd = n > 0 ? std::max(end, log.times[n - 1]) : end;
	log.count = n;
	return true;
}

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

// Duplicate's file name: "<stem> copy", then "<stem> copy 2" and up, the
// first that no file in the folder has (case ignored)
inline std::string copyName(const std::string& stem, const std::vector<std::string>& names) {
	for (int n = 1;; n++) {
		std::string candidate = stem + " copy" + (n > 1 ? " " + std::to_string(n) : "");
		std::string file = lowerCase(candidate + ".json");
		bool taken = false;
		for (const std::string& s : names)
			if (lowerCase(s) == file)
				taken = true;
		if (!taken)
			return candidate;
	}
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
// current, else -1 (then Next starts at the first and Previous at the last).
// Previous from an edited copy of the current entry goes back to that entry.
inline int stepIndex(int matching, int currentIndex, int n, int delta) {
	int i = matching >= 0 ? matching : currentIndex;
	if (n <= 0)
		return -1;
	if (matching < 0 && currentIndex >= 0 && currentIndex < n && delta < 0)
		return currentIndex;
	if (i < 0)
		return delta > 0 ? 0 : n - 1;
	return ((i + delta) % n + n) % n;
}

}  // namespace shapes
