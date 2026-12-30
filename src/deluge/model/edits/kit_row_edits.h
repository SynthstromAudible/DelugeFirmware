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
#include "project/doc_drum.h"
#include "project/topology/ids.h"

import std.compat;

class Drum;
class InstrumentClip;
class Kit;
class NoteRow;
class Song;

/// Writes to a kit's rows and to the links of its clips' rows that record no undo. Each writes the records only, in a
/// RecordOperation: at its outermost end the kit-row reconciler makes the drums follow (model/instrument/
/// kit_reconciler.h) and the track table is republished.
namespace deluge::edits::writes {

/// @brief Adds a row to @p kit at @p at (clamped to its rows), its record @p drum, under @p id or a newly minted one.
/// @return The row's id, or the error: BUG for a kit the records hold no rows for, or an id another drum's record
///         holds.
[[nodiscard]] std::expected<project::KitRowId, Error>
add_kit_row(Context& ctx, ::Kit& kit, int32_t at, project::DocDrum drum, std::optional<project::KitRowId> id = {});

/// @brief Removes the row @p id from @p kit (nothing when it has none). Its record stays, and its drum hibernates, so a
///        row re-added under the id takes them back.
void remove_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id);

/// @brief Moves the row @p id of @p kit to @p to (clamped to its rows).
void move_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id, int32_t to);

/// @brief Makes the row @p row of @p clip play the kit row @p kit_row, or no drum.
/// @return BUG when @p clip has no row @p row.
[[nodiscard]] Error set_note_row_kit_row(Context& ctx, ::InstrumentClip& clip, project::NoteRowId row,
                                         std::optional<project::KitRowId> kit_row);

/// @brief [interaction] Makes a row in kit clip @p clip at @p at (clamped to its rows) under @p id, bound to a new
///        record, playing the drum of @p kit_row where the kit holds it (its params the song's backup for this clip,
///        or new ones), else none: the reconciler gives it the drum its record names at the operation's end. The
///        clip's order is noted first, and the row's record as made.
/// @return The row, or nullptr with no room.
NoteRow* make_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t at, project::NoteRowId id,
                           std::optional<project::KitRowId> kit_row);

/// @brief [interaction] Takes the row at @p index out of kit clip @p clip: the clip's order and the row's record noted,
///        its note stopped, its params parked under its drum and the clip (NoteRow::setDrum(nullptr)), its record
///        erased, the row destroyed. Its expression lanes stay in the model under its drum and the clip, where a row
///        made again for it finds them (bridge::install_row_access's make).
void take_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t index);

} // namespace deluge::edits::writes

/// Edits of a kit's rows and of its clips' rows, each naming its kit by its track, its clip by id and its rows by id.
/// Each writes the records (the kit-row writes above), and its step holds the versions it replaced (versioned()): an
/// undo puts them back, and the reconciler makes the drums follow.
namespace deluge::edits {

/// @brief Adds a row to a kit, its record given.
class AddKitRow final : public ReversibleEdit {
public:
	/// @param kit  The kit's track.
	/// @param at   Its place among the kit's rows.
	/// @param drum Its record.
	/// @param id   The id to add it under (a row whose drum hibernates, which comes back); none mints one.
	AddKitRow(project::TrackId kit, int32_t at, project::DocDrum drum, std::optional<project::KitRowId> id = {})
	    : kit_(kit), at_(at), drum_(std::move(drum)), id_(id) {}

	/// @return No inverse: its step holds the kit's track versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its bytes and its record's heap.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The id it added the row under, once applied.
	[[nodiscard]] std::optional<project::KitRowId> id() const noexcept { return id_; }

private:
	project::TrackId kit_;
	int32_t at_;
	project::DocDrum drum_;
	std::optional<project::KitRowId> id_;
};

/// @brief Removes a row from a kit; no row of the kit's clips may play it (Error::BUG). Its drum hibernates.
class RemoveKitRow final : public ReversibleEdit {
public:
	/// @param kit The kit's track.
	/// @param id  The row.
	RemoveKitRow(project::TrackId kit, project::KitRowId id) : kit_(kit), id_(id) {}

	/// @return No inverse: its step holds the kit's track versions either side (versioned()); its row's drum stays
	///         hibernated, its record holding what its arp generated, while a step names the row.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId kit_;
	project::KitRowId id_;
};

/// @brief Puts a drum made outside the records (a preset read for a kit row) into a kit as a new row under a fresh id.
///        With a row it replaces, the new row takes that row's place, every row of the kit's clips playing it plays the
///        new one, and the replaced row goes: its drum hibernates, as a removed row's does.
class AdoptKitRowDrum final : public ReversibleEdit {
public:
	/// @param kit      The kit's track.
	/// @param drum     The drum, in no kit and no song yet: the kit's once applied.
	/// @param name     Its name.
	/// @param replaces The row it replaces; none puts it at the kit's top.
	AdoptKitRowDrum(project::TrackId kit, ::Drum& drum, std::string name,
	                std::optional<project::KitRowId> replaces = {})
	    : kit_(kit), drum_(&drum), name_(std::move(name)), replaces_(replaces) {}

	/// @return The inverse of its clips' rows' links, with a row replaced (none otherwise): its step holds the kit's
	///         track versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: the drum is the kit's, and its step holds the drum's records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return The new row's id, once applied.
	[[nodiscard]] std::optional<project::KitRowId> id() const noexcept { return id_; }

private:
	project::TrackId kit_;
	::Drum* drum_; ///< Null once the kit has it.
	std::string name_;
	std::optional<project::KitRowId> replaces_;
	std::optional<project::KitRowId> id_;
};

/// @brief Adds a new row to a kit clip, playing a kit row or none.
class AddNoteRow final : public ReversibleEdit {
public:
	/// @param clip    The clip.
	/// @param at      Its place among the clip's rows.
	/// @param kit_row The kit row it plays, or none.
	/// @param id      The id to add it under; none mints one.
	/// @param colour_offset The clip's colour offset once it is added (a new lowest row keeps the others' colours);
	///                      none leaves it.
	AddNoteRow(project::ClipId clip, int32_t at, std::optional<project::KitRowId> kit_row,
	           std::optional<project::NoteRowId> id = {}, std::optional<int16_t> colour_offset = {})
	    : clip_(clip), at_(at), kit_row_(kit_row), id_(id), colour_offset_(colour_offset) {}

	/// @return No inverse: its step holds the row's record, the clip's order and its fields either side
	///         (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return The id it added the row under, once applied.
	[[nodiscard]] std::optional<project::NoteRowId> id() const noexcept { return id_; }

private:
	friend NoteRow* writes::make_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t at, project::NoteRowId id,
	                                          std::optional<project::KitRowId> kit_row);
	/// @brief make_kit_clip_row's body: the clip's rows are bound through this class's friendship (InstrumentClip).
	static NoteRow* make_row(::Song& song, ::InstrumentClip& clip, int32_t at, project::NoteRowId id,
	                         std::optional<project::KitRowId> kit_row);

	project::ClipId clip_;
	int32_t at_;
	std::optional<project::KitRowId> kit_row_;
	std::optional<project::NoteRowId> id_;
	std::optional<int16_t> colour_offset_;
};

/// @brief Removes a row from a kit clip: its record goes into the step, its params to the song's backup and its
///        expression lanes stay in the model, under its drum and clip (as a row's deletion does), where an undo's row
///        finds them again. An
///        undo dropped unapplied leaves that backup, as a row's deletion does, until its drum goes.
class RemoveNoteRow final : public ReversibleEdit {
public:
	/// @param clip The clip.
	/// @param id   The row.
	RemoveNoteRow(project::ClipId clip, project::NoteRowId id) : clip_(clip), id_(id) {}

	/// @return No inverse: its step holds the row's record and the clip's order either side (versioned());
	///         Error::BUG for a row the clip does not hold.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	friend void writes::take_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t index);
	/// @brief take_kit_clip_row's body: the clip's rows are unbound through this class's friendship (InstrumentClip).
	static void take_row(::Song& song, ::InstrumentClip& clip, int32_t index);

	project::ClipId clip_;
	project::NoteRowId id_;
};

/// @brief Moves a row within its kit clip.
class MoveNoteRow final : public ReversibleEdit {
public:
	/// @param clip The clip.
	/// @param id   The row.
	/// @param to   Its new place.
	MoveNoteRow(project::ClipId clip, project::NoteRowId id, int32_t to) : clip_(clip), id_(id), to_(to) {}

	/// @return No inverse: its step holds the clip's order either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	project::NoteRowId id_;
	int32_t to_;
};

/// @brief Changes the kit row a kit clip's row plays.
class SetNoteRowKitRow final : public ReversibleEdit {
public:
	/// @param clip    The clip.
	/// @param id      The row.
	/// @param kit_row The kit row it plays from now, or none.
	SetNoteRowKitRow(project::ClipId clip, project::NoteRowId id, std::optional<project::KitRowId> kit_row)
	    : clip_(clip), id_(id), kit_row_(kit_row) {}

	/// @return No inverse: its step holds the row's record either side, its link with it (versioned()); Error::BUG
	///         for a row the clip does not hold.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	project::NoteRowId id_;
	std::optional<project::KitRowId> kit_row_;
};

} // namespace deluge::edits
