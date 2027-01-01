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

module;

#include "plugin/types/param.h"

/// @file
/// @brief The compiled matrix program: one instrument's cables, compiled for the patching pass into
/// structure-of-arrays tables per scope. Immutable once compiled; it lives at the start of one block, sized to fit,
/// that its owner keeps (the routing's compiled block), and records the block's size.
export module deluge.instruments.classic.audio.matrix:program;

import std.compat;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import :routing;
import :rules;

export namespace deluge::instruments::classic::audio::matrix {

/// @brief One destination: a run of cables combined by its chain; a param destination's result is shaped by its
/// param's curve, a depth destination's by the linear curve on one.
struct Destination {
	uint8_t first_cable{}; ///< into the scope's cable tables
	uint8_t num_cables{};
	ChainKind chain{};
	CableSum sum{};
	/// A param destination's param, by its runtime index: the layout of the final values and the presets. 0xFF for a
	/// depth destination.
	uint8_t param_index{0xFF};
	/// A depth destination's result, counted in routing order: the @ref RangeIndex its cables' modulated cable reads.
	/// 0xFF for a param destination.
	uint8_t depth_index{0xFF};
	uint32_t sources{}; ///< the sources its cables read, one bit each

	/// @brief A param destination's param.
	[[nodiscard, gnu::always_inline]] constexpr plugin::ParamId param() const {
		return params::param_id({.set = params::RuntimeSet::Patched, .index = param_index});
	}
};

/// @brief One scope's tables, pointing into the program's block.
struct ScopeView {
	const uint8_t* read_source{};        ///< per source read: the source it converts
	const Conversion* read_conversion{}; ///< per source read: how it converts the source
	const uint8_t* cable_read{};         ///< per cable: its source read
	const uint8_t* cable_depth{};        ///< per cable: its index into the per-block depths (routing order)
	const RangeIndex* cable_range{};     ///< per cable: the depth result scaling it
	const DepthMode* cable_mode{};       ///< per cable: its depth's shape
	const Destination* destinations{};   ///< depth destinations first, in routing order; then param destinations
	uint8_t num_reads{};
	uint8_t num_cables{};
	uint8_t num_depth_destinations{};
	uint8_t num_destinations{};
	uint32_t sources_patched{}; ///< the sources any of its cables read
	uint64_t cabled{};          ///< bit (index − the scope's first runtime index) for each param with cables
};

/// @brief One instrument's compiled cables.
struct Program {
	std::array<ScopeView, 2> scopes{}; ///< by `std::to_underlying(Scope)`
	std::size_t bytes{};               ///< the block it lives in, header included

	[[nodiscard, gnu::always_inline]] constexpr const ScopeView& scope(Scope s) const {
		return scopes[std::to_underlying(s)];
	}
};

/// @brief The bytes @ref compile_program needs for @p routing.
[[nodiscard]] std::size_t program_size(const RoutingBuild& routing);

/// @brief Compiles @p routing (keeping @ref compile_routing's cable order) into a program at the start of @p storage,
/// which holds @ref program_size bytes, aligned for Program.
/// @return The program, which lives as long as @p storage.
[[nodiscard]] const Program* compile_program(const RoutingBuild& routing, std::span<std::byte> storage);

} // namespace deluge::instruments::classic::audio::matrix
