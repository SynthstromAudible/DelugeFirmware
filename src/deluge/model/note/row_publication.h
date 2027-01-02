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
/// an operation's tables handed over together as one batch, with the topology snapshot and track table its pass
/// rebuilt, which the render takes at the top of a block: a block sees an operation's rows, lists and tracks whole,
/// or none of them.

#include "model/clip/clip_view.h"
#include "model/note/row_params.h"
#include "modulation/params/lane_batch.h"
#include "processing/engines/render_domain.h"
#include "project/doc_note_row.h"
#include "project/shared.h"
#include "project/topology/ids.h"

import std;
import deluge.base.concurrency.publication;

class Clip;
class InstrumentClip;
class ParamCollection;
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
		/// A melodic row's expression set, captured at publish, for the render to bind without the row list. Read on
		/// the render only while not gone(): a row's set outlives every table naming it (RowPublishing::retire_set).
		ParamCollection* expression{nullptr};
		/// The row's params box (NoteRow::params_box()), for every row: no row-list edit moves it, and it outlives
		/// every table naming it (RowPublishing::retire_params()).
		RowParams* params{nullptr};
		/// A MIDI or gate drum row's arp set (in its params), captured at publish whatever the walk flag: what the
		/// render arpeggiates the row's notes by without the row list. Outlives every table naming it (retire_set).
		ParamCollection* arp{nullptr};
	};
	std::vector<Entry> rows;

	[[nodiscard]] std::span<const Entry> entries() const noexcept { return rows; }
	/// @return The published record made from @p source for the row @p id, or nullptr: a record a new row's took the
	///         place of in memory is another row's. Tries the entry at @p hint and its neighbours first.
	[[nodiscard]] const project::DocNoteRow* find(const project::DocNoteRow* source, project::NoteRowId id,
	                                              std::size_t hint) const noexcept;
};

/// @brief One operation's tables, for the clips it changed. The render takes it whole: each clip's table becomes the
///        one it plays, and the one it replaces stays with the batch, freed with it.
class RowBatch {
public:
	struct Entry {
		InstrumentClip* clip;
		/// The clip's new table: the batch's until the render takes it, then the clip's.
		ClipRows* rows;
		/// Whether an edit of the clip's rows asked for its next events (RowPublishing::expect()): the take finds them
		/// again.
		bool expect{false};
	};
	/// A clip's view, as its records stood at the batch's making: the take makes it the one the render reads
	/// (Clip::take_view()).
	struct View {
		Clip* clip;
		ClipView view;
		/// The clip's Clip::render_view_writes() as the view was built.
		uint32_t render_writes{0};
	};
	const ::Song* song{nullptr};
	/// The views of the clips whose fields or audio record changed since the last batch, of any clip type.
	std::vector<View> views;
	/// Which batch of its publishing this is, counted from 1.
	uint32_t serial{0};
	std::vector<Entry> entries;
	/// The generation of the topology snapshot staged with the batch, taken with it; none: it carries none.
	std::optional<uint32_t> topology_generation;
	/// Whether a track table was staged with the batch, taken with it.
	bool tracks{false};
	/// Whether a settings part was staged with the batch, taken with it.
	bool settings{false};
	/// The lanes and next repeats the jobs since the last batch built (modulation::LanePublication), taken with it.
	modulation::LaneBatch lanes;

	RowBatch() = default;
	RowBatch(const RowBatch&) = delete;
	RowBatch& operator=(const RowBatch&) = delete;
	~RowBatch();

	/// @brief [render] Notes that the take made entry @p i's table its clip's in place of @p displaced, which the batch
	///        owns from then on. The take reaches the batch only as published, so this is the render's one write.
	void took(std::size_t i, ClipRows* displaced) const noexcept;
	/// @return Whether the render took the batch.
	[[nodiscard]] bool taken() const noexcept { return taken_; }
	/// @return The tables the batch frees with it: the ones its take displaced, or its own when never taken.
	[[nodiscard]] const ClipRows* owned(std::size_t i) const noexcept {
		return taken_ ? displaced_[i] : entries[i].rows;
	}
	/// @brief [interaction] Sizes the displaced tables for every entry, before the batch is staged.
	void seal() { displaced_.assign(entries.size(), nullptr); }

private:
	mutable std::vector<ClipRows*> displaced_;
	mutable bool taken_{false};
};

/// @brief A song's row publishing: the clips whose rows changed since the last batch, and the batch slot. Lives in
///        the song's live state (SongLive::rows).
class RowPublishing {
public:
	RowPublishing();
	RowPublishing(const RowPublishing&) = delete;
	RowPublishing& operator=(const RowPublishing&) = delete;
	~RowPublishing();

	/// @brief [any tier] Whether @p publishing is one that lives now: a set's publishing (ParamCollection::tabled_by())
	///        may have gone with its song, and every table it handed over with it. The caller holds the render off,
	///        which songs are made and destroyed with (the list of live publishings changes only so).
	[[nodiscard]] static bool is_live(const RowPublishing* publishing) noexcept;

	/// @brief [interaction] @p row of @p clip changed; none: its row list did. Out of memory, every clip is marked
	/// whole
	///        at the next publish().
	void mark(project::ClipId clip, std::optional<project::NoteRowId> row) noexcept;
	/// @brief [interaction] @p clip's fields or audio record changed: its view rides the next batch. Out of memory,
	///        every clip's view rides it.
	void mark_view(project::ClipId clip) noexcept;
	/// @brief [interaction] Builds a table for every changed clip, listed or made since the last commit
	///        (channel::pending_made_clips()), and hands them over as one batch. While the last batch is still untaken,
	///        or out of memory, it hands over nothing: its clips stay marked for the next pass.
	/// @return Whether a batch was handed over.
	bool publish(::Song& song);
	/// @brief [render], or [interaction] with the render held off: takes the waiting batch whole, with the topology
	///        snapshot and track table staged with it. The render calls it once per block, at the block's top.
	void take(::Song& song) noexcept;
	/// @brief [either tier] Takes a waiting batch (the render held off, off the render) and lets go of the topology
	///        snapshot and track table a pass holds: every direct publish of the topology or the table calls it first,
	///        so nothing older than what it publishes can be taken after it.
	/// @param leaving For a retire: the object leaving. A held snapshot or table stays unless it names it: it is
	///                newer than the published one the retire republishes without it.
	void settle_staged(::Song& song, const void* leaving = nullptr) noexcept;
	/// @brief [interaction] @p clip is leaving the render's reach: a waiting batch naming it is withdrawn, its other
	///        clips marked again.
	void gone(Clip& clip);
	/// @brief [interaction] Hand over every change and take it at once, the render held off: a spec's or audit's
	///        settled state.
	void settle(::Song& song);
	/// @return [interaction] The clips whose played table differs from their records (count them after settle()).
	[[nodiscard]] int32_t check(::Song& song) const;
	/// @return [interaction] The clips whose newest view differs from their records (count them after settle()).
	[[nodiscard]] int32_t check_views(::Song& song) const;
	/// @return Host builds: how many clips a handed-over batch left with a stale view (a write that marked nothing).
	[[nodiscard]] uint32_t views_stale_seen() const noexcept { return views_stale_seen_; }
	/// @brief [interaction] An edit asks for @p clip's next events (InstrumentClip::expectEvent()), before or after its
	///        write: where the pass changed the clip's rows, which reach the render later, the take finds them again
	///        from the new rows.
	void expect(project::ClipId clip);
	/// @return How many passes handed nothing over because a batch was still untaken.
	[[nodiscard]] uint32_t passes_held_back() const noexcept { return held_back_; }
	/// @return Host builds: how many clips a handed-over batch left stale (a record write that marked nothing).
	[[nodiscard]] uint32_t stale_seen() const noexcept { return stale_seen_; }
	/// @return The marks waiting for the next pass: one per changed row, or per clip changed whole.
	[[nodiscard]] std::size_t marks() const noexcept { return changed_.size(); }
	/// @return Host builds: how many tables were retired while a row still played a record only they held (a copy of a
	///         row whose own clip's table was not taken first).
	[[nodiscard]] uint32_t retired_while_played() const noexcept { return retired_while_played_; }
	/// @brief [interaction] @p set's row has gone, the set marked gone(): it is destroyed once the render has taken a
	///        batch handed over after now, whose tables name it no longer. It waits linked through itself
	///        (ParamCollection::retire_link()), so this allocates nothing and cannot fail.
	void retire_set(ParamCollection& set) noexcept;
	/// @return How many retired sets wait for their batch.
	[[nodiscard]] std::size_t sets_retiring() const noexcept;
	/// @brief [interaction] @p box's row has gone: it is destroyed, its collections with it, once the render has taken
	///        a batch handed over after now, whose tables name it no longer. It waits linked through itself
	///        (RowParams::older_retired), so this allocates nothing and cannot fail.
	void retire_params(RowParams& box) noexcept;
	/// @return How many retired row params boxes wait for their batch.
	[[nodiscard]] std::size_t params_retiring() const noexcept;

private:
	/// @brief [interaction] Destroys each retired set and row params box the render can reach no more: a batch
	///        handed over after it went has been taken.
	void reclaim_sets() noexcept;
	/// @brief [interaction] Marks each row of a list the render does not walk whose expression set was made or dropped
	///        since its clip's newest table named it: a set rides its row's entry. Walks only when some set changed.
	void mark_set_changes(::Song& song);
	/// @brief [interaction] Tells each clip's list whether the render walks it (InstrumentClip::sync_row_list_walk()),
	///        then points the rows of each it does not walk at the table it plays now, where it took one since: before
	///        a later batch can displace it, so a row never names a freed record.
	void point_heard(::Song& song) noexcept;
	/// ParamCollection::anySetChanges() when mark_set_changes() last walked.
	uint32_t sets_seen_{~0u};
	/// The newest retired set, each linking to the one retired before it (ParamCollection::retire_link()).
	ParamCollection* retiring_{};
	/// The newest retired row params box, each linking to the one retired before it (RowParams::older_retired).
	RowParams* retiring_params_{};
	/// The publishings live now, each linking to the one made before it (is_live()); changed with the render held.
	static inline RowPublishing* newest_live_{nullptr};
	RowPublishing* older_live_{nullptr};
	/// The batches handed over so far (RowBatch::serial).
	uint32_t published_{0};
	/// [render writes] The serial of the batch whose take ended last: a retired set or box goes once its batch's take
	/// has ended, not only begun (a take reads the tables and boxes the batch displaces, a dropped row's note ending on
	/// its drum).
	std::atomic<uint32_t> taken_serial_{0};
	/// @return The clips whose newest table (@p staged's, else the played one) differs from their records; clips
	///         still marked are skipped.
	[[nodiscard]] int32_t stale_clips(::Song& song, const RowBatch* staged) const;
	/// @return The clips whose newest view differs from their records; clips still marked are skipped.
	[[nodiscard]] int32_t stale_views(::Song& song) const;

	struct Changed {
		project::ClipId clip;
		std::optional<project::NoteRowId> row; ///< none: every row of the clip (but a drums-only mark)
		/// Only the clip's rows' drums changed (its kit's track entry): its table shares every row, its player finds
		/// its rows' drums again as it takes it.
		bool drums{false};
	};
	std::vector<Changed> changed_;
	/// The marked clips whose next events an edit asked for.
	std::vector<project::ClipId> expects_;
	base::concurrency::Publication<RowBatch, AudioEngine::RenderRetire<RowBatch>> batch_;
	uint32_t held_back_{0};
	uint32_t stale_seen_{0};
	uint32_t views_stale_seen_{0};
	/// model::render_view_writes_total() as the last publish found it.
	uint32_t render_view_writes_seen_{0};
	uint32_t retired_while_played_{0};
	/// The clips whose view the next batch carries (mark_view()).
	std::vector<project::ClipId> views_;
	/// A mark found no room: the next publish() marks every clip whole.
	bool all_marked_{false};
	/// A view mark found no room: the next publish() carries every clip's view.
	bool all_views_{false};
};

/// @return [either tier] The table the render plays for @p clip, or nullptr before its first batch.
[[nodiscard]] const ClipRows* played_rows(const InstrumentClip& clip) noexcept;

/// @brief [render] at a take, for a list it walks; [interaction] for one it does not (RowPublishing::point_heard()):
///        points each of @p clip's rows at its entry in @p rows (none: at nothing), the record its heard reads find.
void point_rows(InstrumentClip& clip, const ClipRows* rows) noexcept;

/// @brief [any tier] Lets go of @p set, a melodic row's set a published row table may name (row_tabled()), as its row
///        goes: marked gone with the render held off, its player told, then retired by the publishing whose tables
///        named it (RowPublishing::retire_set(), on the interaction tier), or destroyed at once where that publishing
///        has gone, and every table it handed over with it. A set a live publishing may still name is never freed off
///        the interaction tier: there it is kept (a contract failure, E493). It runs from SRAM: a manager's destructor
///        calls it, which the render reaches.
void retire_row_set(ParamCollection& set) noexcept;

/// @brief [any tier] Destroys and frees @p set, a row's set nothing reaches any more.
void destroy_row_set(ParamCollection& set) noexcept;

/// @brief Installs the song's rows-changed hook (project::RowsChanged), marking its publishing.
void install_row_publishing(::Song& song);

} // namespace deluge::model
