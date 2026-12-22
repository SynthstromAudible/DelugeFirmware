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

/// @file
/// @brief The recorder's take visit: what a take changes (the row's REC name, a drum creator's new row and drum, the
///        attach) is one undo step once a kept take closes, after the steps made while it ran, and nothing when the
///        take is not kept.

import std.compat;

namespace deluge::edits {
class VersionVisit;
enum class VisitCancel : uint8_t;
} // namespace deluge::edits

namespace deluge::gui::ui {

/// @brief How a take visit closes.
enum class TakeVisitEnd : uint8_t {
	Kept,    ///< The take attached: what the visit wrote is one undo step, the history's newest.
	NotKept, ///< Aborted, a card error, unattachable, or left while recording: what the visit wrote is put back.
};

/// @brief [interaction] Opens the take visit on the current song, unless one is open already.
/// @return Whether this call opened it.
bool open_take_visit();
/// @return The open take visit, or null.
[[nodiscard]] deluge::edits::VersionVisit* take_visit();
/// @brief [interaction] Closes the open take visit as @p end says; nothing when none is open.
/// @return How a take not kept was put back; none for a take kept, or no visit open.
std::optional<deluge::edits::VisitCancel> close_take_visit(TakeVisitEnd end);
/// @return Whether a take visit is open: undo and redo are refused, so the take's sound, source and range stay put.
[[nodiscard]] bool take_running();

} // namespace deluge::gui::ui
