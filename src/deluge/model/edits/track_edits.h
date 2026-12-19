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
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "project/topology/ids.h"

import std.compat;

class Output;
class Song;

/// Track Edits: a track made or taken away, naming its output by its track id. The topology is the only truth of the
/// track list; the list follows it (model::reconcile_tracks), an output off it waiting in the song's pool, held by the
/// steps that can bring its track back.
namespace deluge::edits {

/// The step a track gesture opens: one of its own; with none to open (a menu up), the history breaks rather than leave
/// older steps undoing onto a list they never saw.
inline constexpr StepOpening kTrackStep{
    .type = ActionType::TRACK_EDIT, .addition = ActionAddition::NOT_ALLOWED, .break_history_without_step = true};

/// @brief Adds a track for the output the song's pool holds under its id, at a place in the song's order. Its undo is
///        the versions of the records it wrote: the track, the order, and the output's own records (Song::adoptOutput,
///        written here so the step holds them).
class CreateTrack final : public ReversibleEdit {
public:
	/// @param id    The track's id: the output's, held in the song's pool (park_new_output).
	/// @param place Its place in the song's order (clamped to the end).
	CreateTrack(project::TrackId id, int32_t place) : id_{id}, place_{place} {}

	/// @return No inverse (its undo is versions); Error::BUG, with nothing written, when the pool holds no output
	///         under its id or a track already has it.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId id_;
	int32_t place_;
};

/// @brief Takes a track out of the song: its empty instances erased, every track recording from it recording from none,
///        then its track record and its place in the order. The list follows, its output parked while a step holds it
///        (OutputPool). Its undo is the versions of the records it wrote.
class DeleteTrack final : public ReversibleEdit {
public:
	/// @param id The track to delete.
	explicit DeleteTrack(project::TrackId id) : id_{id} {}

	/// @return No inverse (its undo is versions); Error::BUG, with nothing written, when there is no such track or no
	///         listed output for it, an instance of it plays a clip, or it is the song's last track.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId id_;
};

/// @brief [interaction] Puts @p output, made or woken for a new track, in @p song's pool for a CreateTrack to list: its
///        id first (a new one when it has none, or one another output's record holds); one already parked keeps its
///        place and its id.
/// @return Its track id.
[[nodiscard]] project::TrackId park_new_output(::Song& song, ::Output& output);

} // namespace deluge::edits
