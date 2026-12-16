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

#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/math.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief The float mod matrix's compiled program: a layer's cables per scope, as structures of arrays, depth cables
/// first. Immutable once compiled; it lives inline in the layer, no allocation.
namespace deluge::synth::matrix_float {

inline constexpr std::size_t kMaxDestinations = 176; ///< A layer's modulatable params: a row's and the layer's own.

/// @brief One modulatable param of a layer.
struct Destination {
	uint16_t id = 0; ///< Its local id (the row's id, or the layer's own).
	Space space{};
	ModScope scope = ModScope::Part;
	bool pool_gain = false; ///< The parts' gain: a plain cable from a per-note ENV 1 onto it is applied in the pool.
};

/// @brief Why compile refused a layer's cables.
enum class CompileError : uint8_t {
	None,
	UnknownTarget,     ///< A cable's destination is not a destination, or its depth slot names no cable.
	SlotRange,         ///< A slot past kDepthSlots.
	SlotTwice,         ///< Two cables on one slot.
	DepthOnDepth,      ///< A depth cable on a depth cable's slot.
	PartSourceOnLayer, ///< A part source (the note's, or a part LFO) on a layer destination.
	TooMany,           ///< More than kMaxCables cables.
};

/// @brief A layer's compiled cables.
struct Program {
	/// @brief One scope's cables: [0, num_depth) depth cables, then num_param param cables by destination.
	struct Pass {
		std::array<uint8_t, kMaxCables> source{}; ///< Source index.
		std::array<uint8_t, kMaxCables> slot{};   ///< Its own depth slot.
		std::array<uint8_t, kMaxCables> target{}; ///< A depth cable's slot; a param cable's destination index.
		std::array<Polarity, kMaxCables> polarity{};
		std::array<bool, kMaxCables> invert{};
		std::array<bool, kMaxCables> bipolar{};        ///< Its source comes bipolar.
		std::array<bool, kMaxCables> bipolar_shaped{}; ///< Its reading is bipolar, after its polarity.
		std::array<f32, kMaxCables> exponent{};        ///< 4^curve.
		uint8_t num_depth = 0;
		uint8_t num_param = 0;
		std::array<uint8_t, kMaxDestinations> cabled{}; ///< The destinations its param cables reach, each once.
		uint8_t num_cabled = 0;
	};
	std::array<Pass, 2> pass{}; ///< By ModScope.
	std::array<Destination, kMaxDestinations> dests{};
	std::array<bool, kMaxDestinations> cabled{}; ///< A param cable reaches it.
	std::array<f32, kMaxDestinations> span{};    ///< Its space's span.
	uint8_t num_dests = 0;
	uint32_t sources_read = 0; ///< Bit s for each source a cable reads.
	/// The PART pass's cable the pool applies, sample by sample, at a depth of exactly 1: a per-note ENV 1 onto the
	/// pool's gain, unipolar, not inverted, uncurved, the only ENV 1 cable there; −1 for none. Its slot.
	int8_t pooled = -1;
	uint8_t pooled_slot = 0;
	uint8_t gain_envs = 0; ///< Bit k for each envelope a cable the evaluator applies brings onto the pool's gain.
	/// The pool's cable is ENV 1's only reader and no depth cable reaches its slot: while its depth is 1, nothing
	/// reads ENV 1's block copy.
	bool pooled_alone = false;

	/// @brief Whether a cable reads @p s.
	[[nodiscard]] bool reads(Source s) const { return (sources_read & (1U << static_cast<uint32_t>(s))) != 0; }
};

} // namespace deluge::synth::matrix_float
