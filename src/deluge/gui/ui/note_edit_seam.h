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
/// @brief The legacy clip views' way into the shell's one note-edit session (`shared_note_edit_session()`).
///
/// The instrument clip view, the automation view and their editor layouts hold edit pads through these functions.
/// The header names no `ui/scenes/` type, so the legacy views include it as they include any legacy header: `Press`
/// and `Axis` mirror the session's `EditPress` and `TurnAxis`, and `note_edit_seam.cpp` holds them equal with
/// `static_assert`s. Times are milliseconds on the shell's clock (`now_ms()`).

#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_probability.h"

#include <cstdint>
#include <optional>

namespace deluge::gui::ui::note_edit {

/// @brief How many edit pads can be held at once: the slots a press is kept in.
inline constexpr uint8_t kSlots = 8;

/// @brief One held edit pad and what it will do.
struct Press {
	uint8_t x = 0;                             ///< the pad's column
	uint8_t y = 0;                             ///< the pad's row
	project::NoteRowAddress row{};             ///< the row the press is on
	std::optional<int16_t> accidental_pitch{}; ///< the press is on this pitch's row, hidden behind `y`
	bool blurred = false;                      ///< a square zoomed out past one note, rather than one note
	uint32_t pos = 0;                          ///< ticks: the note's start, or the square's
	uint32_t length = 0;                       ///< ticks: the note's length, or the square's
	uint8_t velocity = 0;
	uint8_t probability = 0;
	project::Iterance iterance{};
	project::FillMode fill = project::FillMode::OFF;
	bool delete_on_release = false; ///< a release with nothing else done deletes the note (or its tail)
	bool delete_on_scroll = false;  ///< a scroll while held deletes the note
	uint32_t pressed_ms = 0;        ///< the shell's clock at the press
	bool operator==(const Press&) const = default;
};

/// @brief An encoder whose turns a hold can block.
enum class Axis : uint8_t { HORIZONTAL, VERTICAL };

/// @brief Hold @p press. The first press of a hold stamps the hold's start and unblocks both axes; any press unblocks
///        the vertical axis. A press refused because every slot is held is still the latest press.
/// @return Its slot; none when every slot is held.
[[nodiscard]] std::optional<uint8_t> press(const Press& press);
/// @brief Let go of the press in @p slot. @return What it held; none for an empty slot.
std::optional<Press> release(uint8_t slot);
/// @brief Let go of every press.
void end_all();
/// @brief The press in @p slot; none for an empty slot.
[[nodiscard]] std::optional<Press> at(uint8_t slot);
/// @brief Replace the press in @p slot with @p press; nothing for an empty slot.
void update(uint8_t slot, const Press& press);
/// @brief How many presses are held.
[[nodiscard]] uint8_t count();
/// @brief How many presses are held on pad row @p y.
[[nodiscard]] uint8_t count_on_row(uint8_t y);
/// @brief The held press furthest left (lowest x, then lowest slot).
[[nodiscard]] std::optional<uint8_t> leftmost();
/// @brief Whether a press is held and the last one has been down long enough to count as held rather than a tap.
[[nodiscard]] bool held_long_enough();
/// @brief The hold's first press; none once its last press has gone.
[[nodiscard]] std::optional<uint32_t> first_press_ms();
/// @brief The latest press, kept after the hold ends.
[[nodiscard]] std::optional<uint32_t> last_press_ms();
/// @brief A turn or edit changed the held notes: no held press deletes on release.
void mark_turned();

/// @brief Block @p axis's turns until a press (or an audition) unblocks them.
void block_turns(Axis axis);
void unblock_turns(Axis axis);
[[nodiscard]] bool turns_blocked(Axis axis);
/// @brief The horizontal encoder's button was let go now.
void horizontal_released();
/// @brief Whether the horizontal encoder's button has been up for @p ms; true when it has not been let go yet.
[[nodiscard]] bool horizontal_quiet_for(uint32_t ms);

/// @brief The shell's clock, in milliseconds (`shellRuntime().nowMs()`).
[[nodiscard]] uint32_t now_ms();

} // namespace deluge::gui::ui::note_edit
