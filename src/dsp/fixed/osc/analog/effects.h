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

#include "dsp/fixed/osc/analog/core.h"
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief Effects: the fixed vocabulary between warps and what they warp, and what a warp is.
///
/// A warp never sees the unit it warps, and a unit never sees a warp: a warp writes effects for its target, and the
/// driver turns its target's effects into the lanes that unit is rendered from. A warp that combines existing effects
/// needs no change anywhere but its row (rows.h). A new kind of effect is a field here and its handling in the driver,
/// once, for every unit.
namespace deluge::dsp::fixed::analog {

/// What the warpers left for one unit, for one block. An empty span means no warp gave it that effect
struct Effects {
	/// FM / PM: added to the phase each sample is read at, UQ32 (2^32 is a cycle; wraps). Every warp's offsets summed
	std::span<const uint32_t> phase_offset;
};

/// Collects what the warpers leave for one target over a block, into storage the caller owns
class EffectsBuilder {
public:
	/// @param phase_offset_storage Room for the block's phase offsets, its size rounded up to 4
	/// @param n The block's length
	EffectsBuilder(std::span<uint32_t> phase_offset_storage, size_t n) : phase_offset_{phase_offset_storage}, n_{n} {}

	/// The target's phase offsets, for a warp to add into. All zero the first time a warp asks for them in a block, so
	/// the first warp to give a target FM starts them and any other adds on top
	[[nodiscard]] std::span<uint32_t> phase_offset() {
		if (!has_phase_offset_) {
			std::fill_n(phase_offset_.begin(), padded(), 0u);
			has_phase_offset_ = true;
		}
		return phase_offset_.first(padded());
	}

	/// The effects the warps gave the target
	[[nodiscard]] Effects effects() const {
		return {.phase_offset = has_phase_offset_ ? std::span<const uint32_t>{phase_offset_.first(n_)}
		                                          : std::span<const uint32_t>{}};
	}

	[[nodiscard]] size_t size() const { return n_; }

private:
	[[nodiscard]] size_t padded() const { return (n_ + 3) & ~size_t{3}; }

	std::span<uint32_t> phase_offset_;
	size_t n_;
	bool has_phase_offset_ = false;
};

/// A warp type (FM, and later sync, sub, ...):
///  - `Core`: its base shape, an OscillatorCore, rendered by the driver like any oscillator so that a warp can itself
///    be warped (warper 2 on warper 1)
///  - `increment(target_increment, params)`: its pitch, a ratio of its target's
///  - `feedback(params)`: how much its base shape's output feeds back into its own phase (cycles per unit of output,
///    ramped across the block), 0 for none
///  - `publish(rendered, params, target)`: turns its rendered block (float, ±1) into effects for its target
template <class W>
concept Warp = requires(uint32_t target_increment, const BlockParams& params, std::span<const float> rendered,
                        EffectsBuilder& target) {
	requires OscillatorCore<typename W::Core>;
	{ W::increment(target_increment, params) } -> std::same_as<uint32_t>;
	{ W::feedback(params) } -> std::same_as<BlockParams::Ramp>;
	W::publish(rendered, params, target);
};

} // namespace deluge::dsp::fixed::analog
