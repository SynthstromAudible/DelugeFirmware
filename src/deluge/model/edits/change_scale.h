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
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/scale_snapshot.h"

import std.compat;

class Song;

namespace deluge::edits {

/// @brief A scale change: every change of the song's key or scale, from the pads, the keyboard or MIDI.
///
/// The step's pairs hold the rows it touched (their pitches, notes and presence) and the clips' scale modes; its
/// inverse is a ChangeScale holding the rest of what it replaced (ScaleSnapshot): the key, the clips' scrolls and
/// colours, and the expression sets of rows it merged away. Applying that inverse records what it replaces in turn, so
/// redo is the same walk the other way.
class ChangeScale final : public ReversibleEdit {
public:
	/// @param request The change to make. A MIDI transpose (scale::Transpose) joins a run: see merge_key().
	explicit ChangeScale(ScaleChangeRequest request)
	    : what_(std::move(request)), joins_run_(std::holds_alternative<scale::Transpose>(std::get<0>(what_))) {}
	/// @param snapshot  The state to put back (an inverse).
	/// @param joins_run Whether it undoes a run of MIDI transposes, taking in each later one's inverse.
	ChangeScale(ScaleSnapshot snapshot, bool joins_run) : what_(std::move(snapshot)), joins_run_(joins_run) {}

	/// @return A ChangeScale putting back what it replaced; empty when there was no room to record that; or the error,
	///         with nothing changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;

	/// @return True: its rows are held by the step's pairs.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Whether its snapshot puts sets back into rows the pairs make (ScaleSnapshot::follows_pairs).
	[[nodiscard]] bool follows_versions() const noexcept override;
	/// @return Whether its snapshot takes sets out of rows the pairs drop (ScaleSnapshot::leads_pairs).
	[[nodiscard]] bool leads_step() const noexcept override;
	/// @return Its own bytes and its snapshot's.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

	/// @brief An undo's inverse puts the scale mode back first: the clip views lay their rows out by it, and the
	///        undo's transition into the step's view draws before the records revert (ScaleSnapshot::put_back_mode).
	void revert_early(::Song& song) const override;

	/// @return MergeKey::MIDI_TRANSPOSE for a MIDI transpose and the inverse of a run of them: a run is one step, whose
	///         one inverse takes in each later transpose's (absorb()), so the step stays the size of what the run
	///         touched.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override {
		return joins_run_ ? std::optional{MergeKey::MIDI_TRANSPOSE} : std::nullopt;
	}

	/// @brief Takes a later transpose's inverse into this run's (ScaleSnapshot::absorb).
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

private:
	std::variant<ScaleChangeRequest, ScaleSnapshot> what_;
	bool joins_run_;
};

/// @brief Applies @p request to @p song as a gesture does: one ChangeScale, in an undo step of its own unless
///        @p opening lets it join the newest (a run of MIDI transposes).
/// @return Error::NONE, or the error with nothing changed.
/// When no step can open, the history is broken (StepOpening::break_history_without_step): older steps must not undo
/// onto rows the change moved.
Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening);
/// @brief As change_scale(song, request, opening), in an undo step of its own (ActionType::SCALE_CHANGE).
Error change_scale(::Song& song, ScaleChangeRequest request);

} // namespace deluge::edits
