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

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/arrangement.h"
#include "project/topology/ids.h"

import std.compat;

class Song;

/// The song's session macro table, written through its record (project::Song::session_macros): every write is noted, so
/// the step open holds it, and an undo puts back each slot its step changed.
namespace deluge::edits {

/// @brief Sets one session macro slot: its kind and the clip, output and section it targets.
class SetSessionMacro final : public ReversibleEdit {
public:
	/// @param slot  The slot, below project::kSessionMacroSlots.
	/// @param macro What it does from now on.
	SetSessionMacro(std::size_t slot, project::SessionMacro macro) : slot_{slot}, macro_{std::move(macro)} {}

	/// @return No inverse (its undo is the table's pairs); Error::BUG, with nothing written, for a slot past the table.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::size_t slot_;
	project::SessionMacro macro_;
};

/// @return [interaction] The session macro slots that launch @p clip in @p song, a bit each.
[[nodiscard]] uint8_t launch_macros_of(const ::Song& song, project::ClipId clip);

/// @brief [interaction] Points the slots in @p slots (a bit each) at launching @p clip, noted into the step open.
void point_launch_macros(::Song& song, project::ClipId clip, uint8_t slots);

/// @brief [interaction] Clears the slots that launch @p clip, noted into the step open: the clip leaves the session.
void clear_launch_macros(::Song& song, project::ClipId clip);

/// @brief [interaction] Clears the slots that cycle @p output, noted into the step open: its track leaves the song.
void clear_output_cycles(::Song& song, uint32_t output);

} // namespace deluge::edits
