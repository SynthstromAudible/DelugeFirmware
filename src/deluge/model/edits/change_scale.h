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
#include "model/edits/scale_change_request.h"

import std.compat;

class Song;

namespace deluge::edits {

/// @brief A scale change: every change of the song's key or scale, from the pads, the keyboard or MIDI.
///
/// Its undo is the step's pairs alone: the song's key (ScaleRecord), the clips' scale modes, the rows it touched
/// (their pitches, notes and presence) and the lanes of each row it may merge away, noted before the merge, so the
/// row's pair and its lanes' pairs make it again with its expression set. Each melodic clip's scroll before the change
/// is the step's view (StepViews::clip_y_scroll_before).
class ChangeScale final : public Edit {
public:
	explicit ChangeScale(ScaleChangeRequest request) : request_(std::move(request)) {}

	/// @return Error::NONE; or the error, with nothing changed (a scale the notes in use cannot be mapped onto, a
	///         nudge out of range).
	[[nodiscard]] Error apply(Context& ctx) override;

private:
	ScaleChangeRequest request_;
};

/// @brief Applies @p request to @p song as a gesture does: one ChangeScale, in an undo step of its own unless
///        @p opening lets it join the newest (a run of MIDI transposes, whose step keeps each record's first before).
///        With no step to open, the newest step takes it.
/// @return Error::NONE, or the error with nothing changed.
Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening);
/// @brief As change_scale(song, request, opening), in an undo step of its own (ActionType::SCALE_CHANGE).
Error change_scale(::Song& song, ScaleChangeRequest request);

} // namespace deluge::edits
