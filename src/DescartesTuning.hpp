#pragma once
#include "plugin.hpp"
#include "descartes/DescartesEngine.hpp"

// Descartes Tuning: a dev-tool expander, not for release. Placed next to
// Descartes (either side; Calque may sit on the other), its knobs set the
// percussion model's Tuning live. EXPORT writes the knob values to a text file.

struct DescartesTuning : Module {
	enum ParamId {
		// Pair penalties: the later output loses this when the earlier fired
		PAIR_HI_LO_PARAM,
		PAIR_HI_BELL_PARAM,
		PAIR_HI_SHAKER_PARAM,
		PAIR_LO_BELL_PARAM,
		PAIR_LO_SHAKER_PARAM,
		PAIR_BELL_SHAKER_PARAM,
		// Percussion vs K/S/H: output-major, then K, S, H (Tuning::ksh)
		HI_VS_K_PARAM,
		HI_VS_S_PARAM,
		HI_VS_H_PARAM,
		LO_VS_K_PARAM,
		LO_VS_S_PARAM,
		LO_VS_H_PARAM,
		BELL_VS_K_PARAM,
		BELL_VS_S_PARAM,
		BELL_VS_H_PARAM,
		SHAKER_VS_K_PARAM,
		SHAKER_VS_S_PARAM,
		SHAKER_VS_H_PARAM,
		// One density for both HAND outputs
		DENSITY_HAND_PARAM,
		DENSITY_BELL_PARAM,
		DENSITY_SHAKER_PARAM,
		FLOOR_K_PARAM,
		FLOOR_S_PARAM,
		FLOOR_H_PARAM,
		JITTER_PARAM,
		INTERPLAY_PARAM,
		EXPORT_PARAM,
		PARAMS_LEN
	};

	DescartesTuning();
	// The knobs as a Tuning, INTERPLAY applied. No allocation: Descartes calls
	// it from the audio thread.
	void readTuning(descartes::Tuning& t);
	// The knobs as a Tuning, INTERPLAY not applied (what EXPORT writes).
	void readKnobs(descartes::Tuning& t);
	// EXPORT: a save dialog, then the file. UI thread only.
	void exportTuning();
};
