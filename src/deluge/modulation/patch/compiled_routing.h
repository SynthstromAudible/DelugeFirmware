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

import std.compat;
import deluge.instruments.classic.audio.matrix;

namespace deluge::modulation {

/// @brief One compile of a sound's cables, immutable once built: the matrix program, the destinations of each
///        scope, the routed cables, the sources patched and the usable count. One block in fast memory.
///
/// Shared by the cable set that compiled it, the sets copied from it and the snapshots published from them. Holders
/// come and go on both tiers: the render copies a set when it makes an arrangement take's clip (and destroys the copy
/// when the take cannot be kept), while the interaction tier holds for a publish and lets go when a snapshot is
/// reclaimed, without holding the render off. So the count is atomic. The render reads the routing only through a set,
/// which replaces it with the render held off; the last holder to let go frees it.
class CompiledRouting {
public:
	/// @brief [interaction] A routing compiled from @p build, for @p numCables cables, held once by the caller.
	/// @return It, or nullptr when out of memory.
	static const CompiledRouting* make(const instruments::classic::audio::matrix::RoutingBuild& build,
	                                   uint8_t numCables);

	/// @brief The matrix program compiled with the routing.
	[[nodiscard]] const instruments::classic::audio::matrix::Program* program() const { return program_; }
	/// @brief The destinations of @p scope, sorted by target word and ended by one with no sources.
	/// @return Them, or nullptr when that scope has none.
	[[nodiscard]] const instruments::classic::audio::matrix::RoutedDestination*
	destinations(instruments::classic::audio::matrix::Scope scope) const {
		return destinations_[std::to_underlying(scope)];
	}
	/// @brief One per cable, as the compile routed it.
	/// @return Them, or nullptr when there are no cables.
	[[nodiscard]] const instruments::classic::audio::matrix::RoutedCable* cables() const { return cables_; }
	/// @brief The sources any cable of @p scope reads, one bit per source.
	[[nodiscard]] uint32_t sources_patched(instruments::classic::audio::matrix::Scope scope) const {
		return sources_patched_[std::to_underlying(scope)];
	}
	/// @brief How many cables the compile found usable: they come first in the set's order.
	[[nodiscard]] uint8_t num_usable() const { return num_usable_; }
	/// @brief Whether @p build, for @p numCables cables, routes exactly as this does: the same destinations, routed
	///        cables, sources and usable count, which the program is compiled from.
	[[nodiscard]] bool routes_as(const instruments::classic::audio::matrix::RoutingBuild& build,
	                             uint8_t numCables) const;
	/// @brief The routing as the matrix compiler reads it.
	[[nodiscard]] instruments::classic::audio::matrix::PatchRouting routing() const {
		return {{destinations_[0], destinations_[1]}, {sources_patched_[0], sources_patched_[1]}, cables_};
	}

	/// @brief [render] or [interaction] One more holder.
	void hold() const;
	/// @brief [render] or [interaction] One holder fewer; the last frees it.
	void let_go() const;
	/// @brief How many hold it now, for the specs that pin its lifetime.
	[[nodiscard]] uint32_t holders() const { return holders_.load(std::memory_order_relaxed); }

	CompiledRouting(const CompiledRouting&) = delete;
	CompiledRouting& operator=(const CompiledRouting&) = delete;

private:
	CompiledRouting() = default;
	~CompiledRouting() = default;

	mutable std::atomic<uint32_t> holders_{1};
	const instruments::classic::audio::matrix::Program* program_{};
	std::array<const instruments::classic::audio::matrix::RoutedDestination*, 2> destinations_{};
	const instruments::classic::audio::matrix::RoutedCable* cables_{};
	std::array<uint32_t, 2> sources_patched_{};
	uint8_t num_usable_{};
	uint8_t num_cables_{};
};

} // namespace deluge::modulation
