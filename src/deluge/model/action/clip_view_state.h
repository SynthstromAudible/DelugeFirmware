/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"

#include <array>
#include <cstdint>
#include <optional>

class Clip;
class InstrumentClip;

/// @brief A clip's view state as an undo step keeps it: what undo brings back so the edit shows where it was made.
struct ClipViewState {
	std::array<int32_t, 2> y_scroll{};     ///< The clip view's vertical scroll, BEFORE and AFTER the step.
	bool affect_entire = false;            ///< Whether the gold knobs act on the whole clip.
	bool wrap_editing = false;             ///< Whether edits wrap across screens.
	uint32_t wrap_edit_level = 0;          ///< The wrap's width, in ticks.
	std::optional<uint32_t> selected_drum; ///< A kit's selected row, by its drum's id; none for no row.

	/// @return @p clip's state now: an instrument clip's, none for another kind.
	[[nodiscard]] static std::optional<ClipViewState> of(::Clip& clip);
	/// @brief Puts the state back on @p clip, its scroll as it was at @p time.
	/// @return Whether a kit's selected row changed while the gold knobs act on that row, not the whole clip: the
	///         knobs' focus then follows it.
	[[nodiscard]] bool restore(::InstrumentClip& clip, TimeType time) const;
};
