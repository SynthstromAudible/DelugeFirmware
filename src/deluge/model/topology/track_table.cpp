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
#include "model/topology/track_table.h"

#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/drum_plays.h"
#include "model/topology/reconcile.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_plays.h"
#include "modulation/params/lane_publication.h"
#include "playback/move_section.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/render_domain.h"
#include "processing/players/clip_player.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;
import deluge.base.concurrency.publication;

namespace deluge::model {
namespace {

/// The render's track table: the published one, the incoming one a song swap takes, and the one a swap displaced, for
/// the interaction tier to retire.
deluge::base::concurrency::Publication<TrackTable, AudioEngine::RenderRetire<TrackTable>> g_tracks;
/// [interaction] How deep the InstanceOperations open now are; the host shadow skips a check that lands inside one.
std::atomic<uint32_t> g_depth{0};
/// Open RenderHold::Whole operations: the outermost one off the render is timed as the hold.
std::atomic<uint32_t> g_whole_depth{0};

#ifdef DELUGE_HOST
std::atomic<uint32_t> g_agreed{0};
std::atomic<uint32_t> g_mismatches{0};
std::atomic<uint32_t> g_publishes{0};
std::atomic<uint32_t> g_render_operation_ends{0};
std::atomic<uint32_t> g_held_operations{0};
#endif

} // namespace

const TrackEntry* TrackTable::find(const Output& output) const noexcept {
	std::size_t cursor = 0;
	return find(output, cursor);
}

const TrackEntry* TrackTable::find(const Output& output, std::size_t& cursor) const noexcept {
	for (std::size_t step = 0; step < tracks.size(); step++) {
		const std::size_t at = (cursor + step) % tracks.size();
		if (tracks[at].runtime == &output) {
			cursor = at + 1;
			return &tracks[at];
		}
	}
	return nullptr;
}

std::span<const InstanceView> TrackTable::of(const Output& output) const noexcept {
	const TrackEntry* track = find(output);
	return track != nullptr ? std::span<const InstanceView>{track->views} : std::span<const InstanceView>{};
}

namespace {
/// [interaction] The last stamp a build gave (TrackEntry::plays_stamp).
uint32_t g_last_stamp = 0;

/// [interaction] A stamp no entry holds: never 0, which apply_plays() never skips.
[[nodiscard]] uint32_t new_stamp() noexcept {
	if (++g_last_stamp == 0) {
		++g_last_stamp;
	}
	return g_last_stamp;
}

/// [interaction] @p plays' stamp: @p was's when it holds equal plays, else a new one.
template <class Plays>
[[nodiscard]] uint32_t stamp_of(const Plays& plays, const Plays* was, uint32_t was_stamp) noexcept {
	return was != nullptr && was_stamp != 0 && *was == plays ? was_stamp : new_stamp();
}

/// [interaction] The drums of @p output's kit rows, in its record's order, each with its plays, given to @p visit;
///        nothing for an output with no kit record.
template <class Visit>
void for_each_row(::Song& song, const Output& output, Visit&& visit) {
	const project::Track* record = output.id() ? song.project.topology.track(project::TrackId{*output.id()}) : nullptr;
	if (record == nullptr || !record->device.kit || output.type != OutputType::KIT) {
		return;
	}
	const auto& kit = static_cast<const ::Kit&>(output);
	for (const project::KitRow& row : record->device.kit->rows) {
		if (Drum* drum = kit.drumWithId(std::to_underlying(row.id))) {
			visit(row.id, drum, plays_from_records(*drum));
		}
	}
}

/// [interaction] Whether the plays @p song's records give differ from @p table's, or name other outputs or rows.
[[nodiscard]] [[gnu::noinline]] PLACE_SDRAM_TEXT bool plays_differ(::Song& song, const TrackTable& table) {
	auto track = table.tracks.begin();
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next, ++track) {
		if (track == table.tracks.end() || track->runtime != output
		    || !(plays_from_records(song, *output) == track->plays)) {
			return true;
		}
		std::size_t at = 0;
		bool differ = false;
		for_each_row(song, *output, [&](project::KitRowId, Drum* drum, const DrumPlays& plays) {
			differ = differ || at >= track->rows.size() || track->rows[at] != drum || !(track->row_plays[at] == plays);
			++at;
		});
		if (differ || at != track->rows.size()) {
			return true;
		}
	}
	return track != table.tracks.end();
}

/// [interaction] @p song's table, from its records and lists. Thread-mode work, in SDRAM: the render never builds one.
/// @throws The allocator's exception when there is no room.
[[nodiscard]] [[gnu::noinline]] PLACE_SDRAM_TEXT std::unique_ptr<TrackTable> build_table(::Song& song) {
	// Every clip either list holds, by id, so each instance's clip is found once per publish
	std::vector<std::pair<uint32_t, Clip*>> clips;
	clips.reserve(song.live.clips.session_clips.size() + song.live.clips.arrangement_only_clips.size());
	for (const ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (Clip* clip : *list) {
			clips.emplace_back(clip->id(), clip);
		}
	}
	std::ranges::sort(clips, {}, &std::pair<uint32_t, Clip*>::first);
	const auto clip_for = [&](project::ClipId id) -> Clip* {
		const auto at = std::ranges::lower_bound(clips, std::to_underlying(id), {}, &std::pair<uint32_t, Clip*>::first);
		return at != clips.end() && at->first == std::to_underlying(id) ? at->second : nullptr;
	};

	// The plays an object already plays keep their stamp, so the take skips it (apply_plays())
	const TrackTable* const was = newest_tracks(song);
	auto table = std::make_unique<TrackTable>();
	table->song = &song;
	note_plays_built(song); // the plays below read every record written so far
	table->tracks.reserve(static_cast<std::size_t>(song.getNumOutputs()));
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const project::TrackId id{output->id().value_or(0)};
		TrackEntry& track = table->tracks.emplace_back(TrackEntry{.id = id, .runtime = output});
		track.plays = plays_from_records(song, *output);
		const TrackEntry* const prior = was != nullptr ? was->find(*output) : nullptr;
		track.plays_stamp = stamp_of(track.plays, prior != nullptr ? &prior->plays : nullptr,
		                             prior != nullptr ? prior->plays_stamp : 0);
		const project::Track* record = output->id() ? song.project.topology.track(id) : nullptr;
		if (record == nullptr) {
			continue; // an output the records do not hold yet holds no instance
		}
		if (record->device.kit && output->type == OutputType::KIT) {
			const std::size_t rows = record->device.kit->rows.size();
			track.rows.reserve(rows);
			track.row_ids.reserve(rows);
			track.row_plays.reserve(rows);
			track.row_stamps.reserve(rows);
			for_each_row(song, *output, [&](project::KitRowId row, Drum* drum, DrumPlays plays) {
				// The prior table's entry for the drum: at the same place unless rows moved
				const DrumPlays* prior_plays = nullptr;
				uint32_t prior_stamp = 0;
				if (prior != nullptr) {
					const std::size_t at = track.rows.size();
					const auto found = at < prior->rows.size() && prior->rows[at] == drum
					                       ? prior->rows.begin() + static_cast<std::ptrdiff_t>(at)
					                       : std::ranges::find(prior->rows, drum);
					if (found != prior->rows.end()) {
						const auto index = static_cast<std::size_t>(found - prior->rows.begin());
						prior_plays = &prior->row_plays[index];
						prior_stamp = index < prior->row_stamps.size() ? prior->row_stamps[index] : 0;
					}
				}
				track.row_stamps.push_back(stamp_of(plays, prior_plays, prior_stamp));
				track.rows.push_back(drum);
				track.row_ids.push_back(row);
				track.row_plays.push_back(std::move(plays));
			});
		}
		track.views.reserve(record->instances.size());
		for (const project::Instance& instance : record->instances) {
			track.views.push_back(
			    InstanceView{.id = instance.id,
				             .clip = std::to_underlying(instance.clip) != 0 ? clip_for(instance.clip) : nullptr,
				             .pos = instance.pos,
				             .length = instance.length});
		}
	}
	return table;
}

/// [interaction] Retires the table a swap moved out, if any.
void retire_swapped_out() {
	if (!g_tracks.displaced_held()) {
		return;
	}
	g_tracks.reserve_displaced();
	g_tracks.retire_displaced();
}
} // namespace

namespace {
/// [interaction] with the render held off, just after a table of @p song is published outside a batch (a direct
/// publish, a swap's promote): each kit clip's row players find their drums in it. A clip's rows taken before it (at
/// the incoming song's settle, or under the table it replaces) found their drums in the table then.
void retake_kit_drums(const ::Song& song) noexcept {
	const TrackTable* table = published_tracks();
	if (table == nullptr || table->song != &song) {
		return;
	}
	for (const ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (Clip* clip : *clips) {
			if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr
			    && clip->output->type == OutputType::KIT) {
				static_cast<InstrumentClip*>(clip)->player().take_drums(table->find(*clip->output));
			}
		}
	}
}
} // namespace

void publish_tracks(::Song& song) noexcept {
	// Room on the retire list and the table first, with the render running; on a failure the table is withdrawn, so
	// readers read the records rather than a table that is no longer theirs
	try {
		AudioEngine::reclaimRetired(); // the tables earlier publishes retired, freed once the render is past them
		retire_swapped_out();
		std::unique_ptr<TrackTable> table = build_table(song);
		g_tracks.reserve_publish(table.get());
		AudioExcludedSection section; // the render reads the slot: swap it with the render held off
		g_tracks.publish(std::move(table));
		apply_plays(*g_tracks.current()); // the render plays the table it reads from its next block
		retake_kit_drums(song);
#ifdef DELUGE_HOST
		g_publishes.fetch_add(1, std::memory_order_relaxed);
#endif
	} catch (...) {
		AudioExcludedSection section;
		// The old table cannot go on the retire list without room: it is let go of, not freed
		(void)g_tracks.withdraw_unretired();
	}
}

namespace {
/// [interaction] The table the pass rebuilt, waiting for its batch.
std::unique_ptr<TrackTable> held_table;
/// Whether a table is held: set before the held table, cleared after it is staged or let go, so the render, which
/// reads it, never sees neither it nor the staged one while a table newer than the published one waits.
std::atomic<bool> table_held{false};
} // namespace

void stage_tracks(::Song& song) noexcept {
	try {
		std::unique_ptr<TrackTable> table = build_table(song);
		table_held.store(true, std::memory_order_release);
		held_table = std::move(table);
	} catch (...) {
		// No room to build one: withdrawn, as a publish out of memory leaves it, after any batch whose table would
		// otherwise be taken over the withdrawal
		song.live.rows.settle_staged(song);
		publish_tracks(song);
	}
}

void stage_changed_tracks(::Song& song) noexcept {
	const TrackTable* newest = newest_tracks(song);
	note_plays_built(song); // the compare below reads every record written so far
	if (newest == nullptr || plays_differ(song, *newest)) {
		stage_tracks(song);
	}
}

bool held_tracks_for(const ::Song& song) noexcept {
	return held_table != nullptr && held_table->song == &song;
}

bool tracks_slot_free_for(const ::Song& song) noexcept {
	const TrackTable* staged = g_tracks.staged();
	return staged == nullptr || staged->song == &song;
}

void reserve_held_tracks() {
	if (held_table != nullptr) {
		AudioEngine::reclaimRetired(); // the tables earlier batches displaced, freed once the render is past them
		g_tracks.reserve_stage();
	}
}

bool stage_held_tracks() noexcept {
	if (held_table == nullptr) {
		return false;
	}
	g_tracks.stage(decltype(g_tracks)::Owned{held_table.release()});
	table_held.store(false, std::memory_order_release);
	return true;
}

void take_staged_tracks(const ::Song& song) noexcept {
	if (!g_tracks.take_staged([&](const TrackTable& in) { return in.song == &song; })) {
		note_batch_part_declined();
		note_topology_change(); // the next pass builds the table again
		return;
	}
	apply_plays(*g_tracks.current());
}

void discard_staged_tracks() {
	g_tracks.reserve_stage();
	g_tracks.discard_staged();
	note_topology_change(); // withdrawn with its batch: the next pass builds it again
}

void drop_held_tracks() noexcept {
	if (held_table != nullptr) {
		held_table.reset();
		table_held.store(false, std::memory_order_release);
		note_topology_change();
	}
}

void drop_held_tracks_not_of(const ::Song& song) noexcept {
	if (held_table != nullptr && held_table->song != &song) {
		drop_held_tracks();
	}
}

void drop_held_tracks_naming(const void* object) noexcept {
	if (held_table == nullptr) {
		return;
	}
	const bool names =
	    held_table->song == object || std::ranges::any_of(held_table->tracks, [&](const TrackEntry& track) {
		    return track.runtime == object || std::ranges::contains(track.rows, object)
		           || std::ranges::any_of(track.views, [&](const InstanceView& view) { return view.clip == object; });
	    });
	if (names) {
		drop_held_tracks();
	}
}

bool tracks_behind_newest() noexcept {
	return table_held.load(std::memory_order_acquire) || g_tracks.staged() != nullptr;
}

const TrackTable* newest_tracks(const ::Song& song) noexcept {
	if (held_tracks_for(song)) {
		return held_table.get();
	}
	if (const TrackTable* staged = g_tracks.staged(); staged != nullptr && staged->song == &song) {
		return staged;
	}
	const TrackTable* table = published_tracks();
	return table != nullptr && table->song == &song ? table : nullptr;
}

bool publish_incoming_tracks(::Song& song) {
	std::unique_ptr<TrackTable> table = build_table(song);
	// The render reaches none of the incoming song's objects yet: they play their plays from here, whether or not the
	// swap's promote takes the table
	apply_plays(*table);
	g_tracks.reserve_stage();
	g_tracks.stage(std::move(table));
	return true;
}

void discard_incoming_tracks() {
	g_tracks.reserve_stage();
	g_tracks.discard_staged();
}

void promote_incoming_tracks(const ::Song& song) noexcept {
	// Not taken (none for @p song, or the last swap's table not yet retired): readers read the records, and the render
	// the plays the incoming publish applied, until the next publish
	if (g_tracks.take_staged([&](const TrackTable& in) { return in.song == &song; })) {
		apply_plays(*g_tracks.current());
		retake_kit_drums(song);
	}
}

#ifdef DELUGE_HOST
bool incoming_tracks_held() noexcept {
	return g_tracks.staged() != nullptr;
}

bool swapped_out_tracks_held() noexcept {
	return g_tracks.displaced_held();
}

uint32_t render_operation_ends() noexcept {
	return g_render_operation_ends.load(std::memory_order_relaxed);
}

uint32_t tracks_direct_swaps() noexcept {
	return g_publishes.load(std::memory_order_relaxed);
}

uint32_t held_record_operations() noexcept {
	return g_held_operations.load(std::memory_order_relaxed);
}
#endif

void retire_swapped_out_tracks() {
	retire_swapped_out();
}

bool published_tracks_name(const Drum* drum) noexcept {
	const TrackTable* table = published_tracks();
	return table != nullptr && std::ranges::any_of(table->tracks, [&](const TrackEntry& track) {
		       return std::ranges::contains(track.rows, drum);
	       });
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_kit_rows_missing{0};
} // namespace

uint32_t kit_rows_missing() noexcept {
	return g_kit_rows_missing.load(std::memory_order_relaxed);
}
#endif

std::span<Drum* const> published_rows(const ::Song& song, const ::Kit& kit) noexcept {
	if (const TrackTable* table = tracks_table_of(song)) {
		if (const TrackEntry* track = table->find(kit); track != nullptr) {
			return track->rows;
		}
	}
#ifdef DELUGE_HOST
	g_kit_rows_missing.fetch_add(1, std::memory_order_relaxed);
#endif
	return {};
}

std::span<Drum* const> kit_rows_of(const ::Song& song, const ::Kit& kit, std::vector<Drum*>& scratch) {
	if (memory::onRenderTier()) {
		return published_rows(song, kit);
	}
	// The table's rows, when they are the whole kit: a kit the table does not hold yet, or holds behind its pool, reads
	// its own rows and pool
	if (const TrackTable* table = tracks_table_of(song)) {
		if (const TrackEntry* track = table->find(kit); track != nullptr && track->rows.size() == kit.pool().size()) {
			return track->rows;
		}
	}
	scratch.clear();
	for (Drum* drum : kit.drums()) {
		scratch.push_back(drum);
	}
	return scratch;
}

void clear_published_tracks() noexcept {
	try {
		g_tracks.reserve_publish(nullptr);
		AudioExcludedSection section;
		g_tracks.publish(nullptr);
	} catch (...) {
		AudioExcludedSection section;
		(void)g_tracks.withdraw_unretired(); // let go of, not freed: no room to retire it
	}
}

const TrackTable* published_tracks() noexcept {
	return g_tracks.current();
}

Drum* TrackEntry::drum_of(project::KitRowId row) const noexcept {
	const auto at = std::ranges::find(row_ids, row);
	return at != row_ids.end() ? rows[static_cast<std::size_t>(at - row_ids.begin())] : nullptr;
}

const TrackTable* tracks_table_of(const ::Song& song) noexcept {
	if (!memory::onRenderTier()) {
		return newest_tracks(song); // the interaction tier owns the store: it reads its newest table
	}
	const TrackTable* table = published_tracks();
	return table != nullptr && table->song == &song ? table : nullptr;
}

#ifdef DELUGE_HOST
RecordOperation::RecordOperation(::Song* song, RenderHold hold, const char* file, uint32_t line)
    : song_{song}, file_{file}, line_{line} {
	begin(hold);
}
#else
RecordOperation::RecordOperation(::Song* song, RenderHold hold) : song_{song} {
	begin(hold);
}
#endif

void RecordOperation::begin(RenderHold hold) {
	bool outermost_held = false;
	if (hold == RenderHold::Whole) {
#ifdef DELUGE_HOST
		// It takes the render's hold where nothing held it before: an Edit, or one inside an unheld operation
		if (deluge_audio_excluded_depth() == 0 && !memory::onRenderTier()) {
			g_held_operations.fetch_add(1, std::memory_order_relaxed);
		}
#endif
		section_.emplace();
		outermost_held = g_whole_depth.fetch_add(1, std::memory_order_relaxed) == 0;
	}
	g_depth.fetch_add(1, std::memory_order_relaxed);
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	// A hold, timed inside it, so the span counts no render block run as it lifts: an operation that holds nothing of
	// its own is no hold, and one inside it that holds is timed as one
	if (outermost_held && !memory::onRenderTier()) {
		timed_ = true;
		startUs_ = playback::MaskedSpan::nowUs();
	}
#else
	(void)outermost_held;
#endif
}

RecordOperation::~RecordOperation() {
	if (section_) {
		g_whole_depth.fetch_sub(1, std::memory_order_relaxed);
	}
	if (g_depth.load(std::memory_order_relaxed) == 1 && song_ != nullptr) {
		// The runtime follows the records before anyone reads them
		reconcile(*song_);
	}
	// What the render reads is the current song's: a write to a song not yet current (a load) publishes nothing. A
	// change to the lists is refreshed into the records and published with the table before the render resumes, unless
	// a whole operation (an Edit, an undo, a take) is open: its end publishes them, its model whole again.
	const bool outermost = g_depth.fetch_sub(1, std::memory_order_relaxed) == 1;
	if (outermost && song_ != nullptr && song_ == currentSong) {
		if (memory::onRenderTier()) {
			// The render builds nothing: the next pass's refresh rebuilds the snapshot and table
			note_topology_change();
#ifdef DELUGE_HOST
			g_render_operation_ends.fetch_add(1, std::memory_order_relaxed);
#endif
			return;
		}
		// Held for the pass's batch, which the render takes whole; readers off the render read them at once
		if (deluge_tier_current() == DELUGE_TIER_INTERACTION && !modulation::laneOperationOpen()) {
			try {
				bridge::stage_topology_at_operation_end(*song_);
			} catch (...) {
				// No room to refresh: the change stays noted for the next publish point
			}
		}
		stage_tracks(*song_);
	}
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	if (timed_) {
		const auto us = static_cast<uint32_t>(playback::MaskedSpan::nowUs() - startUs_);
#ifdef DELUGE_HOST
		playback::MaskedSpan::record("record-op", us, file_, line_);
#else
		playback::MaskedSpan::record("record-op", us);
#endif
	}
#endif
}

#ifdef DELUGE_HOST
namespace {

/// Whether @p track holds @p output's rows and their ids as its records name them, and each row of the kit's clips
/// plays the drum its link names (none where the link is cleared; a row on a drum with no id holds no link). True for
/// any other output.
[[nodiscard]] bool kit_agrees(const ::Song& song, const Output& output, const project::Track* record,
                              const TrackEntry& track) {
	if (output.type != OutputType::KIT) {
		return track.rows.empty();
	}
	const auto& kit = static_cast<const ::Kit&>(output);
	std::size_t at = 0;
	if (record != nullptr && record->device.kit) {
		for (const project::KitRow& row : record->device.kit->rows) {
			const Drum* drum = kit.drumWithId(std::to_underlying(row.id));
			if (drum == nullptr) {
				continue; // a row whose drum is not built yet: the table holds none for it either
			}
			if (at >= track.rows.size() || track.rows[at] != drum || track.row_ids[at] != row.id) {
				return false;
			}
			++at;
		}
	}
	if (at != track.rows.size() || track.row_ids.size() != track.rows.size()) {
		return false;
	}
	// Every drum the pool holds is a record row's (the reconciler takes a drum whose row is gone out of it)
	if (record != nullptr && record->device.kit) {
		const auto& rows = record->device.kit->rows;
		const auto built = std::ranges::count_if(rows, [&](const project::KitRow& row) { return kit.drum(row.id); });
		if (static_cast<std::size_t>(built) != kit.pool().size()) {
			return false;
		}
	}
	for (const ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (const Clip* clip : *clips) {
			if (clip->output != &output || clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			for (const NoteRow& row : static_cast<const InstrumentClip*>(clip)->noteRows) {
				const std::optional<project::KitRowId> link = row.doc_kit_row();
				const Drum* named = link ? kit.drumWithId(std::to_underlying(*link)) : nullptr;
				if (link ? row.drum != named : row.drum != nullptr && row.drum->id().has_value()) {
					return false;
				}
			}
		}
	}
	return true;
}

/// Whether @p kit, holding its rows itself, holds exactly its pool's drums, one row each.
[[nodiscard]] bool own_rows_agree(const ::Kit& kit) {
	const auto& rows = kit.own_rows().rows;
	return rows.size() == kit.pool().size()
	       && std::ranges::all_of(rows, [&](const project::KitRow& row) { return kit.drum(row.id) != nullptr; });
}

} // namespace

bool track_table_agrees(const ::Song& song) noexcept {
	const TrackTable* table = tracks_table_of(song);
	if (table == nullptr) {
		return true;
	}
	// Each output's track against its records, clips compared by pointer to the clip each record names; an output the
	// table has no track for must hold none. A track for an output since taken off the list is not a difference: no
	// reader asks the table for it, and its retire, or the next refresh, republishes.
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const project::Track* record =
		    output->id() ? song.project.topology.track(project::TrackId{*output->id()}) : nullptr;
		const std::size_t held = record != nullptr ? record->instances.size() : 0;
		const TrackEntry* track = table->find(*output);
		if (track == nullptr) {
			if (held != 0) {
				return false;
			}
			continue;
		}
		if (track->views.size() != held) {
			return false;
		}
		if (!kit_agrees(song, *output, record, *track)) {
			return false;
		}
		if (output->type == OutputType::KIT && (record == nullptr || !record->device.kit)
		    && !own_rows_agree(static_cast<const ::Kit&>(*output))) {
			return false;
		}
		for (std::size_t i = 0; i < held; i++) {
			const InstanceView& view = track->views[i];
			const project::Instance& instance = record->instances[i];
			const Clip* named = std::to_underlying(instance.clip) != 0 ? clip_named(song, instance.clip) : nullptr;
			if (view.id != instance.id || view.clip != named || view.pos != instance.pos
			    || view.length != instance.length) {
				return false;
			}
		}
	}
	// A hibernating kit holds its rows itself
	for (const Output* output : song.live.parked.parked()) {
		if (output->type == OutputType::KIT && !own_rows_agree(static_cast<const ::Kit&>(*output))) {
			return false;
		}
	}
	return true;
}

void check_track_shadow(const ::Song& song) noexcept {
	if (tracks_table_of(song) == nullptr || g_depth.load(std::memory_order_relaxed) != 0) {
		return;
	}
	if (memory::onRenderTier() && tracks_behind_newest()) {
		return; // the render reads the table its last batch carried: a newer one waits, checked off the render
	}
	(track_table_agrees(song) ? g_agreed : g_mismatches).fetch_add(1, std::memory_order_relaxed);
}

TrackShadowCounts track_shadow_counts() noexcept {
	return {.agreed = g_agreed.load(std::memory_order_relaxed),
	        .mismatches = g_mismatches.load(std::memory_order_relaxed),
	        .publishes = g_publishes.load(std::memory_order_relaxed)};
}
#endif

} // namespace deluge::model

#ifdef DELUGE_HOST
/// @brief [task] Checks whose published track table differed from the instances, for the golden harness's exit
/// check.
extern "C" uint32_t deluge_track_table_mismatches(void) {
	return deluge::model::track_shadow_counts().mismatches;
}
#endif
