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

/// @file
/// @brief A clip's cables compiled into a routing, as the runtime routes them: the routed cables first, each
/// destination's cables in one run, the destinations of each scope sorted by their target word, and each depth
/// destination linked to the cable whose depth it scales.
export module deluge.instruments.classic.audio.matrix:routing;

import std.compat;
import deluge.instruments.classic.patch;
import :rules;

export namespace deluge::instruments::classic::audio::matrix {

/// @brief Which depth result scales a cable's depth: one of its scope's depth destinations, counted in routing order,
/// or none (the cable then scales by one). One byte.
class RangeIndex {
public:
	constexpr RangeIndex() = default;
	/// @brief The depth result at @p index, below 0xFF.
	[[nodiscard]] static constexpr RangeIndex of(uint8_t index) {
		RangeIndex r;
		r.index_ = index;
		return r;
	}
	[[nodiscard]] constexpr bool has_value() const { return index_ != kNone; }
	/// @brief The depth result's index; only when @ref has_value.
	[[nodiscard]] constexpr uint8_t index() const { return index_; }
	[[nodiscard]] constexpr bool operator==(const RangeIndex&) const = default;

private:
	static constexpr uint8_t kNone = 0xFF;
	uint8_t index_{kNone};
};

/// @brief One destination of a clip's routing: a param, or a cable's depth, and the run of cables [first_cable,
/// end_cable) that go to it. `sources` holds a bit per source whose change makes it recompute.
struct RoutedDestination {
	patch::CableTarget target{};
	uint32_t sources{};
	uint8_t first_cable{};
	uint8_t end_cable{};
};

/// @brief One routed cable as the program compile reads it: its source, its polarity and the depth result scaling its
/// depth.
struct RoutedCable {
	patch::PatchSource source{patch::PatchSource::None};
	patch::CablePolarity polarity{patch::CablePolarity::Bipolar};
	RangeIndex range;
};

/// @brief One compile of a clip's cables: the order the cables take, and the routing in that order. The per-scope
/// arrays are indexed by `std::to_underlying(Scope)`.
struct RoutingBuild {
	/// Position c takes the cable previously at order[c].
	std::array<uint8_t, patch::kMaxCables> order{};
	uint8_t num_cables{};
	/// The cables [0, num_usable) are routed; the rest are kept but not patched.
	uint8_t num_usable{};
	/// Per scope, sorted by their target word, then a destination with no target and no sources.
	std::array<std::array<RoutedDestination, patch::kMaxCables + 1>, 2> destinations{};
	std::array<uint8_t, 2> num_destinations{};
	std::array<uint32_t, 2> sources_patched{};
	/// In the new order.
	std::array<RoutedCable, patch::kMaxCables> cables{};
};

/// @brief One clip's compiled routing as the program compile reads it: storage the instrument fits and keeps, viewed.
struct PatchRouting {
	/// Per scope, sorted by target word and ended by a destination with no sources; null when there are none.
	std::array<const RoutedDestination*, 2> destinations{};
	std::array<uint32_t, 2> sources_patched{};
	/// One per routed cable, in the routing's order.
	const RoutedCable* cables{};
};

/// @brief Compiles @p cables as the runtime routes them.
/// @details Routed cables first: an unusable cable, and a cable onto the depth of a cable onto a depth (which cannot
/// sound: no range scales a cable onto a depth), swaps with the last routed cable after it. A depth cable whose
/// modulated cable is not routed is not routed either. Each destination's cables are grouped in a run, the
/// destinations of each scope sorted by their target word, and each depth destination linked to the cable whose depth
/// it scales; that cable's param is routed in the same scope, so every link resolves.
/// @param cables The clip's cables in their current order.
/// @param usable Bit c: whether cable c may be patched.
/// @return The build.
[[nodiscard]] RoutingBuild compile_routing(std::span<const patch::CableRecord> cables,
                                           std::bitset<patch::kMaxCables> usable);

/// @brief Each cable's usability by @p usable, which is asked about the source nearest the param (the cable's own
/// source for a cable to a param) and the target, as the instrument judges a cable. No target is never usable.
template <class Usable>
[[nodiscard, gnu::always_inline]] constexpr std::bitset<patch::kMaxCables>
usability_of(std::span<const patch::CableRecord> cables, const Usable& usable) {
	std::bitset<patch::kMaxCables> bits;
	for (size_t c = 0; c < cables.size(); ++c) {
		const patch::CableRecord& cable = cables[c];
		if (cable.target.is_null()) {
			continue;
		}
		const patch::PatchSource top = cable.target.top_source();
		bits[c] = usable(top == patch::PatchSource::NotAvailable ? cable.source : top, cable.target);
	}
	return bits;
}

} // namespace deluge::instruments::classic::audio::matrix
