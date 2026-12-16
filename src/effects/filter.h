/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/filter/filter_set.h"
#include "dsp/fixed/noise/cong.h"
#include "effects/param_fragment.h"
#include "effects/params.h"
#include "effects/state.h"

#include <array>
#include <cstdint>
#include <span>

namespace deluge::effects {

/// The low-pass cutoff param's fully open position.
inline constexpr dsp::Q<31> kLpfFullyOpen = dsp::Q<31>::max();
/// The high-pass cutoff param's fully open position: its minimum.
inline constexpr dsp::Q<31> kHpfFullyOpen = dsp::Q<31>::min();
/// A morph param's minimum, where the morph does nothing.
inline constexpr dsp::Q<31> kMorphMinimum = dsp::Q<31>::min();

/// @brief One block's filter params as the owner resolved them: each filter's final values, which the filters run
/// at, and the params' own values, which decide whether each filter runs at all.
struct FilterParams {
	/// The low-pass cutoff's final value, Q31 (see dsp::fixed::FilterConfig::frequency).
	dsp::Q<31> lpf_frequency;
	/// The low-pass resonance's final value, at most 1.
	dsp::Q<29> lpf_resonance;
	/// The low-pass morph's final value.
	dsp::Q<29> lpf_morph;
	/// The high-pass cutoff's final value.
	dsp::Q<31> hpf_frequency;
	/// The high-pass resonance's final value, at most 1.
	dsp::Q<29> hpf_resonance;
	/// The high-pass morph's final value.
	dsp::Q<29> hpf_morph;
	/// The low-pass cutoff param's own value (kLpfFullyOpen fully open).
	dsp::Q<31> lpf_frequency_param;
	/// The low-pass morph param's own value (kMorphMinimum at its minimum).
	dsp::Q<31> lpf_morph_param;
	/// The high-pass cutoff param's own value (kHpfFullyOpen fully open).
	dsp::Q<31> hpf_frequency_param;
	/// The high-pass morph param's own value (kMorphMinimum at its minimum).
	dsp::Q<31> hpf_morph_param;
	/// Whether the drive ladder may oversample: false under CPU load. No default, so every caller says which.
	bool allow_oversampling;
};

/// @brief A host chain's filters (a kit's, an audio track's, the song's): a low-pass and a high-pass in the modes and
/// route the owner's filter state names, each running only while its params can change the sound.
///
/// The low-pass runs in drive mode always (its saturation colours the sound even fully open), otherwise while its
/// cutoff param is below fully open or its morph above minimum. The high-pass runs while its cutoff param or its
/// morph is above minimum.
class Filter {
public:
	/// @brief The cutoff param value below which the low-pass runs: from here up to kLpfFullyOpen (45 LSBs above)
	/// counts as open.
	static constexpr dsp::Q<31> kLowPassOpen = dsp::Q<31>::from_raw(2147483602);

	/// @brief The filters' params' stored words (Q31 knob positions).
	struct Words {
		int32_t lpf_frequency;
		int32_t lpf_resonance;
		int32_t lpf_morph;
		int32_t hpf_frequency;
		int32_t hpf_resonance;
		int32_t hpf_morph;
		bool operator==(const Words&) const = default;
	};

	/// @brief The filters' params, in @ref Words order. Neutrals: the cutoffs Q31 of the filter's frequency scale, the
	/// resonances and morphs Q29 (2^29 is 1).
	static constexpr std::array<EffectParam, 6> kParams = params::kFilterParams;

	/// @brief The block's param values from the params' words.
	/// @param words The stored words.
	/// @param allow_oversampling Whether the drive ladder may oversample (false under CPU load).
	/// @return The param values.
	[[nodiscard]] static FilterParams params_from(const Words& words, bool allow_oversampling);

	/// @brief Takes one block's settings.
	/// @param state The owner's filter modes and route.
	/// @param params The block's param values.
	/// @param post_fx_volume The owner's post-FX volume going in, Q27: 2^27 unity.
	/// @return The owner's post-FX volume after the filters' compensation, Q27: each running filter's, and the set's
	/// scaling that keeps the level at 50% resonance.
	[[nodiscard]] dsp::Q<27> configure(const FilterState& state, const FilterParams& params, dsp::Q<27> post_fx_volume);

	/// @brief Filters a stereo @p block in place, as last configured.
	/// @param scratch The audio tier's filter scratch, each span at least two samples per frame of @p block.
	/// @param noise The synth's noise stream, which the low-pass ladder draws from.
	void process(std::span<dsp::StereoSample> block, dsp::fixed::FilterScratch scratch, dsp::fixed::Cong& noise);

	/// @brief Both filters off and their state zero (see dsp::fixed::FilterSet::reset).
	void reset() { set_.reset(); }

private:
	dsp::fixed::FilterSet set_;
};

} // namespace deluge::effects
