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

#include <cstdint>
#include <span>
#include <variant>

namespace deluge::storage::load {

/// One entry of a folder's listing, reduced to the two facts a preset turn decides on.
struct NavigationItem {
	bool isOld{};  ///< the instrument being navigated away from
	bool inSong{}; ///< a song instrument live in the song
};

/// Land on the entry at @ref index.
struct Land {
	int32_t index{};
	/// Main's `wrapped` at the landing: the wraps made since its last read of the folder, which a pile moved from the
	/// landing goes on from. Main counts each read's wraps afresh.
	int32_t wraps{};
};
/// Nothing to navigate to: NO_ERROR_BUT_GET_OUT.
struct GetOut {};
using NavigationDecision = std::variant<Land, GetOut>;

/// @brief One preset on, as main's `doPresetNavigation` moves: the entry after @p start (@p offset positive) or before
///        it, stepping on by @p offset past presets in the song while @p skipInSong and fewer than two wraps are made.
///
/// Main first reads the entries past the name moved on from. When that read holds nothing, or only the instrument
/// moved on from, it reads the whole folder again. Off that read's far end it wraps within it when nothing of the
/// folder lies on the name's other side; else it reads the whole folder again from its far end. Each read counts its
/// wraps from none, so the skipping that stops at the second wrap starts over with each.
/// @param items The folder's listing, what may be landed on.
/// @param start Where the name moved on from sorts among @p items.
/// @param startListed Whether that name is among @p items at @p start: the step starts after it, not on it.
/// @param otherSide Whether main's read found anything on the name's other side, the name itself included: the
///        folder before it (or with it) going forward, after it (or with it) going back, before availability drops any.
[[nodiscard]] NavigationDecision decideNavigation(std::span<const NavigationItem> items, int32_t start,
                                                  bool startListed, int32_t offset, bool skipInSong, bool otherSide);

/// @brief A pile's move, as main's `moveAgain`: the detents that piled up while a preset loaded, moved by all at once
///        from where it landed, past the folder's ends to the far end, on by the whole pile again past presets in
///        the song while @p skipInSong and fewer than two wraps are made.
/// @param landed The landing's index. @param offset The pile, signed.
/// @param wrapped The wraps the landing made, which the pile's count goes on from.
[[nodiscard]] NavigationDecision movePile(std::span<const NavigationItem> items, int32_t landed, int32_t offset,
                                          bool skipInSong, int32_t wrapped);

} // namespace deluge::storage::load
