#include "Fills.hpp"

namespace descartes {

const char* const kFillNames[kNumFillKinds] = {
	"Cut", "Swap", "Threes", "Repeat", "Rush", "Echo", "Gaps", "Ratchet", "Roll", "Double", "Build",
};

namespace {

constexpr int kEnd = kUnitsPerBar;
constexpr int k16 = kUnitsPer16th;
// StepOutput's trigger bits
constexpr uint8_t kK = 1, kS = 2, kH = 4, kHi = 8, kLo = 16, kBe = 32, kSh = 64;

void clearHits(FillPattern& g, int from, uint8_t parts) {
	for (int u = from; u < kEnd; u++) {
		g.triggers[u] &= ~parts;
		g.accents[u] &= ~parts;
	}
}

// A busy groove, over kBusy hits a beat, hides a fill: `parts`, the ones that
// aren't the fill's own, drop out, first listed first, until those left play
// kRoom a beat at most.
constexpr int kBusy = 4, kRoom = 1;
template <int N>
void makeRoom(FillPattern& g, int a, const uint8_t (&parts)[N]) {
	const int beats = (kEnd - a) / kUnitsPerBeat;
	int hits[N] = {}, left = 0, all = 0;
	for (int u = a; u < kEnd; u++)
		for (int c = 0; c < kNumChannels; c++)
			all += g.triggers[u] >> c & 1;
	for (int i = 0; i < N; i++) {
		for (int u = a; u < kEnd; u++)
			hits[i] += (g.triggers[u] & parts[i]) != 0;
		left += hits[i];
	}
	if (all <= kBusy * beats)
		return;
	for (int i = 0; i < N && left > kRoom * beats; i++) {
		clearHits(g, a, parts[i]);
		left -= hits[i];
	}
}

// `length` units of `c` from `src`, played at `at`
void paste(FillPattern& g, const FillPattern& c, int src, int at, int length) {
	for (int i = 0; i < length && at + i < kEnd; i++) {
		g.triggers[at + i] = c.triggers[src + i];
		g.accents[at + i] = c.accents[src + i];
	}
}

// The fill's first eighth, looped; a kick starts it if it has no kick or snare
void repeat(FillPattern& g, int a) {
	const FillPattern c = g;
	const int n = 2 * k16;
	bool any = false;
	for (int i = 0; i < n; i++)
		any |= (c.triggers[a + i] & (kK | kS)) != 0;
	for (int u = a; u < kEnd; u += n) {
		paste(g, c, a, u, n);
		if (!any)
			g.triggers[u] |= kK;
	}
}

// The bar's opening, looped in halves down to a 32nd, a kick on each loop
void rush(FillPattern& g, int a) {
	const FillPattern c = g;
	auto loop = [&](int at, int n) {
		paste(g, c, 0, at, n);
		g.triggers[at] |= kK;
	};
	int p = a, left = kEnd - a;
	// Three beats: an extra one first, so that the rest halves evenly
	if (left == 3 * kUnitsPerBeat) {
		loop(p, kUnitsPerBeat);
		p += kUnitsPerBeat;
		left -= kUnitsPerBeat;
	}
	for (int n = left / 2; n >= kUnitsPerStep; n /= 2) {
		loop(p, n);
		p += n;
	}
	loop(p, kUnitsPerStep);
}

// Snare and hat hits retrigger: twice, then three and four times a sixteenth
void ratchet(FillPattern& g, int a) {
	static const int kHits[4] = {2, 2, 3, 4};
	makeRoom(g, a, {kSh, kBe, kHi, kLo});
	const FillPattern c = g;
	const int quarter = (kEnd - a) / 4;
	for (int u = a; u < kEnd; u++) {
		const uint8_t hit = c.triggers[u] & (kS | kH);
		const int n = kHits[(u - a) / quarter];
		for (int j = 1; hit && j < n && u + j * k16 / n < kEnd; j++)
			g.triggers[u + j * k16 / n] |= hit;
	}
}

// Snare sixteenths, 32nds for the last quarter, and no kick
void roll(FillPattern& g, int a) {
	makeRoom(g, a, {kSh, kBe, kHi, kLo, kH});
	clearHits(g, a, kK | kS);
	const int fast = kEnd - (kEnd - a) / 4;
	for (int u = a; u < kEnd; u += u < fast ? k16 : kUnitsPerStep)
		g.triggers[u] |= kS;
}

// Snare and kick trade in threes against the bar
void threes(FillPattern& g, int a) {
	makeRoom(g, a, {kSh, kBe, kHi, kLo, kH});
	clearHits(g, a, kK | kS);
	const int n = (kEnd - a) / k16;
	for (int i = 0; i < n; i++) {
		const int u = a + i * k16;
		// A single beat doesn't come round again: snare, rest, two kicks
		const int j = n > 4 ? i % 3 : i;
		if (j == 0) {
			g.triggers[u] |= kS;
			g.accents[u] |= kS;
		}
		else if (j >= 2)
			g.triggers[u] |= kK;
	}
}

// The hat's and shaker's rhythm moves to the snare and hands, the kick's to
// the bell
void swap(FillPattern& g, int a) {
	static const uint8_t kTo[3] = {kS, kHi, kLo};
	int hats = 0;
	for (int u = a; u < kEnd; u++) {
		const uint8_t was = g.triggers[u];
		g.triggers[u] = was & kK ? kBe : 0;
		g.accents[u] = 0;
		if (was & (kH | kSh))
			g.triggers[u] |= kTo[hats++ % 3];
	}
	g.triggers[a] |= kK;
}

// Silence, then two snares
void cut(FillPattern& g, int a) {
	clearHits(g, a, 0xFF);
	g.triggers[kEnd - 2 * k16] = kS;
	g.triggers[kEnd - k16] = kS;
	g.accents[kEnd - k16] = kS;
}

// Twice the fill's length (a bar at most), up to the bar line, again at
// double speed over the groove
void twice(FillPattern& g, int a) {
	const FillPattern c = g;
	int n = 2 * (kEnd - a);
	if (n > kUnitsPerBar)
		n = kUnitsPerBar;
	// Counted back from the bar line, so that the last copy lands on it
	for (int at = kEnd - n / 2; at > a - n / 2; at -= n / 2)
		for (int i = 0; i < n; i++)
			if (at + i / 2 >= a)
				g.triggers[at + i / 2] |= c.triggers[kEnd - n + i];
}

// The hands play the sixteenths kick and snare leave empty, high high low
void gaps(FillPattern& g, int a) {
	static const uint8_t kHands[3] = {kHi, kHi, kLo};
	makeRoom(g, a, {kSh, kBe, kH});
	int i = 0;
	for (int u = a; u < kEnd; u += k16)
		if (!(g.triggers[u] & (kK | kS)))
			g.triggers[u] |= kHands[i++ % 3];
}

// Snare, hands and bell again three and six sixteenths later. Before the bar
// is taken to be the same bar.
void echo(FillPattern& g, int a) {
	const FillPattern c = g;
	makeRoom(g, a, {kSh, kH});
	for (int u = a; u < kEnd; u += k16)
		for (int d = 3; d <= 6; d += 3)
			g.triggers[u] |= c.triggers[(u - d * k16 + kEnd) % kEnd] & (kS | kHi | kLo | kBe);
}

// Sixteenths pile up: hat, then low hand, snare and kick
void build(FillPattern& g, int a) {
	static const uint8_t kParts[4] = {kH, kLo, kS, kK};
	makeRoom(g, a, {kSh, kBe, kHi});
	for (int i = 0; i < 4; i++)
		for (int u = a + i * (kEnd - a) / 4; u < kEnd; u += k16)
			g.triggers[u] |= kParts[i];
}

}  // namespace

void fillSource(const Preview& bar, bool sixteenths, FillPattern& out) {
	out = FillPattern();
	for (int k = 0; k < 32; k += sixteenths ? 2 : 1) {
		out.triggers[k * kUnitsPerStep] = bar.triggers[k];
		out.accents[k * kUnitsPerStep] = bar.accents[k];
	}
}

void buildFill(int kind, int beats, FillPattern& g) {
	const int a = kEnd - (beats < 1 ? 1 : beats > 4 ? 4 : beats) * kUnitsPerBeat;
	switch (kind) {
		case kFillCut: cut(g, a); break;
		case kFillSwap: swap(g, a); break;
		case kFillThrees: threes(g, a); break;
		case kFillRepeat: repeat(g, a); break;
		case kFillRush: rush(g, a); break;
		case kFillEcho: echo(g, a); break;
		case kFillGaps: gaps(g, a); break;
		case kFillRatchet: ratchet(g, a); break;
		case kFillRoll: roll(g, a); break;
		case kFillDouble: twice(g, a); break;
		case kFillBuild: build(g, a); break;
	}
}

}  // namespace descartes
