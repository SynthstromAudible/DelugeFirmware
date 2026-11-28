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

#include <atomic>
#include <cstdint>

namespace deluge::model {

namespace detail {
/// How many changes to the lists the topology mirrors were noted. Inline, so the structural-edit hooks mark it without
/// linking the topology code.
inline std::atomic<uint32_t> topology_generation{0};
} // namespace detail

/// @brief [task] [audio] Notes that a list the topology mirrors has changed. Safe from either tier.
inline void note_topology_change() noexcept {
	detail::topology_generation.fetch_add(1, std::memory_order_acq_rel);
}

/// @brief [task] [audio] The generation of noted changes so far.
[[nodiscard]] inline uint32_t topology_generation() noexcept {
	return detail::topology_generation.load(std::memory_order_acquire);
}

} // namespace deluge::model
