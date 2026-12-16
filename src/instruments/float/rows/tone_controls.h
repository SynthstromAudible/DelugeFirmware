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
#include "dsp/float/osc/u32_pack.h"
#include "instruments/float/engine_row.h"
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/shaper_stage.h"
#include "synth/pool/tone.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief A float row's tone blocks from its params and its parts' notes: what WarpRow and WfmRow share.
namespace deluge::instruments::fp {

/// @brief Where a row keeps its tone params, by id.
struct ToneIds {
	uint32_t cutoff;        ///< The SVF's cutoff, Hz.
	uint32_t resonance;     ///< The SVF's Q.
	uint32_t shaper_amount; ///< The shaper's amount.
	uint32_t lpg_level;     ///< The LPG's level.
	uint32_t lpg_colour;    ///< The LPG's colour.
	uint32_t lpg_decay;     ///< The LPG's decay.
};

/// @brief The shaper's and the filter/amp's blocks for a bank (a lane per part) on @p path, from the row's @p values
/// by @p ids and, on the LPG paths, each part's pitch (note and tuning, f0/fs) for the strike's attack.
template <class V, std::size_t N>
void tone_controls(synth::fp::FilterAmpPath path, const ToneIds& ids, std::span<const V> values,
                   std::span<const PartInput, N> parts, const RowContext& context,
                   synth::fp::ShaperStage::BlockT<V>& shaper, synth::fp::FilterAmpStage::BlockT<V>& filter_amp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	V pitch{};
	if (path != synth::fp::FilterAmpPath::SvfAmp) {
		for (std::size_t l = 0; l < parts.size(); ++l) {
			const float note = parts[l].on.note + parts[l].tuning;
			dsp::fp::put_lane(pitch, l, 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate);
		}
	}
	synth::fp::tone_blocks<V>({.cutoff_hz = values[ids.cutoff],
	                           .q = values[ids.resonance],
	                           .shaper_amount = values[ids.shaper_amount],
	                           .level = values[ids.lpg_level],
	                           .colour = values[ids.lpg_colour],
	                           .decay = values[ids.lpg_decay],
	                           .pitch = pitch},
	                          context.sample_rate, path, shaper, filter_amp);
}

} // namespace deluge::instruments::fp
