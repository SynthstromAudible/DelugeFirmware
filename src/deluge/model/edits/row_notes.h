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
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;

namespace deluge::bridge {
struct RowTarget;
}

namespace deluge::edits {

/// @brief Sets a row's notes, and its length when held, to a copy: the inverse of every Edit that rewrites a row's
///        notes. A gone melodic row is made again at its y under its id when no row holds that y; a gone kit row, or a
///        y another row holds, refuses (kit rows come back by their own Edits, earlier in the undo walk).
class SetRowNotes final : public ReversibleEdit {
public:
	/// @brief A snapshot of @p target's notes.
	/// @param with_length Whether the row's length is held too (an edit that changes it).
	/// @param run_tag     What a run is further scoped to within the row (a repeat's square), 0 for the row alone.
	/// @return The snapshot, or an empty Inverse when there is no room for it.
	[[nodiscard]] static Inverse of(const bridge::RowTarget& target, bool with_length = false, uint32_t run_tag = 0);
	/// @brief As of(), but for an edit joining a run already in @p ctx's step, whose oldest snapshot is the one kept:
	///        then one with no copy of the notes.
	[[nodiscard]] static Inverse for_run(Context& ctx, const bridge::RowTarget& target, bool with_length = false,
	                                     uint32_t run_tag = 0);

	/// @param address The row.
	/// @param y       A melodic row's y note, where it is made again if gone.
	/// @param kit     Whether the row is a kit's.
	/// @param notes   Its notes, taken.
	/// @param length  Its length, when held.
	/// @param run_tag What the run is further scoped to within the row.
	SetRowNotes(project::NoteRowAddress address, int32_t y, bool kit, NoteVector&& notes, std::optional<int32_t> length,
	            uint32_t run_tag = 0);

	/// @return The row's notes (and length) before, as SetRowNotes; Error::BUG for a gone clip, a gone kit row, or a
	///         gone melodic row whose y another row holds.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Whether it sets the row's length: a length change it makes back meets the lanes as the step's lane
	/// record
	///         leaves them.
	[[nodiscard]] bool follows_lane_record() const noexcept override { return length_.has_value(); }
	/// @return Its own bytes, its notes' and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return Error::UNSPECIFIED where a lane it holds has changed since; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override { return lanes_ ? lanes_->refusal(ctx) : Error::NONE; }
	/// @return Whether it holds lanes.
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_ && !lanes_->empty(); }
	/// @brief Its lanes' offsets moved with a preset save's baselines.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override {
		if (lanes_) {
			lanes_->keep_values(set, before, after);
		}
	}
	/// @brief Holds @p lanes, the way back of the lanes the row's length change trimmed: they go before a length it
	///        shortens and after one it lengthens, so the length's own trim never reaches them.
	void hold_lanes(RecordedLanes&& lanes) { lanes_ = std::move(lanes); }
	/// @brief Keeps the run's oldest snapshot, taking a later edit's lanes (undone before its own).
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @return ROW_NOTES: a run of edits of one row keeps the oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return The row's length this restores, when held.
	[[nodiscard]] std::optional<int32_t> length() const noexcept { return length_; }
	/// @return The notes this restores: a run's oldest.
	[[nodiscard]] const NoteVector& notes() const noexcept { return notes_; }
	/// @return The row it restores.
	[[nodiscard]] project::NoteRowAddress address() const noexcept { return address_; }

private:
	project::NoteRowAddress address_;
	int32_t y_;
	bool kit_;
	NoteVector notes_;
	std::optional<int32_t> length_;
	uint32_t run_tag_;
	std::optional<RecordedLanes> lanes_;
};

/// @brief [interaction] The row @p address names, made again at @p y under its id when it is gone and melodic and no
///        row holds that y (a structural write, published at once).
/// @return The row, or nullopt: the clip gone, a kit row gone, or the y held by another row.
[[nodiscard]] std::optional<bridge::RowTarget> row_or_remade(Context& ctx, project::NoteRowAddress address, int32_t y,
                                                             bool kit);

/// @brief Sets several rows of one clip to their notes: the inverse of an edit across rows (a clear, a move). Each row
///        is had (made again if gone, as SetRowNotes does) before any is written, so it refuses with nothing changed.
class SetRowsNotes final : public ReversibleEdit {
public:
	/// @brief One row's notes.
	struct Row {
		project::NoteRowId id; ///< The row.
		int32_t y;             ///< A melodic row's y, where it is made again if gone.
		bool kit;              ///< Whether the row is a kit's.
		NoteVector notes;      ///< Its notes.
	};

	/// @brief Nothing to set: the inverse of an edit that changed no notes (an audio clip's clear).
	explicit SetRowsNotes(project::ClipAddress clip) : clip_(clip) {}
	/// @param clip The clip.
	/// @param rows Its rows and their notes, taken.
	SetRowsNotes(project::ClipAddress clip, std::vector<Row>&& rows) : clip_(clip), rows_(std::move(rows)) {}

	/// @brief A snapshot of @p clip's rows @p ids (each once).
	/// @return The snapshot, or an empty Inverse with no room.
	[[nodiscard]] static Inverse of(::InstrumentClip& clip, std::span<const project::NoteRowId> ids);
	/// @brief A snapshot of every row of @p clip.
	[[nodiscard]] static Inverse of_all(::InstrumentClip& clip);
	/// @brief Adds a row with @p row's notes to the snapshot (a row the edit made: undo empties it).
	void add(Row&& row) { rows_.push_back(std::move(row)); }
	/// @brief Merges, as an inverse in a step, under @p key and @p scope: the run of edits that made it keeps it.
	void merges_as(MergeKey key, uint64_t scope) {
		key_ = key;
		scope_ = scope;
	}

	/// @brief Holds @p lanes, the way back of the lanes the edit cleared: taken after the notes.
	void hold_lanes(RecordedLanes&& lanes) { lanes_ = std::move(lanes); }

	/// @return The rows' notes before, as SetRowsNotes; Error::BUG when a row cannot be had, with nothing changed, or
	///         a lane its record cannot take.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes, its notes' and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return Error::UNSPECIFIED where a lane it holds has changed since; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override { return lanes_ ? lanes_->refusal(ctx) : Error::NONE; }
	/// @return Whether it holds lanes.
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_ && !lanes_->empty(); }
	/// @brief Its lanes' offsets moved with a preset save's baselines.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override {
		if (lanes_) {
			lanes_->keep_values(set, before, after);
		}
	}
	/// @brief Keeps the run's oldest snapshot, taking a later edit's lanes (undone before its own).
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;
	/// @return The key it was given to merge under, if any.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return key_; }
	/// @return Its scope under that key.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return scope_; }

private:
	project::ClipAddress clip_;
	std::vector<Row> rows_;
	/// @brief The rows' notes set, without the lanes.
	[[nodiscard]] std::expected<Inverse, Error> set_rows(Context& ctx);

	std::optional<MergeKey> key_;
	uint64_t scope_ = 0;
	std::optional<RecordedLanes> lanes_;
};

/// @return The merge scope of the clip @p clip: never a row's.
[[nodiscard]] constexpr uint64_t clip_scope(project::ClipId clip) noexcept {
	return std::to_underlying(clip) | (1ULL << 63);
}

/// @return The merge scope of the row @p address names, further scoped by @p run_tag when not 0.
[[nodiscard]] uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag = 0) noexcept;

} // namespace deluge::edits
