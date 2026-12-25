#include "MockingbirdDisplay.hpp"

// How much the display's scale sticks while values change (shapes::stickyRange's
// slack; 1 would rescale at every change)
static constexpr float kScaleSlack = 1.5f;
// Mockingbird's display: a run of this many steps edited by one Chick gets a bracket
static constexpr int kRunSteps = 4;

// Columns logged while recording, as Lyrebird's record colour
static NVGcolor recColor() {
	return nvgRGB(0xff, 0x5f, 0x95);
}

// A loop found while recording: a brighter pink, near white
static NVGcolor flashColor() {
	return nvgRGB(0xff, 0xe4, 0xee);
}

// How long a found loop shows, and the fade back at its end
static constexpr double kFlashSeconds = 1.0;
static constexpr double kFlashFadeSeconds = 0.3;
// How long the screen flashes when ADD is refused
static constexpr double kAlertSeconds = 0.6;
// How long a Chick channel's edit holds the readout
static constexpr double kChickReadoutSeconds = 2.0;

// The sequence as columns, a page at a time, with the selected step's value
struct MockingbirdDisplay : shapeui::Screen {
	MockingbirdView* module = nullptr;
	// The last snapshot read whole (kept when a read meets a write)
	MockingbirdSnapshot snap;
	bool havePreview = false;
	static constexpr float kText = shapeui::kTextScale;
	// The playback scale shown, kept between frames (see stickyRange)
	shapes::ViewRange shownRange;
	bool haveShownRange = false;
	// The flash: the serial last seen (the first read only takes it, so a
	// display made later doesn't flash an old loop) and when it changed
	uint32_t seenFlash = 0;
	bool flashSeeded = false;
	double flashAt = -1e9;
	uint32_t seenChickEdit = 0;
	bool chickSeeded = false;
	double chickEditAt = -1e9;
	// ADD refused: the screen flashes red (seeded like the loop flash)
	uint32_t seenAlert = 0;
	bool alertSeeded = false;
	double alertAt = -1e9;

	// The module browser's picture: a 16-step minor riff, step 5 selected
	void makePreview() {
		static const int semis[16] = {0, 3, 7, 10, 12, 7, 3, 5, 0, -2, 3, 7, 14, 10, 7, 5};
		snap = MockingbirdSnapshot();
		shapes::StepSequence& s = snap.seq;
		s.count = 16;
		for (int i = 0; i < 16; i++) {
			s.values[i] = semis[i] / 12.f;
			s.durations[i] = 0.125f;
		}
		shapes::resetMatchingSet(s);
		snap.length = 16;
		snap.selection = 4;
		snap.playhead = 9;
		havePreview = true;
	}

	// Spelled out where the header has room (VCV), short otherwise (MetaModule)
	static const char* clockName(ClockSource c, bool full) {
		switch (c) {
			case ClockSource::Trigger: return full ? "EXT CLOCK" : "EXT";
			case ClockSource::Detect: return "DETECT";
			default: return full ? "INT CLOCK" : "INT";
		}
	}

	static const char* modeName(shapes::EditMode m, bool full) {
		switch (m) {
			case shapes::EditMode::Continuous: return full ? "CONTINUOUS" : "CONT";
			case shapes::EditMode::Matching: return full ? "MATCHING" : "MATCH";
			default: return full ? "CHROMATIC" : "CHROM";
		}
	}

	static const char* directionName(int d, bool full) {
		switch (d) {
			case 1: return full ? "PING-PONG" : "PING";
			case 2: return full ? "RANDOM" : "RAND";
			case 3: return full ? "REVERSE" : "REV";
			default: return full ? "FORWARD" : "FWD";
		}
	}

	// Volts in Continuous, a note and cents otherwise
	static std::string valueText(float v, shapes::EditMode mode) {
		if (!std::isfinite(v))
			v = 0.f;
		if (mode == shapes::EditMode::Continuous)
			return string::f("%+.3fV", v);
		char buf[24];
		shapes::noteName(v, buf, sizeof(buf));
		return buf;
	}

	void drawScreen(NVGcontext* vg) override {
		if (module)
			module->readSnapshot(snap);
		else if (!havePreview)
			makePreview();
		const MockingbirdSnapshot& s = snap;
		double now = system::getTime();

		// A loop found while recording shows in place of the plot, then fades back
		if (!flashSeeded) {
			seenFlash = s.flashSerial;
			flashSeeded = true;
		}
		else if (s.flashSerial != seenFlash) {
			seenFlash = s.flashSerial;
			flashAt = now;
		}
		float flash = 0.f;
		double flashAge = now - flashAt;
		if (s.flashCount > 0 && flashAge >= 0.0 && flashAge < kFlashSeconds)
			flash = (float) std::min(1.0, (kFlashSeconds - flashAge) / kFlashFadeSeconds);

		const float pad = mm2px(2.f);
		const float readoutPx = mm2px(2.6f * kText), footerPx = mm2px(2.2f * kText);
		const float gx = pad, gw = box.size.x - 2 * pad;
		// The readout (STEP n and its value) sits at the right end of the header
		// line, the header in its size, when the worst case fits: the short
		// header with direction, tempo and swing, and STEP 256 with the widest
		// value. Else (MetaModule's narrower display) on a line of its own under
		// a smaller header.
		const bool oneLine = shapeui::textWidth(readoutPx, 32 + 2 + 10 + 2 + 8 + 1 + 9) <= gw;
		const float headerPx = oneLine ? readoutPx : mm2px(2.2f * kText);
		const float headerY = mm2px(4.6f), readoutY = oneLine ? headerY : mm2px(4.6f + 3.4f * kText);
		const float gy = readoutY + mm2px(1.8f);
		float gh = box.size.y - mm2px(8.f) - gy;

		// While recording, the newest events and their own range; else the sequence, a page at a time
		bool rec = s.recording;
		int count, first, shown, sel = -1;
		const float* vals;
		shapes::ViewRange r;
		if (rec) {
			count = std::max(s.logCount, 0);
			first = s.recFirst;
			shown = clamp(s.recShown, 0, shapes::kViewSteps);
			vals = s.recValues;
			r = shapes::viewRange(vals, shown);
			haveShownRange = false;
		}
		else {
			count = clamp(s.seq.count, 0, shapes::kMaxSteps);
			sel = clamp(s.selection, 0, std::max(count - 1, 0));
			first = shapes::viewStart(count, sel);
			shown = std::min(count - first, shapes::kViewSteps);
			vals = s.seq.values + first;
			if (module && module->fixedScale(r.lo, r.hi)) {
				// Fixed: the Range setting, which EDIT can't leave
				haveShownRange = false;
			}
			else {
				// The whole sequence's range, so pages share a scale; it sticks
				// while edits stay inside it
				r = shapes::stickyRange(shownRange, haveShownRange, shapes::viewRange(s.seq.values, count), kScaleSlack);
				shownRange = r;
				haveShownRange = true;
			}
		}
		// The Chick cursor that edits each step shown (cursorSteps holds only
		// the steps a cursor owns, so there's one at most)
		int chicks = rec ? 0 : clamp(s.chickCount, 0, chick::kMaxChicks);
		int ownedBy[shapes::kViewSteps];
		std::fill(ownedBy, ownedBy + shapes::kViewSteps, -1);
		for (int i = 0; i < chicks * chick::kChannels; i++) {
			int j = s.cursorSteps[i] - first;
			if (j >= 0 && j < shown)
				ownedBy[j] = i;
		}
		// A Chick channel on the selected step edits it, so only its color shows there
		bool selOwnedByChick = !rec && sel >= first && sel < first + shown && ownedBy[sel - first] >= 0;
		// With more than one Chick, which one edits a step: a run of kRunSteps or
		// more steps edited by one Chick gets a bracket under the plot with its
		// number; any other step it edits, its number by the column
		struct Run {
			int chick, from, to;
		};
		Run runs[shapes::kViewSteps / kRunSteps];
		int runCount = 0;
		bool inRun[shapes::kViewSteps] = {};
		for (int j = 0; chicks > 1 && j < shown;) {
			if (ownedBy[j] < 0) {
				j++;
				continue;
			}
			int k = ownedBy[j] / chick::kChannels, end = j;
			while (end + 1 < shown && ownedBy[end + 1] >= 0 && ownedBy[end + 1] / chick::kChannels == k)
				end++;
			if (end - j + 1 >= kRunSteps && runCount < (int) (sizeof(runs) / sizeof(runs[0]))) {
				runs[runCount++] = {k, j, end};
				std::fill(inRun + j, inRun + end + 1, true);
			}
			j = end + 1;
		}
		// The brackets take a row from the plot's foot, and once SET TRIG has
		// been used the trigger dots take one above them
		const float bracketPx = mm2px(2.8f * kText);
		if (runCount > 0)
			gh -= bracketPx + mm2px(0.6f);
		const bool dots = !rec && count > 0 && s.seq.trigRow;
		const float dotRowPx = mm2px(1.6f), dotsFoot = dots ? dotRowPx + mm2px(0.6f) : 0.f;
		gh -= dotsFoot;
		const float dotY = gy + gh + mm2px(0.3f) + 0.5f * dotRowPx;
		const float bracketY = gy + gh + dotsFoot + mm2px(0.3f) + 0.5f * bracketPx;
		float span = r.hi - r.lo;
		auto yOf = [&](float v) {
			if (!std::isfinite(v))
				v = 0.f;
			return gy + gh * (r.hi - clamp(v, r.lo, r.hi)) / span;
		};

		nvgSave(vg);
		bool plot = true;
		// Once a loop is confirmed while recording, its steps stay lit: the first
		// n of the recording, or the newest n once those have scrolled off the view
		int flashN = rec ? clamp(s.liveLoop, 0, count) : 0;
		int flashFrom = first < flashN ? 0 : count - flashN;
		auto flashing = [&](int i) {
			int k = first + i;
			return k >= flashFrom && k < flashFrom + flashN;
		};

		// Matching mode: the values edits snap to
		if (plot && !rec && count > 0 && s.editMode == shapes::EditMode::Matching) {
			nvgBeginPath(vg);
			for (int i = 0; i < clamp(s.seq.setCount, 0, shapes::kMaxSet); i++) {
				float v = s.seq.set[i];
				if (v < r.lo || v > r.hi)
					continue;
				nvgMoveTo(vg, gx, yOf(v));
				nvgLineTo(vg, gx + gw, yOf(v));
			}
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(shapeui::gridColor()));
			nvgStroke(vg);
		}
		// 0 V, where it falls inside the range
		if (plot && shown > 0 && r.lo < 0.f && r.hi > 0.f) {
			nvgBeginPath(vg);
			nvgMoveTo(vg, gx, yOf(0.f));
			nvgLineTo(vg, gx + gw, yOf(0.f));
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(shapeui::dividerColor()));
			nvgStroke(vg);
		}

		// Columns from 0 V (or the edge nearest it); a value at the base still
		// shows as a thin bar. Short sequences sit close together, centred.
		int slots = std::max(std::min(count, shapes::kViewSteps), 1);
		float slotW = std::min(gw / slots, mm2px(7.f));
		float x0 = gx + 0.5f * (gw - slotW * slots);
		float colW = std::min(slotW * 0.7f, mm2px(5.f));
		float baseY = yOf(r.base()), minH = mm2px(0.35f);
		auto columnSpan = [&](int i, float& top, float& bottom) {
			float y = yOf(vals[i]);
			top = std::min(y, baseY);
			bottom = std::max(y, baseY);
			if (bottom - top < minH) {
				top = y - 0.5f * minH;
				bottom = top + minH;
			}
		};
		auto column = [&](int i) {
			float top, bottom;
			columnSpan(i, top, bottom);
			nvgRect(vg, x0 + slotW * (i + 0.5f) - 0.5f * colW, top, colW, bottom - top);
		};
		// Playback in blue: the steps played, then the rest dimmed; recording in pink
		const NVGcolor white = nvgRGB(0xff, 0xff, 0xff);
		const NVGcolor blue = nvgRGB(0x5f, 0xb4, 0xff);
		int length = (s.length > 0) ? std::min(s.length, count) : count;
		if (plot && rec) {
			for (int pass = 0; pass < 2; pass++) {
				nvgBeginPath(vg);
				for (int i = 0; i < shown; i++)
					if (flashing(i) == (pass == 1))
						column(i);
				NVGcolor c = pass == 0 ? recColor() : flashColor();
				nvgFillColor(vg, shapeui::screenColor(c));
				nvgFill(vg);
			}
		}
		else if (plot) {
			for (int pass = 0; pass < 2; pass++) {
				nvgBeginPath(vg);
				for (int i = 0; i < shown; i++)
					if (first + i != sel && ownedBy[i] < 0 && (first + i < length) == (pass == 0))
						column(i);
				nvgFillColor(vg, shapeui::screenColor(pass == 0 ? blue : nvgTransRGBAf(blue, 0.3f)));
				nvgFill(vg);
			}

			if (!selOwnedByChick && sel >= first && sel < first + shown) {
				nvgBeginPath(vg);
				column(sel - first);
				// Dimmed past LENGTH, like the other steps there
				nvgFillColor(vg, shapeui::screenColor(sel < length ? white : nvgTransRGBAf(white, 0.45f)));
				nvgFill(vg);
			}

			// Chick cursors: the whole column in the channel's color
			for (int j = 0; j < shown; j++) {
				if (ownedBy[j] < 0)
					continue;
				NVGcolor c = chick::color(ownedBy[j] % chick::kChannels);
				nvgBeginPath(vg);
				column(j);
				nvgFillColor(vg, shapeui::screenColor(first + j < length ? c : nvgTransRGBAf(c, 0.45f)));
				nvgFill(vg);
			}
		}

		// Empty: no text, just 16 faint column outlines on the baseline
		if (plot && !rec && count == 0) {
			float w = gw / 16.f, cw = std::min(w * 0.7f, mm2px(5.f)), ch = gh * 0.5f;
			nvgBeginPath(vg);
			for (int i = 0; i < 16; i++)
				nvgRect(vg, gx + w * (i + 0.5f) - 0.5f * cw, gy + gh - ch, cw, ch);
			nvgStrokeWidth(vg, mm2px(0.15f));
			nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::inkColor(), 0.12f)));
			nvgStroke(vg);
		}

		// Trigger dots under the columns: filled where the step sends TRIG OUT,
		// hollow where SET TRIG turned it off; SELECT's step's in white
		if (plot && dots) {
			float rad = 0.5f * std::min(colW * 0.6f, dotRowPx), stroke = mm2px(0.2f);
			for (int i = 0; i < shown; i++) {
				int step = first + i;
				bool selected = step == sel;
				NVGcolor c = selected ? white : blue;
				if (step >= length)
					c = nvgTransRGBAf(c, selected ? 0.45f : 0.3f);
				float cx = x0 + slotW * (i + 0.5f);
				nvgBeginPath(vg);
				if (s.seq.trigOff[step]) {
					nvgCircle(vg, cx, dotY, std::max(rad - 0.5f * stroke, 0.5f));
					nvgStrokeWidth(vg, stroke);
					nvgStrokeColor(vg, shapeui::screenColor(c));
					nvgStroke(vg);
				}
				else {
					nvgCircle(vg, cx, dotY, rad);
					nvgFillColor(vg, shapeui::screenColor(c));
					nvgFill(vg);
				}
			}
		}

		// Playhead and SELECT's step share a row under the plot (under the
		// brackets or the dots when there are any): the playhead a small
		// triangle, SELECT's step a white line under its column, also when a
		// Chick holds the step (SET TRIG and the readout act on SELECT's step).
		// Where they meet, the line breaks around the triangle.
		const float markW = mm2px(0.9f), markH = mm2px(1.2f);
		const float markY = runCount > 0 ? bracketY + 0.5f * bracketPx + mm2px(0.4f)
		                    : dots      ? dotY + 0.5f * dotRowPx + mm2px(0.4f)
		                                : gy + gh + mm2px(0.6f);
		int play = s.playhead - first;
		bool showPlay = plot && !rec && count > 0 && play >= 0 && play < shown;
		if (plot && !rec && count > 0 && sel >= first && sel < first + shown) {
			float cx = x0 + slotW * (sel - first + 0.5f), half = 0.5f * colW;
			// Its foot level with the triangle's base
			float lh = mm2px(0.5f), ly = markY + markH - lh;
			nvgBeginPath(vg);
			if (showPlay && play == sel - first) {
				float gap = markW + mm2px(0.4f);
				if (half > gap) {
					nvgRect(vg, cx - half, ly, half - gap, lh);
					nvgRect(vg, cx + gap, ly, half - gap, lh);
				}
			}
			else
				nvgRect(vg, cx - half, ly, colW, lh);
			nvgFillColor(vg, shapeui::screenColor(white));
			nvgFill(vg);
		}
		if (showPlay) {
			float cx = x0 + slotW * (play + 0.5f);
			nvgBeginPath(vg);
			nvgMoveTo(vg, cx, markY);
			nvgLineTo(vg, cx + markW, markY + markH);
			nvgLineTo(vg, cx - markW, markY + markH);
			nvgClosePath(vg);
			nvgFillColor(vg, shapeui::screenColor(white));
			nvgFill(vg);
		}
		nvgRestore(vg);

		std::shared_ptr<window::Font> font = shapeui::loadFont();
		if (!font)
			return;
		nvgFontFaceId(vg, font->handle);

		// Who edits each column, as text by the 0 line on the side away from the
		// column, in its color: with more than one Chick, the Chick's number
		// where no bracket says it; in color-blind mode also E for EDIT's step
		// and the channel number for a Chick's (the Chick's number then
		// underlined, to tell the two apart). More than one stacks away from the line.
		// With no room there (the line at the plot's edge) they go inside the
		// column in the screen's color, or past its end if it's too short.
		bool colorBlind = module && module->colorBlindOn();
		if ((colorBlind || chicks > 1) && plot && !rec && count > 0) {
			const float labelPx = mm2px(2.2f * kText), lh = labelPx, gap = mm2px(0.4f);
			shapeui::fontSize(vg, labelPx);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			for (int j = 0; j < shown; j++) {
				int step = first + j;
				struct Label {
					std::string text;
					NVGcolor color;
					bool underline;
				};
				Label labels[3];
				int n = 0;
				if (colorBlind && step == sel && !selOwnedByChick)
					labels[n++] = {"E", white, false};
				if (int i = ownedBy[j]; i >= 0) {
					NVGcolor c = chick::color(i % chick::kChannels);
					if (colorBlind)
						labels[n++] = {string::f("%d", i % chick::kChannels + 1), c, false};
					if (chicks > 1 && !inRun[j])
						labels[n++] = {string::f("%d", i / chick::kChannels + 1), c, colorBlind};
				}
				if (n == 0)
					continue;
				float top, bottom;
				columnSpan(j, top, bottom);
				bool up = vals[j] >= r.base();
				float need = gap + n * lh;
				// dir: +1 stacks downward from start, -1 upward
				float start = up ? bottom + gap : top - gap;
				float dir = up ? 1.f : -1.f;
				bool inside = false;
				if (up ? start + n * lh > gy + gh : start - n * lh < gy) {
					if (bottom - top >= need) {
						inside = true;
						start = up ? bottom - gap : top + gap;
						dir = -dir;
					}
					else {
						start = up ? top - gap : bottom + gap;
						dir = -dir;
					}
				}
				float cx = x0 + slotW * (j + 0.5f);
				for (int k = 0; k < n; k++) {
					NVGcolor c = inside ? shapeui::backgroundColor() : labels[k].color;
					if (step >= length)
						c = nvgTransRGBAf(c, 0.45f);
					nvgFillColor(vg, shapeui::screenColor(c));
					float cy = start + dir * lh * (k + 0.5f);
					nvgText(vg, cx, cy, labels[k].text.c_str(), nullptr);
					if (labels[k].underline) {
						float b[4];
						nvgTextBounds(vg, cx, cy, labels[k].text.c_str(), nullptr, b);
						float uy = cy + 0.42f * labelPx;
						nvgBeginPath(vg);
						nvgMoveTo(vg, b[0], uy);
						nvgLineTo(vg, b[2], uy);
						nvgStrokeWidth(vg, mm2px(0.2f));
						nvgStrokeColor(vg, shapeui::screenColor(c));
						nvgStroke(vg);
					}
				}
			}
		}

		// The brackets: a line under the run's columns, ends turned up, with
		// the Chick's number in a gap in the middle
		if (runCount > 0 && plot) {
			shapeui::fontSize(vg, bracketPx);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			float inset = 0.5f * (slotW - colW), tick = mm2px(0.6f);
			for (int k = 0; k < runCount; k++) {
				const Run& run = runs[k];
				float a = x0 + slotW * run.from + inset, z = x0 + slotW * (run.to + 1) - inset, m = 0.5f * (a + z);
				std::string num = string::f("%d", run.chick + 1);
				float b[4];
				nvgTextBounds(vg, m, bracketY, num.c_str(), nullptr, b);
				float g = 0.5f * (b[2] - b[0]) + mm2px(0.6f);
				float alpha = first + run.from < length ? 1.f : 0.45f;
				nvgBeginPath(vg);
				nvgMoveTo(vg, a, bracketY - tick);
				nvgLineTo(vg, a, bracketY);
				nvgLineTo(vg, m - g, bracketY);
				nvgMoveTo(vg, m + g, bracketY);
				nvgLineTo(vg, z, bracketY);
				nvgLineTo(vg, z, bracketY - tick);
				nvgStrokeWidth(vg, mm2px(0.2f));
				nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::mutedColor(), alpha)));
				nvgStroke(vg);
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::inkColor(), alpha)));
				nvgText(vg, m, bracketY, num.c_str(), nullptr);
			}
		}


		// Header: steps (played/all), clock, edit mode, direction; the tempo at the right:
		// TEMPO on the internal clock, the triggers' rate with CLOCK patched, and in Detect
		// the take's tempo and swing, or with no grid found, TEMPO as a speed
		// Spelled out when it all fits, else short names, then less tempo, then no direction
		float bpmShown = 0.f;
		int speedPct = 0;
		int swing = 50;
		if (s.clockSource == ClockSource::Clock)
			bpmShown = s.playBpm;
		else if (s.clockSource == ClockSource::Trigger)
			bpmShown = s.trigBpm;
		else if (!rec && count > 0) {
			if (s.seq.grid)
				bpmShown = s.playBpm;
			else
				speedPct = (int) std::lround(100.0 * s.playBpm / mockingbirdReferenceBpm(s.seq));
			swing = (int) std::lround(s.seq.swing * 100.0);
		}
		std::string steps = (!rec && length < count) ? string::f("%d/%d STEPS", length, count) : string::f("%d %s", count, rec ? "EVENTS" : "STEPS");
		auto headFor = [&](bool full, bool withDir) {
			return withDir ? string::f("%s  %s  %s  %s", steps.c_str(), clockName(s.clockSource, full), modeName(s.editMode, full), directionName(s.direction, full))
			               : string::f("%s  %s  %s", steps.c_str(), clockName(s.clockSource, full), modeName(s.editMode, full));
		};
		auto tempoFor = [&](bool full, bool withBpm) {
			std::string bpm = !withBpm ? ""
			                : bpmShown > 0.f ? string::f("%d BPM", (int) std::lround(bpmShown))
			                : speedPct > 0 ? string::f(full ? "SPEED %d%%" : "SPD %d%%", speedPct)
			                : "";
			std::string sw = swing != 50 ? string::f(full ? "SWING %d%%" : "SW %d%%", swing) : "";
			return bpm.empty() ? sw : (sw.empty() ? bpm : bpm + " " + sw);
		};
		// On one line the value's slot, as wide as values get in this edit mode
		// (+10.000V; C#-1 -50c), ends at the right edge, with STEP n ending one
		// space before it, so neither jumps as SELECT turns. The header has
		// what's left, two spaces clear of the widest step (STEP 256), keeping
		// the step and its value closer to each other than to the tempo. On two
		// lines STEP n starts the line and the value starts 10 characters in.
		const int valueChars = s.editMode == shapes::EditMode::Continuous ? 8 : 9;
		const float valueX = oneLine ? gx + gw - shapeui::textWidth(readoutPx, valueChars) : gx + shapeui::textWidth(readoutPx, 10);
		const float stepEnd = valueX - shapeui::textWidth(readoutPx, 1);
		const float headW = oneLine ? stepEnd - gx - shapeui::textWidth(readoutPx, 8 + 2) : gw;
		auto fits = [&](const std::string& hd, const std::string& tx) {
			return shapeui::textWidth(headerPx, hd.size() + 2 + tx.size()) <= headW;
		};
		std::string head = headFor(true, true);
		std::string tempo = tempoFor(true, true);
		if (!fits(head, tempo)) {
			head = headFor(false, true);
			tempo = tempoFor(false, true);
		}
		if (!fits(head, tempo))
			tempo = tempoFor(false, false);
		if (!fits(head, tempo))
			tempo.clear();
		if (!fits(head, tempo))
			head = headFor(false, false);
		shapeui::fontSize(vg, headerPx);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, shapeui::screenColor(shapeui::playTextColor()));
		nvgText(vg, gx, headerY, head.c_str(), nullptr);
		if (!tempo.empty()) {
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(shapeui::timeTextColor()));
			nvgText(vg, gx + headW, headerY, tempo.c_str(), nullptr);
		}

		// Readout: the selected step and its value; recording, the newest event's
		shapeui::fontSize(vg, readoutPx);
		// A Chick channel's edit takes the readout, in its color, for a while
		if (!chickSeeded) {
			seenChickEdit = s.chickEditSerial;
			chickSeeded = true;
		}
		else if (s.chickEditSerial != seenChickEdit) {
			seenChickEdit = s.chickEditSerial;
			chickEditAt = now;
		}
		int shownStep = sel;
		NVGcolor readoutInk = shapeui::inkColor();
		int ci = s.chickEditCursor;
		if (now - chickEditAt < kChickReadoutSeconds && ci >= 0 && ci < chick::kCursors && ci < s.chickCount * chick::kChannels) {
			int step = s.cursorSteps[ci];
			if (step >= 0 && step < count) {
				shownStep = step;
				readoutInk = chick::color(ci % chick::kChannels);
			}
		}
		if (!rec && count > 0) {
			std::string step = string::f("STEP %d", shownStep + 1);
			nvgTextAlign(vg, (oneLine ? NVG_ALIGN_RIGHT : NVG_ALIGN_LEFT) | NVG_ALIGN_BASELINE);
			// In the value's color, so the readout reads as one
			nvgFillColor(vg, shapeui::screenColor(readoutInk));
			nvgText(vg, oneLine ? stepEnd : gx, readoutY, step.c_str(), nullptr);
			// The value at its fixed place (see valueX)
			std::string value = valueText(s.seq.values[shownStep], s.editMode);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(readoutInk));
			nvgText(vg, valueX, readoutY, value.c_str(), nullptr);
		}
		else if (rec && shown > 0) {
			std::string value = valueText(vals[shown - 1], s.editMode);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(recColor()));
			nvgText(vg, oneLine ? valueX : gx, readoutY, value.c_str(), nullptr);
		}

		// Footer: REC, else a message; the page's steps on the right when the sequence has more than one page
		float fy = box.size.y - mm2px(2.f);
		shapeui::fontSize(vg, footerPx);
		char text[kMessageChars + 1] = {};
		const char* status = nullptr;
		NVGcolor statusColor = shapeui::inkColor();
		std::string recText;
		if (rec) {
			// Once a loop is confirmed its length stays up for the rest of the recording
			recText = s.liveLoop > 0 ? string::f("REC  LOOP: %d", s.liveLoop) : "REC";
			status = recText.c_str();
			statusColor = recColor();
		}
		else if (module && module->readMessage(text, now))
			status = text;
		// The flash's LOOP n takes the status's place, and fades back to it.
		// Once recording has stopped, a message (the final analysis's own
		// result) keeps the place, so two labels never overlap.
		bool flashLabel = flash > 0.f && !rec && !status;
		float labelAlpha = flashLabel ? flash : 0.f;
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		if (status && labelAlpha < 1.f) {
			nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(statusColor, 1.f - labelAlpha)));
			nvgText(vg, gx, fy, status, nullptr);
		}
		// With nothing else to say: the saved sequence these steps match, cut to fit
		if (!rec && !status && labelAlpha < 1.f && module) {
			std::string name = module->sequenceTitle();
			size_t room = (size_t) std::max(0.f, (gw * 0.75f) / std::max(1.f, shapeui::textWidth(footerPx, 1)));
			if (name.size() > room)
				name = room > 3 ? name.substr(0, room - 3) + "..." : "";
			if (!name.empty()) {
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(shapeui::mutedColor(), 1.f - labelAlpha)));
				nvgText(vg, gx, fy, name.c_str(), nullptr);
			}
		}
		if (flashLabel) {
			std::string loop = string::f("LOOP: %d", s.flashLoop);
			nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(flashColor(), flash)));
			nvgText(vg, gx, fy, loop.c_str(), nullptr);
		}
		if (!rec && count > shapes::kViewSteps && shown > 0) {
			std::string page = string::f("%d-%d", first + 1, first + shown);
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, shapeui::screenColor(shapeui::timeTextColor()));
			nvgText(vg, gx + gw, fy, page.c_str(), nullptr);
		}

		// ADD refused: two quick red pulses over the whole screen
		if (module) {
			uint32_t alert = module->alertCount();
			if (!alertSeeded) {
				seenAlert = alert;
				alertSeeded = true;
			}
			else if (alert != seenAlert) {
				seenAlert = alert;
				alertAt = now;
			}
			double age = now - alertAt;
			if (age >= 0.0 && age < kAlertSeconds) {
				// |sin| gives two pulses across the alert, fading toward its end
				float a = (float) (std::fabs(std::sin(age / kAlertSeconds * 2.0 * M_PI)) * (1.0 - 0.5 * age / kAlertSeconds));
				NVGcolor red = nvgRGB(0xff, 0x3b, 0x3b);
				nvgBeginPath(vg);
				nvgRect(vg, 0, 0, box.size.x, box.size.y);
				nvgFillColor(vg, shapeui::screenColor(nvgTransRGBAf(red, 0.28f * a)));
				nvgFill(vg);
				nvgStrokeWidth(vg, mm2px(0.6f));
				nvgStrokeColor(vg, shapeui::screenColor(nvgTransRGBAf(red, a)));
				nvgStroke(vg);
			}
		}
	}
};

widget::Widget* createMockingbirdDisplay(math::Vec pos, MockingbirdView* view) {
	MockingbirdDisplay* display = createWidget<MockingbirdDisplay>(pos);
	display->module = view;
	return display;
}
