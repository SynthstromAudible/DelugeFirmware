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
/// @file
/// @brief How an instrument clip's row records reach the render: each clip's rows as one immutable table (ClipRows),
/// an operation's tables handed over together as one batch the render takes at the start of a window, so a block sees
/// every clip an operation changed, or none of them.

#include "processing/engines/render_domain.h"
#include "project/doc_note_row.h"
#include "project/shared.h"
#include "project/topology/ids.h"

import std;
import deluge.base.concurrency.publication;

class InstrumentClip;
class Song;

namespace deluge::model {

/// @brief An instrument clip's rows as the render plays them: one entry per bound row, in the clip's row order. Built
///        on the interaction tier, immutable once handed over.
struct ClipRows {
	struct Entry {
		project::NoteRowId id;
		/// The model's record the entry was made from: compared, never read, on the render.
		const project::DocNoteRow* source;
		project::Shared<project::DocNoteRow> record;
	};
	std::vector<Entry> rows;

	[[nodiscard]] std::span<const Entry> entries() const noexcept { return rows; }
	/// @return The published record made from @p source, or nullptr. Tries the entry at @p hint first.
	[[nodiscard]] const project::DocNoteRow* find(const project::DocNoteRow* source, std::size_t hint) const noexcept;
};

/// @brief One operation's tables, for the clips it changed. The render takes it whole: each clip's table becomes the
///        one it plays, and the one it replaces stays with the batch, freed with it.
struct RowBatch {
	struct Entry {
		InstrumentClip* clip;
		/// The clip's new table: the batch's until the render takes it, then the clip's.
		ClipRows* rows;
		/// Whether an edit of the clip's rows asked for its next events (RowPublishing::expect()): the take finds them
		/// again.
		bool expect{false};
		/// [render] The table the take replaced: the batch's from then on.
		mutable ClipRows* displaced{nullptr};
	};
	const ::Song* song{nullptr};
	std::vector<Entry> entries;
	/// [render] Set as the render takes the batch.
	mutable bool taken{false};

	RowBatch() = default;
	RowBatch(const RowBatch&) = delete;
	RowBatch& operator=(const RowBatch&) = delete;
	~RowBatch();
};

/// @brief A song's row publishing: the clips whose rows changed since the last batch, and the batch slot. Lives in
///        the song's live state (SongLive::rows).
class RowPublishing {
public:
	RowPublishing() = default;
	RowPublishing(const RowPublishing&) = delete;
	RowPublishing& operator=(const RowPublishing&) = delete;
	~RowPublishing();

	/// @brief [interaction] @p row of @p clip changed; none: its row list did.
	void mark(project::ClipId clip, std::optional<project::NoteRowId> row);
	/// @brief [interaction] Builds a table for every changed clip and hands them over as one batch. While the last
	///        batch is still untaken it hands over nothing: its clips stay marked for the next pass.
	/// @return Whether a batch was handed over.
	bool publish(::Song& song);
	/// @brief [render], or [interaction] with the render held off: takes the waiting batch whole.
	void take(::Song& song) noexcept;
	/// @brief [interaction] @p clip is leaving the render's reach: a waiting batch naming it is withdrawn, its other
	///        clips marked again.
	void gone(InstrumentClip& clip);
	/// @brief [interaction] Hand over every change and take it at once, the render held off: a spec's or audit's
	///        settled state.
	void settle(::Song& song);
	/// @return [interaction] The clips whose played table differs from their records (count them after settle()).
	[[nodiscard]] int32_t check(::Song& song) const;
	/// @brief [interaction] An edit asks for @p clip's next events (InstrumentClip::expectEvent()): where it changed
	/// the
	///        clip's rows, which reach the render later, the take finds them again from the new rows.
	void expect(project::ClipId clip);
	/// @return How many passes handed nothing over because a batch was still untaken.
	[[nodiscard]] uint32_t passes_held_back() const noexcept { return held_back_; }
	/// @return Host builds: how many clips a handed-over batch left stale (a record write that marked nothing).
	[[nodiscard]] uint32_t stale_seen() const noexcept { return stale_seen_; }

private:
	/// @return The clips whose newest table (@p staged's, else the played one) differs from their records; clips
	///         still marked are skipped.
	[[nodiscard]] int32_t stale_clips(::Song& song, const RowBatch* staged) const;

	struct Changed {
		project::ClipId clip;
		std::optional<project::NoteRowId> row; ///< none: every row of the clip
	};
	std::vector<Changed> changed_;
	/// The marked clips whose next events an edit asked for.
	std::vector<project::ClipId> expects_;
	base::concurrency::Publication<RowBatch, AudioEngine::RenderRetire<RowBatch>> batch_;
	uint32_t held_back_{0};
	uint32_t stale_seen_{0};
};

/// @return [either tier] The table the render plays for @p clip, or nullptr before its first batch.
[[nodiscard]] const ClipRows* played_rows(const InstrumentClip& clip) noexcept;

/// @brief Installs the song's rows-changed hook (project::RowsChanged), marking its publishing.
void install_row_publishing(::Song& song);

} // namespace deluge::model
