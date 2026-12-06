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
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/shaper_stage.h"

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

/// @brief The shaper's and the filter/amp's blocks from @p p: the SVF's cutoff over the sample rate as a multiply by
/// its reciprocal (as the rows built it before the tone stages), unit gain (velocity reaches the level by the layer's
/// matrix), the vactrol's rates lane by lane from the decay and colour.
template <class V>
void tone_blocks(const ToneParamsT<V>& p, float sample_rate, ShaperStage::BlockT<V>& shaper,
                 FilterAmpStage::BlockT<V>& filter_amp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	shaper = ShaperStage::block<V>(p.shaper_amount);
	filter_amp.gain = V{1.F};
	filter_amp.svf =
	    dsp::fp::Svf::coefficients(dsp::fp::Svf::SettingsT<V>{.cutoff = p.cutoff_hz * V{1.F / sample_rate}, .q = p.q});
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
