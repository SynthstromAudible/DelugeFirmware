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
#include <source_location>

namespace deluge::model {

namespace detail {
/// How many changes to the lists the topology mirrors were noted. Inline, so the structural-edit hooks mark it without
/// linking the topology code.
inline std::atomic<uint32_t> topology_generation{0};
} // namespace detail

#ifdef DELUGE_HOST
namespace detail {
/// Where the newest change was noted, so the shadow check can name the site a snapshot fell behind.
inline std::atomic<const char*> last_change_file{nullptr};
inline std::atomic<uint32_t> last_change_line{0};
} // namespace detail
#endif

/// @brief [task] [audio] Notes that a list the topology mirrors has changed. Safe from either tier.
/// @param where The noting site (host builds keep it for the shadow check).
inline void note_topology_change(std::source_location where = std::source_location::current()) noexcept {
	detail::topology_generation.fetch_add(1, std::memory_order_acq_rel);
#ifdef DELUGE_HOST
	detail::last_change_file.store(where.file_name(), std::memory_order_relaxed);
	detail::last_change_line.store(where.line(), std::memory_order_relaxed);
#else
	(void)where;
#endif
}

/// @brief [task] [audio] The generation of noted changes so far.
[[nodiscard]] inline uint32_t topology_generation() noexcept {
	return detail::topology_generation.load(std::memory_order_acquire);
}

namespace detail {
/// How many owner moves were noted: see note_owner_move.
inline std::atomic<uint32_t> owner_generation{0};
} // namespace detail

/// @brief [task] [audio] Notes a change to what an owner key resolves to that changes no list: a note row's pitch (a
///        melodic row is keyed by it), an output's active clip (a MIDI or CV track's own params are its active clip's).
///        Safe from either tier; players::AddressIndex lets go of what it holds at the next lookup.
inline void note_owner_move() noexcept {
	detail::owner_generation.fetch_add(1, std::memory_order_acq_rel);
}

/// @brief [task] [audio] The generation of noted owner moves so far.
[[nodiscard]] inline uint32_t owner_generation() noexcept {
	return detail::owner_generation.load(std::memory_order_acquire);
}

} // namespace deluge::model
