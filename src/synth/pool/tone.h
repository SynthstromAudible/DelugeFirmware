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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/u32_pack.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/shaper_stage.h"

#include <array>
#include <cstddef>

/// @file
/// @brief A float row's tone: its shaper slot and its filter/amp, the sound's choices of each and the blocks a row
/// writes for them from its params.
namespace deluge::synth::fp {

/// @brief A sound's tone choices: what its shaper slot runs and which filter/amp path it takes.
struct ToneSound {
	ShaperKind shaper = ShaperKind::NONE;              ///< The shaper slot's kind.
	FilterAmpPath filter_amp = FilterAmpPath::SVF_AMP; ///< The filter/amp's path.
	bool operator==(const ToneSound&) const = default;
};

// Cycles per sample of a bank on the A9 at n = 128, medians of three runs of the float_pool_stages list, 2026-12-06
// (the LPG paths at their control rate) (docs/dev/a9_dsp_performance.md, "Pool stages"): each a case less its
// reference, times its parts.

/// @brief What the tone chain costs over today's SVF and amp stages with nothing chosen (NONE, SVF_AMP):
/// fp_tone_plain_N less fp_pool_warp_N.
inline constexpr CostTable kToneChainCosts{.mono = 3.52f, .poly2 = 5.22f, .poly4 = 9.08f};
/// @brief What each shaper kind adds over NONE, by ShaperKind: fp_tone_<kind>_N less fp_tone_plain_N.
inline constexpr std::array<CostTable, 7> kToneShaperCosts{{
    {},                                                    // NONE
    {.mono = 137.29f, .poly2 = 194.66f, .poly4 = 233.68f}, // FOLD
    {.mono = 136.86f, .poly2 = 195.04f, .poly4 = 235.68f}, // FOLD_2
    {.mono = 92.06f, .poly2 = 122.72f, .poly4 = 137.76f},  // PARABOLIC
    {.mono = 117.12f, .poly2 = 155.18f, .poly4 = 245.44f}, // TABLE
    {.mono = 122.03f, .poly2 = 170.08f, .poly4 = 157.52f}, // CRUSH
    {.mono = 63.08f, .poly2 = 97.84f, .poly4 = 107.36f},   // DRIVE
}};
/// @brief What each filter/amp path adds over SVF_AMP, by FilterAmpPath: fp_tone_follow_N and fp_tone_strike_N less
/// fp_tone_plain_N.
inline constexpr std::array<CostTable, 3> kToneFilterAmpCosts{{
    {},                                                    // SVF_AMP
    {.mono = 139.30f, .poly2 = 197.72f, .poly4 = 242.00f}, // LPG_FOLLOW
    {.mono = 142.14f, .poly2 = 172.92f, .poly4 = 214.20f}, // LPG_STRIKE
}};

/// @brief What a row's tone chain adds to its bank costs over today's SVF and amp stages: the chain's own, then its
/// shaper kind's and its filter/amp path's.
[[nodiscard]] constexpr CostTable tone_costs(const ToneSound& tone) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const CostTable& s = kToneShaperCosts[static_cast<std::size_t>(tone.shaper)];
	const CostTable& f = kToneFilterAmpCosts[static_cast<std::size_t>(tone.filter_amp)];
	return (kToneChainCosts + s) + f;
}

/// @brief The values a row's tone blocks come from, over V (a lane per part).
template <class V>
struct ToneParamsT {
	V cutoff_hz{};     ///< The SVF's cutoff, Hz.
	V q{};             ///< The SVF's Q.
	V shaper_amount{}; ///< The shaper's amount, 0 to 1.
	V level{};         ///< The LPG's level, 0 to 1.
	V colour{};        ///< The LPG's colour, 0 to 1.
	V decay{};         ///< The LPG's decay, 0 to 1.
	V pitch{};         ///< The part's f0/fs: the strike's attack is MI's 2·f0/fs.
};

/// @brief The shaper's and the filter/amp's blocks from @p p for a sound on @p path: the shaper's amount, the SVF's
/// cutoff over the sample rate as a multiply by its reciprocal (as the rows built it before the tone stages) and unit
/// gain (velocity reaches the level by the layer's matrix); on the LPG paths also the level, colour, strike attack and
/// the vactrol's rates, lane by lane. SVF_AMP leaves the LPG fields as they were: it reads none of them, and their
/// rates cost two exp2 a lane.
template <class V>
void tone_blocks(const ToneParamsT<V>& p, float sample_rate, FilterAmpPath path, ShaperStage::BlockT<V>& shaper,
                 FilterAmpStage::BlockT<V>& filter_amp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	shaper = ShaperStage::block<V>(p.shaper_amount);
	filter_amp.gain = V{1.F};
	filter_amp.svf =
	    dsp::fp::Svf::coefficients(dsp::fp::Svf::SettingsT<V>{.cutoff = p.cutoff_hz * V{1.F / sample_rate}, .q = p.q});
	if (path == FilterAmpPath::SVF_AMP) {
		return;
	}
	filter_amp.level = p.level;
	filter_amp.colour = p.colour;
	filter_amp.attack = p.pitch * V{2.F};
	for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
		const VactrolRates rates =
		    vactrol_rates(dsp::fp::lane_of(p.decay, l), dsp::fp::lane_of(p.colour, l), sample_rate);
		dsp::fp::put_lane(filter_amp.short_decay, l, rates.short_decay);
		dsp::fp::put_lane(filter_amp.decay_tail, l, rates.decay_tail);
	}
}

} // namespace deluge::synth::fp
