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
	ShaperKind shaper = ShaperKind::None;             ///< The shaper slot's kind.
	FilterAmpPath filter_amp = FilterAmpPath::SvfAmp; ///< The filter/amp's path.
	bool operator==(const ToneSound&) const = default;
};

// Cycles per sample of a bank on the A9 at n = 128, medians of three runs of the float_pool_stages list, 2026-12-06
// (the LPG paths at their control rate) (docs/dev/a9_dsp_performance.md, "Pool stages"): each a case less its
// reference, times its parts.

/// @brief What the tone chain costs over today's SVF and amp stages with nothing chosen (None, SvfAmp):
/// fp_tone_plain_N less fp_pool_warp_N.
inline constexpr CostTable kToneChainCosts{.mono = 2.22f, .poly2 = 3.82f, .poly4 = 4.80f};
/// @brief What each shaper kind adds over None as voice lanes (a part per lane), by ShaperKind, for a bank of each
/// width. Poly4 runs voice lanes, so its entry is measured: fp_tone_<kind>_4 less fp_tone_plain_4, times 4. Mono and
/// Poly2 run sample lanes, so theirs are the sample-laned entry less the `sample_lanes` breakover's difference per
/// bank (sl_warm_<kind>_N_sample less sl_warm_<kind>_N_voice, times N). Never paste an fp_tone figure into a width
/// that runs the other layout (docs/dev/device_benchmarking.md, section 5). 2026-12-11.
inline constexpr std::array<CostTable, 7> kToneShaperCosts{{
    {},                                                    // None
    {.mono = 133.85f, .poly2 = 169.24f, .poly4 = 248.74f}, // Fold
    {.mono = 138.50f, .poly2 = 177.90f, .poly4 = 252.56f}, // Fold2
    {.mono = 86.65f, .poly2 = 119.27f, .poly4 = 143.76f},  // Parabolic
    {.mono = 113.89f, .poly2 = 155.40f, .poly4 = 254.12f}, // Table
    {.mono = 116.41f, .poly2 = 143.79f, .poly4 = 162.24f}, // Crush
    {.mono = 59.01f, .poly2 = 91.51f, .poly4 = 108.78f},   // Drive
}};
/// @brief What each shaper kind adds over None as sample lanes (each part's samples four to a step), by ShaperKind.
/// Mono and Poly2 run sample lanes, so theirs are measured: fp_tone_<kind>_N less fp_tone_plain_N, times N (the mean
/// of three runs). Poly4's is the voice-laned entry plus the breakover's difference per bank, as above. 2026-12-11.
inline constexpr std::array<CostTable, 7> kToneShaperSampleCosts{{
    {},                                                   // None
    {.mono = 58.57f, .poly2 = 128.78f, .poly4 = 285.48f}, // Fold
    {.mono = 59.59f, .poly2 = 130.93f, .poly4 = 305.70f}, // Fold2
    {.mono = 33.28f, .poly2 = 80.50f, .poly4 = 186.76f},  // Parabolic
    {.mono = 64.18f, .poly2 = 143.67f, .poly4 = 329.52f}, // Table
    {.mono = 41.30f, .poly2 = 93.24f, .poly4 = 220.41f},  // Crush
    {.mono = 25.63f, .poly2 = 64.59f, .poly4 = 148.16f},  // Drive
}};

/// @brief Shaper kind @p kind's cost at each width in the layout kShaperSampleLaned chose for it.
[[nodiscard]] constexpr CostTable shaper_costs(ShaperKind kind) {
	const auto k = static_cast<std::size_t>(kind);
	const CostTable& voice = kToneShaperCosts[k];
	const CostTable& sample = kToneShaperSampleCosts[k];
	const auto& laned = kShaperSampleLaned[k];
	return {.mono = laned[0] ? sample.mono : voice.mono,
	        .poly2 = laned[1] ? sample.poly2 : voice.poly2,
	        .poly4 = laned[2] ? sample.poly4 : voice.poly4};
}

/// @brief Whether every width's chosen layout is the cheaper in the tables: the choice and the costs agree.
/// @details The tables are warm figures and the choice follows cold runs, which agree today at every width. Should a
/// re-measure find them disagreeing, kShaperSampleLaned still follows cold: book that width's entries from the cold
/// runs (less the sweep) so this check stays true, and say so beside the entry.
[[nodiscard]] consteval bool shaper_layouts_cheaper() {
	for (std::size_t k = 0; k < kToneShaperCosts.size(); ++k) {
		const CostTable& voice = kToneShaperCosts[k];
		const CostTable& sample = kToneShaperSampleCosts[k];
		const auto& laned = kShaperSampleLaned[k];
		const std::array<bool, 3> sample_cheaper{sample.mono < voice.mono, sample.poly2 < voice.poly2,
		                                         sample.poly4 < voice.poly4};
		for (std::size_t w = 0; w < 3; ++w) {
			if (k != 0 && laned[w] != sample_cheaper[w]) {
				return false;
			}
		}
	}
	return true;
}
static_assert(shaper_layouts_cheaper(), "kShaperSampleLaned picks a layout its cost tables say is dearer");

/// @brief What each filter/amp path adds over SvfAmp, by FilterAmpPath: fp_tone_follow_N and fp_tone_strike_N less
/// fp_tone_plain_N.
inline constexpr std::array<CostTable, 3> kToneFilterAmpCosts{{
    {},                                                    // SvfAmp
    {.mono = 107.99f, .poly2 = 137.38f, .poly4 = 182.64f}, // LpgFollow
    {.mono = 111.21f, .poly2 = 112.60f, .poly4 = 157.80f}, // LpgStrike
}};

/// @brief What a row's tone chain adds to its bank costs over today's SVF and amp stages: the chain's own, then its
/// shaper kind's at each width's chosen layout (shaper_costs) and its filter/amp path's.
[[nodiscard]] constexpr CostTable tone_costs(const ToneSound& tone) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const CostTable s = shaper_costs(tone.shaper);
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
/// the vactrol's rates, lane by lane. SvfAmp leaves the LPG fields as they were: it reads none of them, and their
/// rates cost two exp2 a lane.
template <class V>
void tone_blocks(const ToneParamsT<V>& p, float sample_rate, FilterAmpPath path, ShaperStage::BlockT<V>& shaper,
                 FilterAmpStage::BlockT<V>& filter_amp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	shaper = ShaperStage::block<V>(p.shaper_amount);
	filter_amp.gain = V{1.F};
	filter_amp.svf =
	    dsp::fp::Svf::coefficients(dsp::fp::Svf::SettingsT<V>{.cutoff = p.cutoff_hz * V{1.F / sample_rate}, .q = p.q});
	if (path == FilterAmpPath::SvfAmp) {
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
