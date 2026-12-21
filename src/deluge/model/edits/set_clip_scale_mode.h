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
/// @brief An instrument clip's scale mode set as an Edit: leaving it writes the clip's mode record (project::ClipModes)
/// and keeps the root on its row, one undo step.

#include "base/error.h"
#include "model/edits/edit.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;
class Song;

namespace deluge::edits {

/// @brief An instrument clip's rows set to step through the song's scale, or every semitone. Leaving scale mode makes
/// model::exit_scale_mode's writes (the mode record, the scroll that keeps the root on its row); entering only sets the
/// record, for the scale's own entry (ChangeScale) moves the key.
class SetClipScaleMode final : public Edit {
public:
	SetClipScaleMode(project::ClipId clip, bool on) noexcept : clip_{clip}, on_{on} {}

	/// @return Error::BUG where the song has no instrument clip of that id.
	Error apply(Context& ctx) override;

	/// @return The rows the clip's scroll moved by as it left scale mode (model::exit_scale_mode's answer); 0
	/// otherwise.
	[[nodiscard]] int32_t adjust() const noexcept { return adjust_; }

private:
	project::ClipId clip_;
	bool on_;
	int32_t adjust_{0};
};

/// @brief @p clip leaves scale mode as one undo step of its own (ActionType::SCALE_CHANGE, as a scale change opens).
/// @return The rows its scroll moved by, as model::exit_scale_mode answers.
int32_t leave_scale_mode(::Song& song, InstrumentClip& clip);

} // namespace deluge::edits
