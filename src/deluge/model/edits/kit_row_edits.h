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

#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>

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

} // namespace deluge::edits::writes

/// Edits of a kit's rows and of its clips' rows, each naming its kit by its track, its clip by id and its rows by id.
/// Each writes the records (the kit-row writes above) and returns its inverse, made from the data it replaced; the
/// reconciler makes the drums follow.
namespace deluge::edits {

/// @brief Adds a row to a kit, its record given.
class AddKitRow final : public ReversibleEdit {
public:
	/// @param kit  The kit's track.
	/// @param at   Its place among the kit's rows.
	/// @param drum Its record.
	/// @param id   The id to add it under (an undo's); none mints one.
	AddKitRow(project::TrackId kit, int32_t at, project::DocDrum drum, std::optional<project::KitRowId> id = {})
	    : kit_(kit), at_(at), drum_(std::move(drum)), id_(id) {}
	AddKitRow(const AddKitRow&) = delete;
	AddKitRow& operator=(const AddKitRow&) = delete;
	/// Lets go of the drum the hibernation keeps for its row when it was never applied and holds that right
	/// (lets_go_of_hibernated): nothing can re-add the row any more. Its song outlives it: the undo history is cleared
	/// before a song goes.
	~AddKitRow() override;

	/// @return A RemoveKitRow of it.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its bytes, its record's heap, and the hibernated drum's it may re-add.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The id it added the row under, once applied.
	[[nodiscard]] std::optional<project::KitRowId> id() const noexcept { return id_; }
	/// @brief This is the undo of a row's removal in @p song: dropped unapplied, it lets go of the drum its row's
	///        removal hibernated.
	void lets_go_of_hibernated(::Song& song) noexcept { song_ = &song; }

private:
	project::TrackId kit_;
	int32_t at_;
	project::DocDrum drum_;
	std::optional<project::KitRowId> id_;
	bool applied_{false};
	::Song* song_{nullptr}; ///< The song whose hibernated drum it lets go of when dropped unapplied; null for none.
};

/// @brief Removes a row from a kit; no row of the kit's clips may play it (Error::BUG). Its drum hibernates.
class RemoveKitRow final : public ReversibleEdit {
public:
	/// @param kit The kit's track.
	/// @param id  The row.
	RemoveKitRow(project::TrackId kit, project::KitRowId id) : kit_(kit), id_(id) {}

	/// @return An AddKitRow of it, at its place, with its record (what its arp generated taken from the arp), under
	///         its id.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId kit_;
	project::KitRowId id_;
};

/// @brief Adds a row to a kit clip: a new one playing a kit row, or (an undo's) the row a removal detached.
class AddNoteRow final : public ReversibleEdit {
public:
	/// @param clip    The clip.
	/// @param at      Its place among the clip's rows.
	/// @param kit_row The kit row it plays, or none.
	/// @param id      The id to add it under; none mints one.
	/// @param colour_offset The clip's colour offset once it is added (a new lowest row keeps the others' colours);
	///                      none leaves it.
	AddNoteRow(project::ClipId clip, int32_t at, std::optional<project::KitRowId> kit_row,
	           std::optional<project::NoteRowId> id = {}, std::optional<int16_t> colour_offset = {});
	AddNoteRow(const AddNoteRow&) = delete;
	AddNoteRow& operator=(const AddNoteRow&) = delete;
	~AddNoteRow() override;

	/// @return A RemoveNoteRow of it, which puts the clip's colour offset back.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its bytes, and the detached row's (its notes) when it holds one.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The id it added the row under, once applied.
	[[nodiscard]] std::optional<project::NoteRowId> id() const noexcept { return id_; }
	/// @brief Hold the row a removal detached and its record, which apply puts back.
	void hold(std::unique_ptr<NoteRow> row, project::DocNoteRow record);

private:
	project::ClipId clip_;
	int32_t at_;
	std::optional<project::KitRowId> kit_row_;
	std::optional<project::NoteRowId> id_;
	std::optional<int16_t> colour_offset_;
	std::unique_ptr<NoteRow> held_;
	std::optional<project::DocNoteRow> record_;
};

/// @brief Removes a row from a kit clip; its notes and expression go with the undo, its params to the song's backup
///        under its drum and clip (as a row's deletion does), where the undo's row finds them again. An undo dropped
///        unapplied leaves that backup, as a row's deletion does, until its drum goes.
class RemoveNoteRow final : public ReversibleEdit {
public:
	/// @param clip The clip.
	/// @param id   The row.
	/// @param colour_offset The clip's colour offset once it is removed (an undo's); none leaves it.
	RemoveNoteRow(project::ClipId clip, project::NoteRowId id, std::optional<int16_t> colour_offset = {})
	    : clip_(clip), id_(id), colour_offset_(colour_offset) {}

	/// @return An AddNoteRow holding the row, at its place, which puts the clip's colour offset back.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	project::NoteRowId id_;
	std::optional<int16_t> colour_offset_;
};

/// @brief Moves a row within its kit clip.
class MoveNoteRow final : public ReversibleEdit {
public:
	/// @param clip The clip.
	/// @param id   The row.
	/// @param to   Its new place.
	MoveNoteRow(project::ClipId clip, project::NoteRowId id, int32_t to) : clip_(clip), id_(id), to_(to) {}

	/// @return A MoveNoteRow back to where it was.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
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

	/// @return A SetNoteRowKitRow back to the kit row it played.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipId clip_;
	project::NoteRowId id_;
	std::optional<project::KitRowId> kit_row_;
};

} // namespace deluge::edits
