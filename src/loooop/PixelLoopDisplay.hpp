#pragma once
#include "dsp/LoopEngine.hpp"
#include "display/LoopWaveformRenderer.hpp"
#include <cstdint>
#include <span>

// The loop display on MetaModule, drawn straight into the pixel buffer the
// firmware hands the module: its nanovg has no images, which the VCV widget
// (LoopDisplay.hpp) draws with. All calls come from the GUI context, while
// audio runs; the engine's display snapshot makes the reads safe.
class PixelLoopDisplay {
public:
	void show(int displayId, std::span<uint32_t> pixels, unsigned width) {
		if (pixels.empty() || width == 0)
			return;
		id_ = displayId;
		pixels_ = pixels;
		width_ = int(width);
		dirty_ = true;   // paint at least once, even if idle
		waveRevision_ = UINT32_MAX;
	}

	void hide(int displayId) {
		if (displayId == id_)
			pixels_ = {};
	}

	// Returns whether the pixels may have changed.
	bool draw(int displayId, const LoopEngine& engine) {
		loooop::SharedBlock::sweep();   // slots the looper let go of after its Reels went
		if (displayId != id_ || pixels_.empty())
			return false;
		const auto snap = engine.displaySnapshot();
		const bool active = snap.loopLen > 0 || snap.recording;
		if (!active && !dirty_)
			return false;
		dirty_ = active;   // one last repaint after going idle (e.g. Clear)
		const int height = int(pixels_.size()) / width_;
		const auto geometry = LoopWaveformRenderer::geometry(height, engine.numHeads());
		// The buffer keeps the last frame, so the waveform is only drawn again
		// when the recording or the Grid changes.
		const auto revision = engine.waveformRevision();
		if (waveRevision_ != revision || waveGrid_ != snap.grid) {
			LoopWaveformRenderer::renderWaveform(
				pixels_.data(), width_, geometry.waveHeight, engine, packARGB);
			waveRevision_ = revision;
			waveGrid_ = snap.grid;
		}
		LoopWaveformRenderer::renderLanes(
			pixels_.data() + size_t(geometry.waveHeight) * width_,
			width_, geometry.lanesHeight, geometry.laneHeight, engine, packARGB);
		return true;
	}

private:
	// MetaModule's pixel word, matching PixelRGBA::raw() in the SDK.
	static uint32_t packARGB(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
		return (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
	}

	int id_ = -1;
	std::span<uint32_t> pixels_{};
	int width_ = 0;
	bool dirty_ = false;
	std::uint32_t waveRevision_ = UINT32_MAX;
	std::uint32_t waveGrid_ = UINT32_MAX;
};
