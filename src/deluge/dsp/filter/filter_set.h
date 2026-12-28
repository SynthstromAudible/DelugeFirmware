/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "definitions_cxx.hpp"
#include "dsp/filter/hpladder.h"
#include "dsp/filter/lpg.h"
#include "dsp/filter/lpladder.h"
#include "dsp/filter/svf.h"
#include "dsp/stereo_sample.h"
#include "model/mod_controllable/filters/filter_config.h"
#include "util/fixedpoint.h"
#include <cstdint>

class Sound;

namespace deluge::dsp::filter {

union LowPass {
	LpLadderFilter ladder;
	LpgFilter lpg;
	SVFilter svf;
	LowPass() {}
};

union HighPass {
	HpLadderFilter ladder;
	SVFilter svf;
	HighPass() {}
};

class FilterSet {
public:
	FilterSet() { reset(); }
	void reset() { memset(this, 0, sizeof(FilterSet)); }

	/// @param lpfWideOpen The LPF is a 12dB or 24dB ladder open so far, and with so little resonance, that all it does
	/// is its gain. Only that is done then, until the ladder has first run
	/// @param hpfWideOpen The same for the HPF, of any kind, with its cutoff at the bottom. It keeps blocking DC
	int32_t setConfig(q31_t lpfFrequency, q31_t lpfResonance, FilterMode lpfmode, q31_t lpfMorph, q31_t hpfFrequency,
	                  q31_t hpfResonance, FilterMode hpfmode, q31_t hpfMorph, q31_t filterGain, FilterRoute routing,
	                  bool adjustVolumeForHPFResonance, q31_t* overallOscAmplitude, bool lpfWideOpen = false,
	                  bool hpfWideOpen = false);

	/// Whether lpfWideOpen and hpfWideOpen still matter to setConfig(). Once the filter has run they don't, until a
	/// reset(), so needn't be worked out
	[[nodiscard]] bool mayPassLPFOpen() const { return !ladderHasRun_; }
	[[nodiscard]] bool mayPassHPFOpen() const { return !hpfHasRun_; }

	/// A lowpass gate in the LPF slot is left out: voices run it in their output loops (see lpg())
	void renderLong(q31_t* startSample, q31_t* endSample, int32_t numSamples, int32_t sampleIncrememt = 1);

	// expects to receive an interleaved stereo stream
	void renderLongStereo(q31_t* startSample, q31_t* endSample);

	/// For a caller that applies a level of its own right after the filters. If all the next render has to do for the
	/// LPF is a gain, and nothing else follows it, leaves that out and returns it, for the caller to apply along with
	/// its level. Otherwise returns 1. That render has to come next, with no setConfig() in between.
	/// @param highestLevel The most the caller's level comes to in that render, which with the gain has to fit in q31
	[[nodiscard]] float leaveOutLPFGain(q31_t highestLevel) {
		return LPFOn && passLPFOpen_ ? leaveOutOpenLPFGain(highestLevel) : 1.f;
	}

	/// Whether the LPF slot is running the lowpass gate, which only a voice can run: it steps the gate's cell, runs its
	/// stages in its output loop and takes its level for the VCA (Voice::render), through lpg()
	[[nodiscard]] bool isLPGOn() const { return LPFOn && lpfMode_ == FilterMode::LPG; }
	LpgFilter& lpg() { return lpfilter.lpg; }
	[[nodiscard]] const LpgFilter& lpg() const { return lpfilter.lpg; }

	// used to check whether the filter is used at all
	inline bool isLPFOn() { return LPFOn; }
	inline bool isHPFOn() { return HPFOn; }
	inline bool isOn() { return HPFOn || LPFOn; }

	// What setConfig() was last given, and returned. The filters only need configuring again when that changes, and
	// reset() zeroes configValid_, so the first setConfig() after it always configures.
	struct ConfigArgs {
		q31_t lpfFrequency;
		q31_t lpfResonance;
		q31_t lpfMorph;
		q31_t hpfFrequency;
		q31_t hpfResonance;
		q31_t hpfMorph;
		q31_t filterGain;
		FilterMode lpfMode;
		FilterMode hpfMode;
		FilterRoute routing;
		bool lpfWideOpen;
		bool hpfWideOpen;
		bool driveMayOversample; // The hot ladder's oversampling also depends on AudioEngine::cpuDireness
		bool operator==(const ConfigArgs&) const = default;
	};

	/// What the last setConfig() was given: the values the filters were configured with. Not meaningful before the
	/// first setConfig() after a reset().
	[[nodiscard]] ConfigArgs const& lastConfig() const { return lastConfig_; }

private:
	FilterMode lpfMode_;
	FilterMode lastLPFMode_;
	FilterMode hpfMode_;
	FilterMode lastHPFMode_;
	FilterRoute routing_;

	void renderLPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement = 1);
	void renderLPFLongStereo(q31_t* startSample, q31_t* endSample);
	void renderHPFLongStereo(q31_t* startSample, q31_t* endSample);
	void renderHPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement = 1);

	/// leaveOutLPFGain(), for an LPF that's wide open
	float leaveOutOpenLPFGain(q31_t highestLevel);

	/// Stands in for an HPF that's wide open: its gain, less what the signal is off centre by. That is all it
	/// keeps of their response below 20Hz or so. Samples have to be next to each other
	void passHPFOpen(q31_t* startSample, q31_t* endSample, bool stereo);

	// all filters share a state. This is fine since they just hold plain data and initialization is handled by
	// reset/configure calls.  This is faster than using a variant at the cost of not throwing on incorrect access.
	// However since there are no invariants to uphold, the worst case scenario is an audio glitch so whatever
	// This cuts 250 bytes from the size of this class, which is fairly significant since every voice has a filterset
	LowPass lpfilter;
	HighPass hpfilter;

	bool LPFOn;
	bool HPFOn;
	bool passLPFOpen_;    // The ladder is on but wide open, so passOpen() stands in for it
	bool ladderHasRun_;   // and it can't any more
	float lpfPassedGain_; // what passOpen() is to apply
	bool lpfGainLeftOut_; // but not in the next render: see leaveOutLPFGain()

	bool passHPFOpen_; // The same for the HPF
	bool hpfHasRun_;
	float hpfPassedGain_;
	::StereoSample hpfPassedOffset_; // What the signal into it is off centre by

	ConfigArgs lastConfig_;
	q31_t lastFilterGain_;
	bool configValid_;
};
} // namespace deluge::dsp::filter
