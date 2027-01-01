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
/// @brief What an arp plays by in one block: its params' words, as its owner's param set resolved them.
export module deluge.note_devices.arp.params:values;

import std.compat;
import :table;

export namespace deluge::note_devices::arp::params {

/// @brief An arp's param words for one block.
struct Values {
	std::array<int32_t, kParamCount> words{};

	/// @brief The word at @p id.
	[[nodiscard]] constexpr int32_t operator[](plugin::ParamId id) const { return words[id.value]; }

	/// @brief The word at @p id as the engine's unsigned number: word + 2^31.
	[[nodiscard]] constexpr uint32_t unsigned_word(plugin::ParamId id) const {
		return static_cast<uint32_t>(words[id.value]) ^ 0x80000000U;
	}

	/// @brief Set the word at @p id.
	constexpr void set(plugin::ParamId id, int32_t word) { words[id.value] = word; }

	/// @brief The values an arp held by @p owner starts with.
	[[nodiscard]] static constexpr Values defaults(Owner owner) {
		Values v;
		for (std::size_t i = 0; i < kParamCount; ++i) {
			v.words[i] = default_value(owner, id_at(i));
		}
		return v;
	}

	/// @brief Whether @p other holds the same words. Always inlined: the render compares an arp's settings when it
	/// takes
	///        a table's plays (Drum::playFrom()), and this namespace's code is placed in SDRAM (scripts/layers.toml).
	[[gnu::always_inline]] constexpr bool operator==(const Values& other) const { return words == other.words; }
};

} // namespace deluge::note_devices::arp::params
