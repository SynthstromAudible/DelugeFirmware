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
#include "model/note/row_publication.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "processing/engines/audio_engine.h"
#include "project/row_access.h"
#include "project/shared.h"
#include "project/topology/ids.h"

namespace deluge::model {

namespace {

/// The retires staging a batch with its topology snapshot and track table can make: for each slot, its displaced and
/// its waiting value, and the current value a take may displace first.
constexpr std::size_t kBatchRetireRoom = 9;

[[nodiscard]] project::ClipId clip_id_of(const InstrumentClip& clip) {
	return static_cast<project::ClipId>(clip.id());
}

/// @brief Points each of @p clip's rows at its entry in @p rows (none: at nothing).
void bind(InstrumentClip& clip, const ClipRows* rows) noexcept {
	const int32_t count = static_cast<int32_t>(clip.noteRows.size());
	for (int32_t i = 0; i < count; ++i) {
		NoteRow* row = &clip.noteRows[static_cast<std::size_t>(i)];
		const std::optional<project::NoteRowId> id = row->heard_row_id();
		row->bind_played(rows != nullptr && id ? rows->find(row->record_address(), *id, static_cast<std::size_t>(i))
		                                       : nullptr);
	}
}

/// @brief @p clip's rows as a new table: the rows @p changed names (or every row, when @p all) as new versions, the
///        others sharing @p previous's.
std::unique_ptr<ClipRows> build(const InstrumentClip& clip, const ClipRows* previous, bool all,
                                std::span<const project::NoteRowId> changed) {
	auto rows = std::make_unique<ClipRows>();
	const int32_t count = static_cast<int32_t>(clip.noteRows.size());
	rows->rows.reserve(static_cast<std::size_t>(count));
	for (int32_t i = 0; i < count; ++i) {
		const NoteRow* row = &clip.noteRows[static_cast<std::size_t>(i)];
		const project::DocNoteRow* record = row->record_address();
		if (record == nullptr || !record->row_id) {
			continue; // a row bound to no record is published by none
		}
		const project::NoteRowId id = *record->row_id;
		project::Shared<project::DocNoteRow> version;
		if (!all && previous != nullptr && !std::ranges::contains(changed, id)) {
			for (const ClipRows::Entry& entry : previous->rows) {
				if (entry.source == record && entry.id == id) {
					version = entry.record;
					break;
				}
			}
		}
		if (!version) {
			version = project::Shared<project::DocNoteRow>::make(record->version());
		}
		rows->rows.push_back({.id = id, .source = record, .record = std::move(version)});
	}
	return rows;
}

template <class Visit>
void for_each_instrument_clip(::Song& song, Visit visit) {
	for (ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (int32_t i = 0; i < static_cast<int32_t>(clips->size()); ++i) {
			Clip* clip = (*clips)[static_cast<std::size_t>(i)];
			if (clip->type == ClipType::INSTRUMENT) {
				visit(*static_cast<InstrumentClip*>(clip));
			}
		}
	}
}

/// @return @p song's instrument clip @p id: listed, or made since the last commit and not yet handed in.
InstrumentClip* clip_to_publish(::Song& song, project::ClipId id) {
	if (InstrumentClip* clip = bridge::instrument_clip_at(song, id)) {
		return clip;
	}
	for (Clip* clip : channel::pending_made_clips(song)) {
		if (clip->type == ClipType::INSTRUMENT && clip->id() == std::to_underlying(id)) {
			return static_cast<InstrumentClip*>(clip);
		}
	}
	return nullptr;
}

#ifdef DELUGE_HOST
/// @return How many of @p batch's tables, freed with it, hold a record only they hold that a row of @p song (listed,
///         or made since the last commit) still plays.
uint32_t tables_still_played(::Song& song, const RowBatch& batch) {
	uint32_t played = 0;
	for (std::size_t i = 0; i < batch.entries.size(); ++i) {
		const ClipRows* freed = batch.owned(i);
		if (freed == nullptr) {
			continue;
		}
		bool found = false;
		const auto visit = [&](const InstrumentClip& clip) {
			for (std::size_t r = 0; r < clip.noteRows.size() && !found; ++r) {
				const project::DocNoteRow* record = clip.noteRows[r].played_record();
				found = record != nullptr && std::ranges::any_of(freed->rows, [&](const ClipRows::Entry& e) {
					        return e.record.get() == record && e.record.unique();
				        });
			}
		};
		for_each_instrument_clip(song, visit);
		for (Clip* clip : channel::pending_made_clips(song)) {
			if (!found && clip->type == ClipType::INSTRUMENT) {
				visit(*static_cast<InstrumentClip*>(clip));
			}
		}
		played += found ? 1 : 0;
	}
	return played;
}
#endif

} // namespace

const project::DocNoteRow* ClipRows::find(const project::DocNoteRow* source, project::NoteRowId id,
                                          std::size_t hint) const noexcept {
	const auto matches = [&](std::size_t at) {
		return at < rows.size() && rows[at].source == source && rows[at].id == id;
	};
	// A row made or dropped above this one moves it by one
	for (const std::size_t at : {hint, hint - 1, hint + 1}) {
		if (matches(at)) {
			return rows[at].record.get();
		}
	}
	for (const Entry& entry : rows) {
		if (entry.source == source && entry.id == id) {
			return entry.record.get();
		}
	}
	return nullptr;
}

RowBatch::~RowBatch() {
	for (std::size_t i = 0; i < entries.size(); ++i) {
		delete owned(i);
	}
}

void RowBatch::took(std::size_t i, ClipRows* displaced) const noexcept {
	displaced_[i] = displaced;
	taken_ = true;
}

const ClipRows* played_rows(const InstrumentClip& clip) noexcept {
	return clip.played_rows.load(std::memory_order_acquire);
}

RowPublishing::~RowPublishing() {
	const auto released = batch_.release_all();
	delete released.current;
	delete released.staged;
	delete released.displaced;
}

void RowPublishing::mark(project::ClipId clip, std::optional<project::NoteRowId> row) noexcept {
	if (memory::onRenderTier()) {
		return; // the render writes no row: its write is counted where it is made
	}
	if (all_marked_ || std::ranges::any_of(changed_, [&](const Changed& c) {
		    return c.clip == clip && (c.row == row || !c.row);
	    })) {
		return; // marked already, or its clip whole
	}
	try {
		changed_.push_back({.clip = clip, .row = row});
	} catch (...) {
		all_marked_ = true;
	}
}

bool RowPublishing::publish(::Song& song) {
	if (batch_.displaced_held()) {
#ifdef DELUGE_HOST
		retired_while_played_ += tables_still_played(song, *batch_.displaced());
#endif
		batch_.reserve_displaced();
		batch_.retire_displaced();
	}
	if (batch_.staged() != nullptr) {
		++held_back_; // the render has yet to take the last batch: these changes wait for the next pass
		return false;
	}
	// Parts held for a song no longer current are never staged with this one's batch
	drop_held_topology_not_of(song);
	drop_held_tracks_not_of(song);
	if (all_marked_) {
		changed_.clear();
		for_each_instrument_clip(song, [&](InstrumentClip& clip) { changed_.push_back({.clip = clip_id_of(clip)}); });
		for (Clip* clip : channel::pending_made_clips(song)) {
			if (clip->type == ClipType::INSTRUMENT) {
				changed_.push_back({.clip = project::ClipId{clip->id()}});
			}
		}
		all_marked_ = false;
	}
	// While another song's incoming snapshot or table waits for its swap in the slots, the rows go alone and the parts
	// stay held for a pass after it
	const bool topology = held_topology_for(song) && topology_slot_free_for(song);
	const bool tracks = held_tracks_for(song) && tracks_slot_free_for(song);
	const bool parts = topology || tracks;
	if (changed_.empty() && !parts) {
		expects_.clear(); // an edit that changed no row: its clip's events stand
		return false;
	}
	std::ranges::stable_sort(changed_, {}, &Changed::clip);
	auto batch = std::make_unique<RowBatch>();
	batch->song = &song;
	try {
		std::vector<project::NoteRowId> rows;
		for (auto first = changed_.begin(); first != changed_.end();) {
			const project::ClipId id = first->clip;
			const auto last = std::find_if(first, changed_.end(), [&](const Changed& c) { return c.clip != id; });
			bool all = false;
			rows.clear();
			for (auto it = first; it != last; ++it) {
				if (it->row) {
					rows.push_back(*it->row);
				}
				else {
					all = true;
				}
			}
			first = last;
			InstrumentClip* clip = clip_to_publish(song, id);
			if (clip == nullptr) {
				continue; // gone, or not an instrument clip
			}
			// Shares the newest table's rows, which a take running now may not have made the played one yet
			std::unique_ptr<ClipRows> table = build(*clip, clip->newest_rows, all, rows);
			batch->entries.push_back(
			    {.clip = clip, .rows = table.get(), .expect = std::ranges::contains(expects_, id)});
			clip->newest_rows = table.release(); // the staged batch's
		}
		batch->seal();
		if (!batch->entries.empty() || parts) {
			// Room for all three stages at once: each reserve below asks only for its own room beyond what the list
			// holds, so on their own they would not add up
			AudioEngine::reserveRetirements(kBatchRetireRoom);
			batch_.reserve_stage();
			if (topology) {
				reserve_held_topology();
			}
			if (tracks) {
				reserve_held_tracks();
			}
		}
	} catch (...) {
		// Nothing handed over: the tables go with the batch, and every change waits for the next pass
		for (const RowBatch::Entry& entry : batch->entries) {
			entry.clip->newest_rows = nullptr;
		}
		return false;
	}
	changed_.clear();
	if (batch->entries.empty() && !parts) {
		expects_.clear();
		return false;
	}
	expects_.clear();
	// The parts first: the render takes them only with the batch that names them
	if (topology) {
		batch->topology_generation = stage_held_topology();
	}
	if (tracks) {
		batch->tracks = stage_held_tracks();
	}
	const RowBatch* staged = batch.get();
	batch_.stage(decltype(batch_)::Owned{batch.release()});
#ifdef DELUGE_HOST
	stale_seen_ += static_cast<uint32_t>(stale_clips(song, staged)); // a write no mark reached
#else
	static_cast<void>(staged);
#endif
	return true;
}

void RowPublishing::take(::Song& song) noexcept {
	if (!batch_.take_staged([&](const RowBatch& in) noexcept { return in.song == &song; })) {
		return;
	}
	const RowBatch* batch = batch_.current();
	if (batch->topology_generation) {
		take_staged_topology(song, *batch->topology_generation);
	}
	if (batch->tracks) {
		take_staged_tracks(song);
	}
	for (std::size_t i = 0; i < batch->entries.size(); ++i) {
		const RowBatch::Entry& entry = batch->entries[i];
		batch->took(i, entry.clip->played_rows.exchange(entry.rows, std::memory_order_acq_rel));
		bind(*entry.clip, entry.rows);
		if (entry.expect) {
			// The clip's next events, found again from its new rows: an edit asked, before they reached the render
			entry.clip->ticksTilNextNoteRowEvent = 0;
			entry.clip->Clip::expectEvent();
		}
	}
}

void RowPublishing::gone(InstrumentClip& clip) {
	const project::ClipId id = clip_id_of(clip);
	std::erase_if(changed_, [&](const Changed& c) { return c.clip == id; });
	std::erase(expects_, id);
	const RowBatch* staged = batch_.staged();
	if (staged == nullptr
	    || std::ranges::none_of(staged->entries, [&](const RowBatch::Entry& e) { return e.clip == &clip; })) {
		return;
	}
	for (const RowBatch::Entry& entry : staged->entries) {
		entry.clip->newest_rows = nullptr; // withdrawn with the batch: rebuilt whole at the next pass
		if (entry.clip != &clip) {
			changed_.push_back({.clip = clip_id_of(*entry.clip), .row = std::nullopt});
			if (entry.expect && !std::ranges::contains(expects_, clip_id_of(*entry.clip))) {
				expects_.push_back(clip_id_of(*entry.clip));
			}
		}
	}
	const bool topology = staged->topology_generation.has_value();
	const bool tracks = staged->tracks;
	batch_.reserve_stage();
	batch_.discard_staged(); // a take that won the race left nothing staged: the clip is still alive for it
	if (batch_.current() == staged) {
		return; // taken, its parts with it
	}
	// Withdrawn: its parts go too, the render never taking them without their batch
	if (topology) {
		discard_staged_topology();
	}
	if (tracks) {
		discard_staged_tracks();
	}
}

void RowPublishing::settle_staged(::Song& song, const void* leaving) noexcept {
	{
		const AudioExcludedSection section;
		if (batch_.displaced_held()) {
			try {
				batch_.reserve_displaced();
				batch_.retire_displaced(); // or the take below would decline
			} catch (...) {
				// No room: the take declines, and the staged parts stay for the next take
			}
		}
		take(song);
	}
	if (!memory::onRenderTier()) {
		// The interaction tier's: the next pass builds what is let go of again
		if (leaving == nullptr) {
			drop_held_topology();
			drop_held_tracks();
		}
		else {
			drop_held_topology_naming(leaving);
			drop_held_tracks_naming(leaving);
		}
	}
}

void RowPublishing::expect(project::ClipId clip) {
	if (!std::ranges::contains(expects_, clip)) {
		expects_.push_back(clip); // kept for the batch of this pass's row changes, dropped where the pass made none
	}
}

void RowPublishing::settle(::Song& song) {
	{
		const AudioExcludedSection section;
		take(song);
	}
	if (publish(song)) {
		const AudioExcludedSection section;
		take(song);
	}
}

int32_t RowPublishing::check(::Song& song) const {
	return stale_clips(song, nullptr);
}

int32_t RowPublishing::stale_clips(::Song& song, const RowBatch* staged) const {
	int32_t stale = 0;
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		const ClipRows* rows = played_rows(clip);
		const bool newest_staged =
		    staged != nullptr && std::ranges::any_of(staged->entries, [&](const RowBatch::Entry& e) {
			    if (e.clip == &clip) {
				    rows = e.rows;
				    return true;
			    }
			    return false;
		    });
		if (std::ranges::any_of(changed_, [&](const Changed& c) { return c.clip == clip_id_of(clip); })) {
			return; // held back for the next pass
		}
		std::size_t bound = 0;
		bool ok = true;
		const int32_t count = static_cast<int32_t>(clip.noteRows.size());
		for (int32_t i = 0; i < count && ok; ++i) {
			const NoteRow* row = &clip.noteRows[static_cast<std::size_t>(i)];
			const project::DocNoteRow* record = row->record_address();
			if (record == nullptr || !record->row_id) {
				continue;
			}
			++bound;
			const project::DocNoteRow* published =
			    rows != nullptr ? rows->find(record, *record->row_id, static_cast<std::size_t>(i)) : nullptr;
			ok = published != nullptr && published->same_as(*record)
			     && (newest_staged || row->played_record() == published);
		}
		if (ok && bound != (rows != nullptr ? rows->rows.size() : 0)) {
			ok = false;
		}
		if (!ok) {
			++stale;
		}
	});
	return stale;
}

void install_row_publishing(::Song& song) {
	song.project.on_rows_changed(
	    {.changed = [](project::ClipId clip, std::optional<project::NoteRowId> row,
		               void* context) { static_cast<::Song*>(context)->live.rows.mark(clip, row); },
		 .context = &song});
}

} // namespace deluge::model
