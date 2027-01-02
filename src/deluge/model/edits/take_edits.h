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
#include "playback/recording_pass.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.takes;

/// The song's take records (project::Song::takes): what each recording pass began, and the launch a clip took from the
/// clip it replaced. Each write is noted into the step open, so the step's pairs undo it, and the take follower
/// (TakeFollower, take_follower.h) follows each pair, whichever way it goes.
namespace deluge::edits {

/// @brief Writes one take record: @p key's mark becomes @p mark, or goes with none.
class MarkTake final : public ReversibleEdit {
public:
	MarkTake(project::TakeKey key, std::optional<project::TakeMark> mark) : key_{key}, mark_{mark} {}

	/// @return No inverse: its undo is the store's pairs.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TakeKey key_;
	std::optional<project::TakeMark> mark_;
};

/// @brief Claims a made clip's listing as the step's own: its place pair, with no place before. A clip a recording
///        made is listed where no record writes it (its hand-in, behind the runtime); the pass that made it claims
///        the listing. Undone, the clip leaves its list, kept while the record names it; redone, it is listed where it
///        was.
class ClaimListing final : public ReversibleEdit {
public:
	explicit ClaimListing(project::ClipId clip) : clip_{clip} {}

	/// @return No inverse: its undo is the place's pair; Error::BUG when no place of the clip is there to claim.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
};

/// @brief [interaction] Applies @p edit, versioned, into recording pass @p pass's step through the pass's run
///        (model::pass_run): a pass's own writes, made as its take commits. It records past the commit's RecordNothing
///        and settles nothing first: it is part of the settle. Where no step may open (the arrangement records), the
///        edit applies unrecorded.
/// @return The edit's error, with nothing changed; the commit's error; or Error::NONE.
[[nodiscard]] Error apply_in_pass(Context& ctx, ReversibleEdit& edit, playback::RecordingPass pass);

} // namespace deluge::edits
