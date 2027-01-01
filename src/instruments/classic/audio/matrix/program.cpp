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

module deluge.instruments.classic.audio.matrix;

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::instruments::classic::audio::matrix {

namespace {

[[nodiscard]] constexpr std::size_t align_up(std::size_t n, std::size_t alignment) {
	return (n + alignment - 1) & ~(alignment - 1);
}

[[nodiscard]] std::size_t num_routed_cables(const RoutingBuild& routing, size_t g) {
	std::size_t n = 0;
	for (size_t d = 0; d < routing.num_destinations[g]; ++d) {
		n += routing.destinations[g][d].end_cable - routing.destinations[g][d].first_cable;
	}
	return n;
}

[[nodiscard]] std::size_t scope_size(std::size_t num_destinations, std::size_t num_cables) {
	return align_up(num_destinations * sizeof(Destination), alignof(Destination)) // destinations
	       + (2 * num_cables)                                                     // reads (at most one per cable)
	       + (4 * num_cables);                                                    // the four cable tables
}

/// The program's block, handed out piece by piece from its start.
class Carver {
public:
	explicit Carver(std::byte* at) : at_{at} {}
	/// @brief The next @p count objects' room, aligned for T.
	template <class T>
	[[nodiscard]] T* take(std::size_t count) {
		const auto address = reinterpret_cast<std::uintptr_t>(at_);
		at_ += align_up(address, alignof(T)) - address;
		T* out = reinterpret_cast<T*>(at_);
		at_ += count * sizeof(T);
		return out;
	}

private:
	std::byte* at_;
};

/// One scope's tables in the program's block, being filled; the reads are deduplicated as the cables ask for them.
struct ScopeTables {
	Destination* destinations{};
	uint8_t* read_source{};
	Conversion* read_conversion{};
	uint8_t* cable_read{};
	uint8_t* cable_depth{};
	RangeIndex* cable_range{};
	DepthMode* cable_mode{};
	uint8_t num_reads = 0;

	/// @brief The read of @p source converted by @p conversion: an earlier one, or a new one.
	uint8_t read_for(patch::PatchSource source, Conversion conversion) {
		for (uint8_t s = 0; s < num_reads; ++s) {
			if (read_source[s] == std::to_underlying(source) && read_conversion[s] == conversion) {
				return s;
			}
		}
		read_source[num_reads] = std::to_underlying(source);
		read_conversion[num_reads] = conversion;
		return num_reads++;
	}

	/// @brief Fills the cable tables for @p routed's cables from index @p cable on.
	/// @return The next free index.
	uint8_t add_cables(const RoutingBuild& routing, const RoutedDestination& routed, const Destination& dest,
	                   uint8_t cable) {
		const bool depth = dest.chain == ChainKind::Depth;
		for (int32_t c = routed.first_cable; c < routed.end_cable; ++c, ++cable) {
			const RoutedCable& routed_cable = routing.cables[c];
			cable_read[cable] =
			    read_for(routed_cable.source, conversion_of(routed_cable.source, routed_cable.polarity,
				                                            depth ? CableRole::Depth : CableRole::Param));
			cable_depth[cable] = static_cast<uint8_t>(c);
			// A cable onto a depth takes no range
			cable_range[cable] = depth ? RangeIndex{} : routed_cable.range;
			cable_mode[cable] =
			    dest.chain == ChainKind::Add ? depth_mode_at(routed_cable.source, dest.param_index) : DepthMode::Plain;
		}
		return cable;
	}
};

/// One scope's tables, carved from the program's block and filled from @p routing.
ScopeView compile_scope(const RoutingBuild& routing, Scope scope, Carver& carve) {
	const auto g = std::to_underlying(scope);
	const uint8_t num_destinations = routing.num_destinations[g];
	const std::size_t num_cables = num_routed_cables(routing, g);

	ScopeTables tables{
	    .destinations = carve.take<Destination>(num_destinations),
	    .read_source = carve.take<uint8_t>(num_cables),
	    .read_conversion = carve.take<Conversion>(num_cables),
	    .cable_read = carve.take<uint8_t>(num_cables),
	    .cable_depth = carve.take<uint8_t>(num_cables),
	    .cable_range = carve.take<RangeIndex>(num_cables),
	    .cable_mode = carve.take<DepthMode>(num_cables),
	};

	const uint8_t first_index = scope == Scope::Voice ? 0 : static_cast<uint8_t>(kParams<Scope::Voice>);
	ScopeView out{.sources_patched = routing.sources_patched[g]};

	uint8_t cable = 0;
	uint8_t num_depth = 0;
	for (uint8_t d = 0; d < num_destinations; ++d) {
		const RoutedDestination& routed = routing.destinations[g][d];
		const uint8_t index = routed.target.param_index();
		Destination& dest = tables.destinations[d];
		dest = {.first_cable = cable, .num_cables = static_cast<uint8_t>(routed.end_cable - routed.first_cable)};
		dest.sources = routed.sources;
		if (routed.target.is_param()) {
			const ParamRules& rules = rules_at(index);
			dest.chain = rules.chain;
			dest.sum = rules.sum;
			dest.param_index = index;
			const auto bit = static_cast<uint32_t>(index - first_index);
			out.cabled |= bit < 64 ? uint64_t{1} << bit : 0;
		}
		else {
			dest.chain = ChainKind::Depth;
			dest.depth_index = num_depth++;
		}
		cable = tables.add_cables(routing, routed, dest, cable);
	}
	out.read_source = tables.read_source;
	out.read_conversion = tables.read_conversion;
	out.cable_read = tables.cable_read;
	out.cable_depth = tables.cable_depth;
	out.cable_range = tables.cable_range;
	out.cable_mode = tables.cable_mode;
	out.destinations = tables.destinations;
	out.num_reads = tables.num_reads;
	out.num_cables = cable;
	out.num_depth_destinations = num_depth;
	out.num_destinations = num_destinations;
	return out;
}

} // namespace

std::size_t program_size(const RoutingBuild& routing) {
	std::size_t n = sizeof(Program);
	for (size_t g = 0; g < 2; ++g) {
		// Each scope's destination table follows byte tables, so may need its alignment rounded up
		n += scope_size(routing.num_destinations[g], num_routed_cables(routing, g)) + (alignof(Destination) - 1);
	}
	return n;
}

const Program* compile_program(const RoutingBuild& routing, std::span<std::byte> storage) {
	Program* program = std::construct_at(reinterpret_cast<Program*>(storage.data()));
	Carver carve{storage.data() + sizeof(Program)};
	program->scopes[std::to_underlying(Scope::Voice)] = compile_scope(routing, Scope::Voice, carve);
	program->scopes[std::to_underlying(Scope::Sound)] = compile_scope(routing, Scope::Sound, carve);
	program->bytes = storage.size();
	return program;
}

} // namespace deluge::instruments::classic::audio::matrix
