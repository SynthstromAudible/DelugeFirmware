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

class InstrumentClip;
class Song;

namespace deluge::edits {

/// @brief A scale change: every change of the song's key or scale, from the pads, the keyboard, the song transpose or
///        MIDI.
///
/// Its undo is the step's pairs alone: the song's key (ScaleRecord), the clips' scale modes, the rows it touched
/// (their pitches, notes and presence) and the automated lanes of the touched clips' rows, noted before the change: a
/// row a merge takes away is gone before the transaction could note its lanes (a melodic row's lanes are addressed by
/// its pitch, which the merge gives its survivor), and its lanes' pairs make its expression set again. Each melodic
/// clip's scroll before the change is the step's view (StepViews::clip_y_scroll_before), which every revert puts back.
class ChangeScale final : public Edit {
public:
	/// @param clips The melodic clips @p request can touch (touched_clips()).
	ChangeScale(ScaleChangeRequest request, std::vector<InstrumentClip*> clips)
	    : request_(std::move(request)), clips_(std::move(clips)) {}

	/// @return Error::NONE; or the error, with nothing changed (a scale the notes in use cannot be mapped onto, a
	///         nudge out of range). With no room to note what the change replaces, it still applies and the history
	///         breaks (ActionLogger::note_record_failed()); with no room half way, Error::INSUFFICIENT_RAM, the
	///         history broken too.
	[[nodiscard]] Error apply(Context& ctx) override;

private:
	ScaleChangeRequest request_;
	std::vector<InstrumentClip*> clips_;
};

/// @return The melodic clips @p request can touch: each in scale mode, and the one it names (entering scale mode, or
///         nudged).
[[nodiscard]] std::vector<InstrumentClip*> touched_clips(::Song& song, const ScaleChangeRequest& request);

/// @brief Applies @p request to @p song as a gesture does: one ChangeScale, in an undo step of its own unless
///        @p opening lets it join the newest (a run of MIDI transposes, whose step keeps each record's first before).
///        While the arrangement records no step opens, and the change is held by none (apply_unheld: the history
///        stays); with no step to open otherwise (a preview's), the newest step takes it.
/// @return Error::NONE, or the error with nothing changed.
Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening);
/// @brief As change_scale(song, request, opening), in an undo step of its own (ActionType::SCALE_CHANGE).
Error change_scale(::Song& song, ScaleChangeRequest request);

} // namespace deluge::edits
