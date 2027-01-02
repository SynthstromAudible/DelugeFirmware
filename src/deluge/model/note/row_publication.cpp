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
#include "model/note/row_params.h"
#include "model/song/settings_publication.h"
#include "processing/players/clip_player.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "processing/engines/audio_engine.h"
#include "project/row_access.h"
#include "project/shared.h"
#include "project/topology/ids.h"

namespace deluge::model {

namespace {

/// The retires staging a batch with its topology snapshot and track table can make: for each slot, its displaced and
/// its waiting value, and the current value a take may displace first.
constexpr std::size_t kBatchRetireRoom = 12;

[[nodiscard]] project::ClipId clip_id_of(const InstrumentClip& clip) {
	return static_cast<project::ClipId>(clip.id());
}

/// @brief @p clip's rows as a new table: the rows @p changed names (or every row, when @p all) as new versions, the
///        others sharing @p previous's.
std::unique_ptr<ClipRows> build(RowPublishing& owner, const InstrumentClip& clip, const ClipRows* previous, bool all,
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
		row->params_box().tabled_by = &owner; // a table may hold the box: it outlives the row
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
		// A row of a list the render plays only as published: its set rides the table, and outlives it (retire_set)
		ParamCollection* expression = nullptr;
		if (!clip.render_needs_row_list()) {
			expression = row->params_box().manager.getExpressionParamSet();
			if (expression != nullptr) {
				expression->mark_row_tabled(owner);
			}
		}
		// A MIDI or gate drum row's arp set rides the table whatever the walk flag; a sound drum's arp is its sound's
		ParamCollection* arp = nullptr;
		if (row->drum != nullptr && row->drum->type != DrumType::SOUND) {
			const ParamCollectionSummary* summary = row->params_box().manager.getArpParamSetSummary();
			arp = summary != nullptr ? summary->paramCollection : nullptr;
			if (arp != nullptr) {
				arp->mark_row_tabled(owner);
			}
		}
		rows->rows.push_back({.id = id,
		                      .source = record,
		                      .record = std::move(version),
		                      .expression = expression,
		                      .params = &row->params_box(),
		                      .arp = arp});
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

/// @brief Calls @p visit with each clip of @p song, of any type: listed, or made since the last commit.
template <class Visit>
void for_each_clip(::Song& song, Visit visit) {
	for (ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (int32_t i = 0; i < static_cast<int32_t>(clips->size()); ++i) {
			visit(*(*clips)[static_cast<std::size_t>(i)]);
		}
	}
	for (Clip* clip : channel::pending_made_clips(song)) {
		visit(*clip);
	}
}

/// @brief Calls @p mark with each kit clip of @p song whose kit's rows' drums the newest track table names otherwise
///        than the published one: a clip player finds its rows' drums in the track table as it takes their table
///        (ClipPlayer::take_rows()), so a table naming other drums must reach each such clip's player with a table.
template <class Mark>
void for_each_redrummed_kit_clip(::Song& song, Mark mark) {
	const TrackTable* newest = newest_tracks(song);
	const TrackTable* published = published_tracks();
	if (published != nullptr && published->song != &song) {
		published = nullptr;
	}
	const auto same = [](const TrackEntry* a, const TrackEntry* b) {
		if (a == nullptr || b == nullptr) {
			return a == b;
		}
		return a->rows == b->rows && a->row_ids == b->row_ids;
	};
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		if (clip.output == nullptr || clip.output->type != OutputType::KIT) {
			return;
		}
		if (!same(newest != nullptr ? newest->find(*clip.output) : nullptr,
		          published != nullptr ? published->find(*clip.output) : nullptr)) {
			mark(clip);
		}
	});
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

RowBatch::~RowBatch() {
	for (std::size_t i = 0; i < entries.size(); ++i) {
		delete owned(i);
	}
}

const ClipRows* played_rows(const InstrumentClip& clip) noexcept {
	return clip.played_rows.load(std::memory_order_acquire);
}

RowPublishing::RowPublishing() {
	const AudioExcludedSection section;
	older_live_ = std::exchange(newest_live_, this);
}

RowPublishing::~RowPublishing() {
	{
		const AudioExcludedSection section;
		for (RowPublishing** link = &newest_live_; *link != nullptr; link = &(*link)->older_live_) {
			if (*link == this) {
				*link = older_live_;
				break;
			}
		}
	}
	const auto released = batch_.release_all();
	delete released.current;
	delete released.staged;
	delete released.displaced;
	while (retiring_ != nullptr) {
		ParamCollection* const set = std::exchange(retiring_, retiring_->retire_link().next);
		destroy_row_set(*set); // the render plays this song no more
	}
	while (retiring_params_ != nullptr) {
		destroy_row_params(*std::exchange(retiring_params_, retiring_params_->older_retired));
	}
}

std::size_t RowPublishing::params_retiring() const noexcept {
	std::size_t count = 0;
	for (const RowParams* box = retiring_params_; box != nullptr; box = box->older_retired) {
		++count;
	}
	return count;
}

std::size_t RowPublishing::sets_retiring() const noexcept {
	std::size_t count = 0;
	for (ParamCollection* set = retiring_; set != nullptr; set = set->retire_link().next) {
		++count;
	}
	return count;
}

void RowPublishing::reclaim_sets() noexcept {
	if (batch_.current() == nullptr) {
		return;
	}
	// A batch is taken at a block's top: once its take has ended, no block reads a table it displaced.
	const uint32_t taken = taken_serial_.load(std::memory_order_acquire);
	// The boxes go first: a box's expression set retires as its collections are destroyed, and waits for a later batch
	for (RowParams** link = &retiring_params_; *link != nullptr;) {
		RowParams* const box = *link;
		if (taken < box->retire_after) {
			link = &box->older_retired;
			continue;
		}
		*link = box->older_retired;
		destroy_row_params(*box);
	}
	for (ParamCollection** link = &retiring_; *link != nullptr;) {
		ParamCollection* const set = *link;
		if (taken < set->retire_link().after) {
			link = &set->retire_link().next;
			continue;
		}
		*link = set->retire_link().next;
		destroy_row_set(*set);
	}
}

void RowPublishing::point_heard(::Song& song) noexcept {
	// A take's source's list is walked too, which the take reads on the render
	// (InstrumentClip::duplicateModelStackForClipBeingRecordedFrom): the takes are found first, so each list's walk is
	// written once, never cleared for a moment on a list the render walks
	constexpr std::size_t kSourcesHeld = 8;
	std::array<const Clip*, kSourcesHeld> sources{};
	std::size_t source_count = 0;
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		if (clip.beingRecordedFromClip != nullptr && clip.beingRecordedFromClip->type == ClipType::INSTRUMENT) {
			source_count++;
			if (source_count <= kSourcesHeld) {
				sources[source_count - 1] = clip.beingRecordedFromClip;
			}
		}
	});
	const auto take_source = [&](const InstrumentClip& clip) {
		if (source_count == 0) {
			return false;
		}
		if (source_count <= kSourcesHeld) {
			return std::ranges::contains(std::span{sources}.first(source_count), &clip);
		}
		bool found = false; // more takes than held: each clip asks the song
		for_each_instrument_clip(song,
		                         [&](InstrumentClip& take) { found = found || take.beingRecordedFromClip == &clip; });
		return found;
	};
	// Each list's walk as its clip stands now, then its rows pointed: an edit of a list the render plays only as
	// published holds it no more
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		clip.sync_row_list_walk(take_source(clip));
		if (clip.noteRows.render_walks()) {
			clip.heard_rows =
			    nullptr; // the take points its rows: a later table at a freed one's address is pointed again
			return;
		}
		const ClipRows* played = played_rows(clip);
		if (played != clip.heard_rows) {
			point_rows(clip, played);
			clip.heard_rows = played;
		}
	});
}

void RowPublishing::mark_set_changes(::Song& song) {
	const uint32_t changes = ParamCollection::anySetChanges();
	if (changes == sets_seen_) {
		return;
	}
	sets_seen_ = changes;
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		const ClipRows* newest = clip.newest_rows;
		if (clip.noteRows.render_walks() || newest == nullptr) {
			return;
		}
		const std::span<const ClipRows::Entry> entries = newest->entries();
		std::size_t at = 0;
		for (NoteRow& row : clip.noteRows) {
			const std::optional<project::NoteRowId> id = row.heard_row_id();
			if (!id) {
				continue;
			}
			// Rows and entries share an order: the entry is the next one, unless a row came or went since
			const auto it = at < entries.size() && entries[at].id == *id
			                    ? entries.begin() + static_cast<std::ptrdiff_t>(at)
			                    : std::ranges::find(entries, *id, &ClipRows::Entry::id);
			if (it == entries.end()) {
				continue; // a row the table has yet to hold: marked when made
			}
			at = static_cast<std::size_t>(it - entries.begin()) + 1;
			// A MIDI or gate drum row's arp set rides the table too (ClipRows::build)
			ParamCollection* arp = nullptr;
			if (row.drum != nullptr && row.drum->type != DrumType::SOUND) {
				const ParamCollectionSummary* summary = row.params().getArpParamSetSummary();
				arp = summary != nullptr ? summary->paramCollection : nullptr;
			}
			if (it->expression != row.params().getExpressionParamSet() || it->arp != arp) {
				mark(clip_id_of(clip), *id);
			}
		}
	});
}

void RowPublishing::mark(project::ClipId clip, std::optional<project::NoteRowId> row) noexcept {
	if (memory::onRenderTier()) {
		return; // the render writes no row: its write is counted where it is made
	}
	if (all_marked_ || std::ranges::any_of(changed_, [&](const Changed& c) {
		    return c.clip == clip && !c.drums && (c.row == row || !c.row);
	    })) {
		return; // marked already, or its clip whole
	}
	try {
		changed_.push_back({.clip = clip, .row = row});
	} catch (...) {
		all_marked_ = true;
	}
}

void RowPublishing::mark_view(project::ClipId clip) noexcept {
	if (memory::onRenderTier()) {
		// The render's own writes of a clip's view (W4 moves them off it) reach the next batch through
		// model::render_view_writes_total(), not a mark
		return;
	}
	if (all_views_ || std::ranges::contains(views_, clip)) {
		return;
	}
	try {
		views_.push_back(clip);
	} catch (...) {
		all_views_ = true;
	}
}

bool RowPublishing::publish(::Song& song) {
	point_heard(song);
	// A clip that never handed the render a table (one with no rows yet): its first, so its list's edits hold the
	// render no more from the next pass
	for_each_instrument_clip(song, [&](InstrumentClip& clip) {
		if (!clip.render_needs_row_list() && !clip.player().reachable()) {
			mark(clip_id_of(clip), std::nullopt);
		}
	});
	reclaim_sets();
	mark_set_changes(song);
	if (batch_.displaced_held()) {
#ifdef DELUGE_HOST
		retired_while_played_ += tables_still_played(song, *batch_.displaced());
#endif
		batch_.reserve_displaced();
		batch_.retire_displaced();
	}
	if (const RowBatch* played = batch_.current()) {
		modulation::LanePublication::retireDisplaced(played->lanes);
	}
	if (batch_.staged() != nullptr) {
		++held_back_; // the render has yet to take the last batch: these changes wait for the next pass
		return false;
	}
	// Parts held for a song no longer current are never staged with this one's batch
	drop_held_topology_not_of(song);
	modulation::LanePublication::dropHeldNotOf(song);
	drop_held_tracks_not_of(song);
	drop_held_settings_not_of(song);
	if (&song == currentSong) {
		hold_settings(song); // a song not yet current gets its part in the incoming slot, at its arm
	}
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
	if (const uint32_t writes = render_view_writes_total(); writes != render_view_writes_seen_) {
		// The render wrote views since: each clip it wrote rides again, built from the records its writes reached
		for_each_clip(song, [&](Clip& clip) {
			if (clip.render_view_writes() != clip.staged_render_view_writes()) {
				mark_view(project::ClipId{clip.id()});
			}
		});
		render_view_writes_seen_ = writes;
	}
	if (all_views_) {
		views_.clear();
		try {
			for_each_clip(song, [&](Clip& clip) { views_.push_back(project::ClipId{clip.id()}); });
		} catch (...) {
			return false; // still no room: every view waits for the next pass
		}
		all_views_ = false;
	}
	// While another song's incoming snapshot or table waits for its swap in the slots, the rows go alone and the parts
	// stay held for a pass after it
	const bool topology = held_topology_for(song) && topology_slot_free_for(song);
	const bool tracks = held_tracks_for(song) && tracks_slot_free_for(song);
	const bool settings = held_settings_for(song) && settings_slot_free_for(song);
	const bool parts = topology || tracks || settings;
	if (tracks) {
		// A kit whose rows' drums the table changes: its clips' players take their drums with a table of their rows
		try {
			for_each_redrummed_kit_clip(
			    song, [&](InstrumentClip& clip) { changed_.push_back({.clip = clip_id_of(clip), .drums = true}); });
		} catch (...) {
			all_marked_ = true; // no room to note them: the next pass publishes every clip, and the table with them
			return false;
		}
	}
	// The current song's lanes alone: a song not yet current publishes its own at its arm
	const bool lanes = &song == currentSong && modulation::LanePublication::holding();
	if (changed_.empty() && views_.empty() && !parts && !lanes) {
		expects_.clear(); // an edit that changed no row: its clip's events stand
		return false;
	}
	std::ranges::stable_sort(changed_, {}, &Changed::clip);
	auto batch = std::make_unique<RowBatch>();
	batch->song = &song;
	batch->serial = published_ + 1;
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
				else if (!it->drums) {
					all = true;
				}
			}
			first = last;
			InstrumentClip* clip = clip_to_publish(song, id);
			if (clip == nullptr) {
				continue; // gone, or not an instrument clip
			}
			// Shares the newest table's rows, which a take running now may not have made the played one yet
			std::unique_ptr<ClipRows> table = build(*this, *clip, clip->newest_rows, all, rows);
			// The render takes the table's rows into room made here
			(void)clip->player().reserve_rows(static_cast<int32_t>(table->entries().size()));
			batch->entries.push_back(
			    {.clip = clip, .rows = table.get(), .expect = std::ranges::contains(expects_, id)});
			clip->newest_rows = table.release(); // the staged batch's
		}
		batch->views.reserve(views_.size());
		for (const project::ClipId id : views_) {
			if (Clip* clip = song.clipForId(std::to_underlying(id))) {
				// The render's writes first: one it makes after the view is built is newer, and its take keeps it
				const uint32_t render_writes = clip->render_view_writes();
				batch->views.push_back({.clip = clip, .view = view_of(*clip), .render_writes = render_writes});
			} // else gone, or kept unlisted for an undo: its listing gives it its view (ClipArray::insertClipAt)
		}
		batch->seal();
		if (lanes) {
			batch->lanes = modulation::LanePublication::handOver(); // what is held stays held if this throws
		}
		if (!batch->entries.empty() || !batch->views.empty() || parts || !batch->lanes.empty()) {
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
			if (settings) {
				reserve_held_settings();
			}
		}
	} catch (...) {
		// Nothing handed over: the tables go with the batch, and every change waits for the next pass
		for (const RowBatch::Entry& entry : batch->entries) {
			entry.clip->newest_rows = nullptr;
		}
		modulation::LanePublication::giveBack(std::move(batch->lanes), song); // held for the next pass
		return false;
	}
	changed_.clear();
	views_.clear();
	if (batch->entries.empty() && batch->views.empty() && !parts && batch->lanes.empty()) {
		expects_.clear();
		return false;
	}
	for (const RowBatch::View& view : batch->views) {
		view.clip->set_newest_view(view.view);
		view.clip->set_staged_render_view_writes(view.render_writes);
	}
	expects_.clear();
	// The parts first: the render takes them only with the batch that names them
	if (topology) {
		batch->topology_generation = stage_held_topology();
	}
	if (tracks) {
		batch->tracks = stage_held_tracks();
	}
	if (settings) {
		batch->settings = stage_held_settings();
	}
	const RowBatch* staged = batch.get();
	modulation::LanePublication::handedOver(batch->lanes); // a going collection withdraws its lanes from it
	batch_.stage(decltype(batch_)::Owned{batch.release()});
	published_ = staged->serial;
#ifdef DELUGE_HOST
	stale_seen_ += static_cast<uint32_t>(stale_clips(song, staged)); // a write no mark reached
	views_stale_seen_ += static_cast<uint32_t>(stale_views(song));   // a field write no mark reached
#else
	static_cast<void>(staged);
#endif
	return true;
}

void RowPublishing::gone(Clip& clip) {
	const project::ClipId id{clip.id()};
	std::erase_if(changed_, [&](const Changed& c) { return c.clip == id; });
	std::erase(expects_, id);
	std::erase(views_, id);
	const RowBatch* staged = batch_.staged();
	if (staged == nullptr
	    || (std::ranges::none_of(staged->entries, [&](const RowBatch::Entry& e) { return e.clip == &clip; })
	        && std::ranges::none_of(staged->views, [&](const RowBatch::View& v) { return v.clip == &clip; }))) {
		return;
	}
	for (const RowBatch::View& view : staged->views) {
		if (view.clip != &clip) {
			mark_view(project::ClipId{view.clip->id()}); // withdrawn with the batch: carried again at the next pass
		}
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
	const bool settings = staged->settings;
	batch_.reserve_stage();
	batch_.discard_staged(); // a take that won the race left nothing staged: the clip is still alive for it
	if (batch_.current() == staged) {
		return; // taken, its parts with it
	}
	// Withdrawn, out of the render's reach, freed only at a later reclaim: its lanes wait for the next pass
	modulation::LanePublication::giveBack(std::move(const_cast<RowBatch*>(staged)->lanes), *staged->song);
	// Withdrawn: its parts go too, the render never taking them without their batch
	if (topology) {
		discard_staged_topology();
	}
	if (tracks) {
		discard_staged_tracks();
	}
	if (settings) {
		discard_staged_settings();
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
	if (deluge_tier_current() == DELUGE_TIER_INTERACTION) {
		point_heard(song); // a list the render does not walk, at the table it took here
	}
	if (!memory::onRenderTier()) {
		// The interaction tier's: the next pass builds what is let go of again
		if (leaving == nullptr) {
			drop_held_topology();
			drop_held_tracks();
			drop_held_settings();
		}
		else {
			drop_held_topology_naming(leaving);
			drop_held_tracks_naming(leaving);
			if (leaving == &song) {
				drop_held_settings();
			}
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
	point_heard(song);
	reclaim_sets();
}

int32_t RowPublishing::check(::Song& song) const {
	return stale_clips(song, nullptr);
}

int32_t RowPublishing::check_views(::Song& song) const {
	return stale_views(song);
}

int32_t RowPublishing::stale_views(::Song& song) const {
	if (all_views_) {
		return 0; // every view held back for the next pass
	}
	int32_t stale = 0;
	for_each_clip(song, [&](Clip& clip) {
		// A clip the render wrote since its view was staged rides again at the next pass: its own, not stale
		if (!std::ranges::contains(views_, project::ClipId{clip.id()})
		    && clip.render_view_writes() == clip.staged_render_view_writes() && clip.newest_view() != view_of(clip)) {
			++stale;
		}
	});
	return stale;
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
		// A list the render does not walk has its rows pointed at the table it took at the next pass (point_heard())
		const bool pointed = newest_staged || clip.noteRows.render_walks() || clip.heard_rows == rows;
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
			     && (!pointed || newest_staged || row->played_record() == published);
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
	song.project.on_clip_changed(
	    {.changed = [](project::ClipId clip,
		               void* context) { static_cast<::Song*>(context)->live.rows.mark_view(clip); },
		 .context = &song});
}

} // namespace deluge::model
