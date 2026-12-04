#include "StepAnalysis.hpp"

#include <algorithm>
#include <cmath>

namespace shapes {

namespace {

constexpr double kTolerance = 0.1;  // of a grid step: an event this close sits on the grid
constexpr double kAccept = 0.9;  // fraction of events a grid must fit
constexpr double kMinStep = 0.001;  // shorter gaps are glitches, not steps
constexpr double kSwingMin = 0.5, kSwingMax = 0.75, kSwingStep = 0.005;
constexpr double kSwingGain = 0.05;  // swing must place this much more of the events than straight
constexpr double kSwingVisible = 0.02;  // or, at least this far from straight...
constexpr double kSwingTighter = 0.5;  // ...fit with at most this fraction of straight's RMS error
constexpr int kMinOffBeats = 4;
constexpr int kMaxDivide = 3;  // a finer grid may replace the chosen one only as its half or third
constexpr double kSquarely = 0.03;  // of a step: how close events must sit to justify the finer grid
constexpr int kShortSums = 10;  // shortest gaps and pair sums that seed candidates
constexpr int kDivisions = 4;
constexpr int kMaxCandidates = kShortSums * (kDivisions + 1);
constexpr int kSeedPairs = 16;  // swing seeds are scored this many pairs around their anchor
constexpr int kAnchors = 3;  // an anchor event may be off the grid, so try a few
constexpr float kMatch = 0.005f;

// The event times a grid is fitted to; they never decrease (as in EventLog)
struct Times {
	const double* t;
	int n;
};

// One grid hypothesis and how well it fits
struct Trial {
	double origin = 0, pair = 0, swing = 0.5;
	int hits = 0, offHits = 0;
	double sse = 0;
};

bool better(const Trial& a, const Trial& b) {
	if (a.hits != b.hits)
		return a.hits > b.hits;
	return a.sse < b.sse;
}

// Nearest grid point to t: its step index j and the signed residual t - point
void nearest(double t, double origin, double pair, double swing, long& j, double& r) {
	double u = (t - origin) / pair;
	// Far off any sane grid (or NaN): no step, and never a hit
	if (!(std::fabs(u) < 1e9)) {
		j = 0;
		r = 1e9;
		return;
	}
	double m = std::floor(u);
	double f = u - m;
	long mi = (long) m;
	double dOn = f, dOff = std::fabs(f - swing), dNext = 1 - f;
	if (dOn <= dOff && dOn <= dNext) {
		j = 2 * mi;
		r = f * pair;
	} else if (dOff <= dNext) {
		j = 2 * mi + 1;
		r = (f - swing) * pair;
	} else {
		j = 2 * (mi + 1);
		r = (f - 1) * pair;
	}
}

// Pair number and whether j is an off-beat; floors for negative j
inline long pairOf(long j) {
	return (j - (j & 1)) / 2;
}

// Scores events [lo, hi), by default all of them
void score(const Times& ev, Trial& tr, int lo = 0, int hi = -1) {
	tr.hits = tr.offHits = 0;
	tr.sse = 0;
	double tol = kTolerance * tr.pair * 0.5;
	if (hi < 0)
		hi = ev.n;
	for (int i = lo; i < hi; i++) {
		long j;
		double r;
		nearest(ev.t[i], tr.origin, tr.pair, tr.swing, j, r);
		if (std::fabs(r) <= tol) {
			tr.hits++;
			tr.offHits += (int) (j & 1);
			tr.sse += r * r;
		}
	}
}

// Least squares over the events near the grid, with their grid indices held:
// t = origin + pair * pairIndex + swing * pair * offBeat. Absorbs slow tempo
// drift and jitter in the anchor. freeSwing also fits swing.
//
// A small error in the starting period adds up over a long recording, so the
// fit starts with the events near the anchor and widens: each window is
// short enough that the current period still puts its events on the right
// grid steps.
void refine(const Times& ev, Trial& tr, bool freeSwing) {
	int count = ev.n;
	if (count < 2)
		return;
	double anchor = tr.origin;
	double reach = std::max(std::fabs(ev.t[0] - anchor), std::fabs(ev.t[count - 1] - anchor));
	double window = 8 * tr.pair;
	int finals = 0;
	for (int iter = 0; finals < 2 && iter < 64; iter++) {
		if (window >= reach)
			finals++;
		// First pass takes events up to 0.4 step off, then tightens
		double lim = (iter == 0 ? 0.4 : 0.2) * tr.pair * 0.5;
		double n = 0, sm = 0, so = 0, st = 0, smm = 0, soo = 0, smo = 0, smt = 0, sot = 0;
		for (int i = 0; i < count; i++) {
			if (std::fabs(ev.t[i] - anchor) > window)
				continue;
			long j;
			double r;
			nearest(ev.t[i], tr.origin, tr.pair, tr.swing, j, r);
			if (std::fabs(r) > lim)
				continue;
			// Relative to the origin keeps the sums well conditioned
			double m = (double) pairOf(j), o = (double) (j & 1), t = ev.t[i] - tr.origin;
			n += 1;
			sm += m;
			so += o;
			st += t;
			smm += m * m;
			soo += o * o;
			smo += m * o;
			smt += m * t;
			sot += o * t;
		}
		window *= 2;
		if (n < 2)
			continue;
		double a = 0, pair = tr.pair, swing = tr.swing;
		if (freeSwing && so >= 2 && n - so >= 2) {
			// Normal equations for (a, pair, q = swing * pair), by Cramer's rule
			double M[3][3] = {{n, sm, so}, {sm, smm, smo}, {so, smo, soo}};
			double y[3] = {st, smt, sot};
			auto det3 = [](double A[3][3]) {
				return A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
			};
			double d = det3(M);
			if (std::fabs(d) > 1e-9) {
				double sol[3];
				for (int c = 0; c < 3; c++) {
					double A[3][3];
					for (int r = 0; r < 3; r++)
						for (int k = 0; k < 3; k++)
							A[r][k] = k == c ? y[r] : M[r][k];
					sol[c] = det3(A) / d;
				}
				if (sol[1] > 0) {
					swing = std::clamp(sol[2] / sol[1], kSwingMin, kSwingMax);
				}
			}
		}
		// Two-parameter fit with swing held: t = a + pair * (m + o * swing)
		double sx = sm + swing * so;
		double sxx = smm + 2 * swing * smo + swing * swing * soo;
		double sxt = smt + swing * sot;
		double d = n * sxx - sx * sx;
		if (!(std::fabs(d) > 1e-12))
			continue;
		pair = (n * sxt - sx * st) / d;
		a = (st - pair * sx) / n;
		// A fit that moved the period this far has latched onto something else
		if (!std::isfinite(pair) || !std::isfinite(a) || pair < tr.pair * 0.8 || pair > tr.pair * 1.25)
			continue;
		tr.origin += a;
		tr.pair = pair;
		tr.swing = swing;
	}
}

// Keeps the kShortSums smallest distinct values (2% apart), unsorted
void keepSmallest(double* list, int& count, double v) {
	for (int i = 0; i < count; i++)
		if (std::fabs(list[i] - v) <= 0.02 * v)
			return;
	if (count < kShortSums) {
		list[count++] = v;
		return;
	}
	int worst = 0;
	for (int i = 1; i < count; i++)
		if (list[i] > list[worst])
			worst = i;
	if (v < list[worst])
		list[worst] = v;
}

// Best grid for one candidate step length T, straight or swung
Trial fitCandidate(const Times& ev, double T) {
	double pair = 2 * T;
	int anchors = std::min(kAnchors, ev.n);
	Trial straight;
	straight.hits = -1;
	// The two best swung starting points across anchors and anchorings
	Trial seeds[2];
	seeds[0].hits = seeds[1].hits = -1;
	for (int a = 0; a < anchors; a++) {
		double ta = ev.t[a];
		Trial tr;
		tr.origin = ta;
		tr.pair = pair;
		tr.swing = 0.5;
		refine(ev, tr, false);
		score(ev, tr);
		if (better(tr, straight))
			straight = tr;
		// Swing seeds use the candidate's period and the straight fit's, which
		// is closer over a long recording. They are scored on the events near
		// the anchor only: refine() widens from there, and scoring every
		// event for every swing is most of the cost on long recordings.
		double reach = kSeedPairs * pair;
		int lo = (int) (std::lower_bound(ev.t, ev.t + ev.n, ta - reach) - ev.t);
		int hi = (int) (std::upper_bound(ev.t, ev.t + ev.n, ta + reach) - ev.t);
		int swings = (int) std::lround((kSwingMax - kSwingMin) / kSwingStep);
		for (double p : {pair, tr.pair}) {
			for (int k = 1; k <= swings; k++) {
				double s = kSwingMin + k * kSwingStep;
				// The anchor event on the beat, or on the off-beat
				for (int off = 0; off < 2; off++) {
					Trial sw;
					sw.origin = off ? ta - s * p : ta;
					sw.pair = p;
					sw.swing = s;
					score(ev, sw, lo, hi);
					if (better(sw, seeds[0])) {
						seeds[1] = seeds[0];
						seeds[0] = sw;
					} else if (better(sw, seeds[1])) {
						seeds[1] = sw;
					}
				}
			}
		}
	}
	Trial swung;
	swung.hits = -1;
	for (Trial sw : seeds) {
		if (sw.hits < 0)
			continue;
		refine(ev, sw, true);
		score(ev, sw);
		if (better(sw, swung))
			swung = sw;
	}
	if (swung.hits < 0 || swung.offHits < kMinOffBeats)
		return straight;
	if (swung.hits >= straight.hits + kSwingGain * ev.n && swung.swing > kSwingMin)
		return swung;
	// Swing up to about 0.6 hides inside a straight grid's tolerance (shifted
	// by half the swing), so there swing must fit with much smaller errors
	double rmsSwung = std::sqrt(swung.sse / std::max(swung.hits, 1));
	double rmsStraight = std::sqrt(straight.sse / std::max(straight.hits, 1));
	if (swung.hits >= straight.hits && swung.swing >= kSwingMin + kSwingVisible && rmsSwung < kSwingTighter * rmsStraight)
		return swung;
	return straight;
}

// How many events fine places and coarse doesn't, or 0 unless every one of
// them sits within kSquarely of a fine grid step
int gainsSquarely(const Times& ev, const Trial& fine, const Trial& coarse) {
	double fineTol = kTolerance * fine.pair * 0.5, coarseTol = kTolerance * coarse.pair * 0.5;
	double square = kSquarely * fine.pair * 0.5;
	int gained = 0;
	for (int i = 0; i < ev.n; i++) {
		long j;
		double rf, rc;
		nearest(ev.t[i], fine.origin, fine.pair, fine.swing, j, rf);
		nearest(ev.t[i], coarse.origin, coarse.pair, coarse.swing, j, rc);
		if (std::fabs(rf) > fineTol || std::fabs(rc) <= coarseTol)
			continue;
		if (std::fabs(rf) > square)
			return 0;
		gained++;
	}
	return gained;
}

}  // namespace

long gridIndex(const GridFit& g, double t) {
	if (!g.found || !(g.stepSeconds > 0))
		return 0;
	long j;
	double r;
	nearest(t, g.origin, 2 * g.stepSeconds, g.swing, j, r);
	return j;
}

GridFit fitGrid(const EventLog& log, double endTime) {
	(void) endTime;  // the last event's span says nothing about where the grid is
	GridFit out;
	int n = std::clamp(log.count, 0, kMaxEvents);
	if (n < 2)
		return out;
	// In change mode step 1 is logged when recording starts, wherever the
	// source's grid is, so it is no evidence for the grid
	int first = n > 2 && log.times[0] <= 0 ? 1 : 0;
	Times L{log.times + first, n - first};
	n = L.n;

	// Candidate step lengths: each of the shortest distinct gaps divided by 1 to 4 (a
	// swung source that often repeats values may have no 1-step gap, but any
	// 2-step gap is exactly one pair), and half of each short pair of adjacent
	// gaps (a swung pair's on- and off-beat)
	double gaps[kShortSums], sums[kShortSums];
	int gapCount = 0, sumCount = 0;
	double prevGap = -1;
	for (int i = 0; i + 1 < n; i++) {
		double g = L.t[i + 1] - L.t[i];
		if (g >= kMinStep)
			keepSmallest(gaps, gapCount, g);
		if (prevGap >= 0 && prevGap + g >= 2 * kMinStep)
			keepSmallest(sums, sumCount, prevGap + g);
		prevGap = g;
	}
	double cands[kMaxCandidates];
	int candCount = 0;
	auto addCand = [&](double T) {
		if (!(T >= kMinStep) || !std::isfinite(T) || candCount == kMaxCandidates)
			return;
		for (int i = 0; i < candCount; i++)
			if (std::fabs(cands[i] - T) <= 0.005 * T)
				return;
		cands[candCount++] = T;
	};
	for (int i = 0; i < gapCount; i++)
		for (int k = 1; k <= kDivisions; k++)
			addCand(gaps[i] / k);
	for (int i = 0; i < sumCount; i++)
		addCand(sums[i] / 2);

	Trial accepted[kMaxCandidates];
	int acceptedCount = 0;
	for (int c = 0; c < candCount; c++) {
		Trial tr = fitCandidate(L, cands[c]);
		if (tr.hits >= kAccept * n)
			accepted[acceptedCount++] = tr;
	}
	if (acceptedCount == 0)
		return out;

	// Prefer the longest step, then the best fit, so a source that only
	// changes every 2 steps isn't split into half steps
	int best = 0;
	for (int i = 1; i < acceptedCount; i++) {
		const Trial& a = accepted[i];
		const Trial& b = accepted[best];
		if (a.pair > b.pair * 1.01 || (a.pair >= b.pair * 0.99 && better(a, b)))
			best = i;
	}
	// ...but a half or third of it wins when it places events the longer step
	// can't, all of them squarely on its grid: a single 1-step gap forces the
	// 1-step grid, while a stray event at a random time almost never qualifies.
	// A third needs two such events: sources that change every 3 steps are
	// rare, so one stray must not be enough.
	int chosen = best;
	for (int i = 0; i < acceptedCount; i++) {
		const Trial& a = accepted[i];
		double ratio = accepted[best].pair / a.pair;
		double whole = std::round(ratio);
		if (whole < 2 || whole > kMaxDivide || std::fabs(ratio - whole) > 0.03)
			continue;
		if (a.hits <= accepted[best].hits || gainsSquarely(L, a, accepted[best]) < (whole == 2 ? 1 : 2))
			continue;
		if (chosen == best || a.hits > accepted[chosen].hits || (a.hits == accepted[chosen].hits && a.pair > accepted[chosen].pair))
			chosen = i;
	}
	const Trial& tr = accepted[chosen];
	out.found = true;
	out.stepSeconds = tr.pair / 2;
	out.swing = tr.swing;
	// Bring the origin to the on-beat at or before the first event
	out.origin = tr.origin + tr.pair * std::floor((log.times[0] - tr.origin) / tr.pair);
	return out;
}

// Smallest L >= 1 with the earliest start k such that v[i] matches v[i + L]
// (within 5 mV) for every i in [k, n - L), with at least two full cycles
// (n - k >= 2L). The repeat must also cover at least half of v, so a short
// tail that happens to repeat isn't taken for the loop. L = 1 means every
// value from k on is the same.
int findLoop(const float* v, int n, int& start) {
	start = 0;
	for (int len = 1; 2 * len <= n; len++) {
		int k = 0;
		for (int i = n - len - 1; i >= 0; i--) {
			if (std::fabs(v[i] - v[i + len]) > kMatch) {
				k = i + 1;
				break;
			}
		}
		if (n - k < 2 * len || 2 * (n - k) < n)
			continue;
		start = k;
		return len;
	}
	return 0;
}

namespace {

void clearSeq(StepSequence& s) {
	s.count = 0;
	s.setCount = 0;
	s.tempoBpm = 120.0;
	s.swing = 0.5f;
	s.grid = true;
	// A new take: every trigger on, no dots row
	std::fill(s.trigOff, s.trigOff + kMaxSteps, false);
	s.trigRow = false;
}

// Copies up to kMaxSteps steps; returns whether all fit
bool fill(StepSequence& s, const float* values, const float* durations, int n, double tempoBpm, float swing, bool grid) {
	int c = std::min(n, kMaxSteps);
	for (int i = 0; i < c; i++) {
		s.values[i] = values[i];
		s.durations[i] = durations[i];
	}
	s.count = c;
	s.tempoBpm = tempoBpm;
	s.swing = swing;
	s.grid = grid;
	resetMatchingSet(s);
	return c == n;
}

}  // namespace

void analyze(const EventLog& log, double endTime, Analysis& out) {
	out.status = AnalysisStatus::NotStepped;
	out.grid = GridFit{};
	clearSeq(out.trimmed);
	clearSeq(out.untrimmed);
	clearSeq(out.raw);
	out.loopLength = 0;
	out.loopStart = 0;
	out.truncated = false;
	out.expandedCount = 0;
	int n = std::clamp(log.count, 0, kMaxEvents);
	if (n < 2)
		return;
	if (!(endTime >= log.times[n - 1]))
		endTime = log.times[n - 1];
	auto span = [&](int i) {
		double end = i + 1 < n ? log.times[i + 1] : endTime;
		double d = end - log.times[i];
		return (float) (std::isfinite(d) && d > 0 ? d : 0);
	};
	// The source may stop before recording does, so the last event's span is
	// held to the longest of the others: a long dead tail would defeat the loop
	float longest = 0;
	for (int i = 0; i + 1 < n; i++)
		longest = std::max(longest, span(i));

	GridFit g = fitGrid(log, endTime);
	out.grid = g;
	double tempo = g.found ? 60.0 / (g.stepSeconds * 4) : 120.0;
	float swing = g.found ? (float) g.swing : 0.5f;

	// Raw: one step per event. Built in the expansion buffer, then copied.
	for (int i = 0; i < n; i++) {
		out.expandedValues[i] = log.values[i];
		out.expandedDurations[i] = i + 1 < n ? span(i) : std::min(span(i), longest);
	}
	fill(out.raw, out.expandedValues, out.expandedDurations, n, tempo, swing, g.found);

	// Expansion. Without a grid the raw steps stand. With one, each event
	// fills the grid steps up to the next event's: counting by grid index, not
	// by span length, keeps swung spans right. Events that land on the same
	// grid step make one step, with the later value.
	bool overflow = false;
	int m = n;
	// The last event's held tail is a guess that may not match the next cycle (the
	// source may have stopped), so when all the steps show no loop, loop detection
	// tries again up to the last event's first step only
	int loopN = n;
	if (g.found) {
		loopN = kMaxExpanded;
		double pair = 2 * g.stepSeconds;
		double on = g.swing * pair, off = (1 - g.swing) * pair;
		m = 0;
		long j = gridIndex(g, log.times[0]);
		long longestSteps = 1;
		for (int i = 0; i < n && !overflow; i++) {
			bool last = i + 1 == n;
			long next = gridIndex(g, last ? endTime : log.times[i + 1]);
			if (!last && next <= j)
				continue;
			long steps = std::max(1L, next - j);
			if (last) {
				steps = std::min(steps, longestSteps);
				loopN = m + 1;
			} else {
				longestSteps = std::max(longestSteps, steps);
			}
			for (long k = 0; k < steps; k++) {
				if (m == kMaxExpanded) {
					overflow = true;
					break;
				}
				out.expandedValues[m] = log.values[i];
				out.expandedDurations[m] = (float) (((j + k) & 1) ? off : on);
				m++;
			}
			j = next;
		}
	}
	out.expandedCount = m;
	loopN = std::min(loopN, m);

	int start = 0;
	int loop = findLoop(out.expandedValues, m, start);
	if (loop == 0 && loopN < m)
		loop = findLoop(out.expandedValues, loopN, start);
	out.loopLength = loop;
	out.loopStart = loop > 0 ? start : 0;
	bool trimmedAll;
	if (loop > 0)
		trimmedAll = fill(out.trimmed, out.expandedValues + start, out.expandedDurations + start, loop, tempo, swing, g.found);
	else
		trimmedAll = fill(out.trimmed, out.expandedValues, out.expandedDurations, m, tempo, swing, g.found) && !overflow;
	fill(out.untrimmed, out.expandedValues, out.expandedDurations, m, tempo, swing, g.found);
	out.truncated = !trimmedAll;
	out.status = g.found ? AnalysisStatus::Ok : AnalysisStatus::NoClock;
}

}  // namespace shapes
