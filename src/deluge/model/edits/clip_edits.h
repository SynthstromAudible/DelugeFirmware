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
#include "model/clip/clip_writes.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/topology/ids.h"

import std.compat;

class Action;
class Clip;
class Song;

/// Edits of the song's clip lists, each naming its clips by id and its track by id. Each writes the clips' place
/// records (model/clip/clip_writes.h), and the session macro table where a clip leaves the session; its undo is the
/// step's pairs. The clips stage makes the runtime follow, keeping a removed clip whole among the unlisted clips while
/// a step's places name it, so an undo takes the same clip back.
namespace deluge::edits {

/// @brief Adds a clip to the session or the arrangement-only list: a clone of a clip of the song, or a clip the
///        unlisted clips keep under its id (a made clip handed in).
class AddClip final : public ReversibleEdit {
public:
	/// @param track  The clip's track.
	/// @param list   The list it joins.
	/// @param index  Its place in that list.
	/// @param source A clip to clone; none adds the unlisted clip @p id.
	/// @param id     The id to add it under (the unlisted clip kept for it is taken); none mints one.
	AddClip(project::TrackId track, model::ClipList list, int32_t index, std::optional<project::ClipId> source = {},
	        std::optional<project::ClipId> id = {})
	    : track_(track), list_(list), index_(index), source_(source), id_(id) {}

	/// @return No inverse (its undo is the place's pair); Error::BUG when it names no source the model holds and no
	///         unlisted clip, and Error::INSUFFICIENT_RAM when there is no room for the clip, each with nothing
	///         changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: a step's retain keeps the clip it adds (project::StepRetain).
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return The id it added the clip under, once applied.
	[[nodiscard]] std::optional<project::ClipId> id() const noexcept { return id_; }

private:
	project::TrackId track_;
	model::ClipList list_;
	int32_t index_;
	std::optional<project::ClipId> source_;
	std::optional<project::ClipId> id_;
};

/// @brief Removes a clip. A session clip that arrangement instances play moves to the arrangement-only list; any other
///        clip, of either list, leaves the model and is kept unlisted.
class RemoveClip final : public ReversibleEdit {
public:
	/// The section a session clip takes when it becomes arrangement-only: none.
	static constexpr uint8_t kNoSection = 255;
	/// @param clip                The clip.
	/// @param arrangement_at      Where in the arrangement-only list a clip with instances goes.
	/// @param arrangement_section The section such a clip takes there.
	explicit RemoveClip(project::ClipId clip, int32_t arrangement_at = 0, uint8_t arrangement_section = kNoSection)
	    : clip_(clip), arrangement_at_(arrangement_at), arrangement_section_(arrangement_section) {}

	/// @return No inverse (its undo is the pairs of its place, its section and the session macros it cleared);
	///         Error::BUG for a clip neither list holds.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	int32_t arrangement_at_;
	uint8_t arrangement_section_;
};

/// @brief Moves a clip within the session list.
class MoveClip final : public ReversibleEdit {
public:
	/// @param clip  A session clip.
	/// @param index Its new place.
	MoveClip(project::ClipId clip, int32_t index) : clip_(clip), index_(index) {}

	/// @return No inverse (its undo is the place's pair); Error::BUG for a clip the session list does not hold.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	int32_t index_;
};

/// @brief Moves a clip to another track of its kind: an audio clip to an audio track, an instrument clip to a synth,
///        MIDI or CV track (to or from a kit it moves only as a copy: edits::move_clip_to_output). The records name the
///        track; the clips stage moves the runtime clip, its params with it.
class SetClipTrack final : public ReversibleEdit {
public:
	/// @param clip  A clip of either list.
	/// @param track A track of its kind.
	SetClipTrack(project::ClipId clip, project::TrackId track) : clip_(clip), track_(track) {}

	/// @return No inverse (its undo is the pairs of the clip's place and of the arp the move gives it); a move to
	///         where it is writes nothing. Error::BUG for a clip or track the records lack, Error::UNSPECIFIED for a
	///         clip and track of different kinds, a kit on either side, or a clip recording linearly, each with nothing
	///         changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	project::TrackId track_;
};

/// @brief Moves an arrangement-only clip into the session list, in a section.
class ClipToSession final : public ReversibleEdit {
public:
	/// @param clip    An arrangement-only clip.
	/// @param index   Its place in the session list.
	/// @param section The section it takes there.
	ClipToSession(project::ClipId clip, int32_t index, uint8_t section)
	    : clip_(clip), index_(index), section_(section) {}

	/// @return No inverse (its undo is the pairs of its place and section); Error::BUG for a clip that list does not
	///         hold, and Error::INSUFFICIENT_RAM when the session has no room, each with nothing changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	int32_t index_;
	uint8_t section_;
};

/// @brief [interaction] Hands @p made, a clip built unlisted with its own recipe and on its output, to the model under
///        its own id: kept among the song's unlisted clips, then added to @p list at @p index by an AddClip recorded
///        into @p step (null: no undo). On failure the clip is let go of.
/// @return The clip's id, or the AddClip's error.
[[nodiscard]] std::expected<project::ClipId, Error> hand_in(Context& ctx, ::Clip& made, model::ClipList list,
                                                            int32_t index, Action* step);

/// @brief As hand_in(Context&, ::Clip&, model::ClipList, int32_t, Action*), opening the gesture's step for the AddClip.
/// @param opening The step to open, or join.
/// @param step    Set to the step the AddClip recorded into (null when none opened), for the gesture's later Edits.
[[nodiscard]] std::expected<project::ClipId, Error> hand_in(Context& ctx, ::Clip& made, model::ClipList list,
                                                            int32_t index, StepOpening opening, Action** step);

/// @brief [interaction] The way back over @p clip's listing, for a take's step that lists a clip no record wrote into
///        it (a take's made clip, a recording's overdub): its place pair, with no place before. Undone, the clip leaves
///        its list, kept while the record names it; redone, it is listed where it was.
/// @return The record, or null with no room for it (the caller breaks the history).
[[nodiscard]] Inverse listing_of(::Song& song, project::ClipId clip);

} // namespace deluge::edits
