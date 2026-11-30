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

#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/scale_snapshot.h"

#include <variant>

class Song;

namespace deluge::edits {

/// @brief A scale change: every change of the song's key or scale, from the pads, the keyboard or MIDI.
///
/// Its inverse is a ChangeScale holding what the change replaced (ScaleSnapshot), exactly: undo puts back the key and
/// every row, note and marker the change touched, merged-away rows whole; applying that inverse records what it
/// replaces in turn, so redo is the same walk the other way.
class ChangeScale final : public ReversibleEdit {
public:
	/// @param request The change to make.
	explicit ChangeScale(ScaleChangeRequest request) : what_(std::move(request)) {}
	/// @param snapshot The state to put back (an inverse).
	explicit ChangeScale(ScaleSnapshot snapshot) : what_(std::move(snapshot)) {}

	/// @return A ChangeScale putting back what it replaced; empty when there was no room to record that; or the error,
	///         with nothing changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;

	/// @return Its own bytes and its snapshot's.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

private:
	std::variant<ScaleChangeRequest, ScaleSnapshot> what_;
};

/// @brief Applies @p request to @p song as a gesture does: one ChangeScale, in an undo step of its own unless
///        @p opening lets it join the newest (a run of MIDI transposes).
/// @return Error::NONE, or the error with nothing changed.
Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening);
/// @brief As change_scale(song, request, opening), in an undo step of its own (ActionType::SCALE_CHANGE).
Error change_scale(::Song& song, ScaleChangeRequest request);

} // namespace deluge::edits
