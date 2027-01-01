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

#include "processing/players/clip_player.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/topology/track_table.h"
#include "playback/playback_handler.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/row_player.h"
#include "project/doc_note_row.h"
#include "project/topology/ids.h"
#include "util/render_model_writes.h"

namespace deluge::players {

#ifdef DELUGE_HOST
uint32_t rowPlayerRoomMisses = 0;
uint32_t unobservedRowReads = 0;
#endif

bool ClipPlayer::reserve_rows(int32_t rows) noexcept {
	if (rows <= row_capacity()) {
		return false;
	}
	// The render may be walking the players: they move as the room grows
	AudioExcludedSection section;
	try {
		rows_.reserve(static_cast<std::size_t>(rows));
	} catch (...) {
		return false; // out of memory: a row past the room plays nothing, counted where it is missed
	}
	return true;
}

void ClipPlayer::take_rows(::Song& song, const model::ClipRows* rows, const model::TrackEntry* tracks) noexcept {
	const std::span<const model::ClipRows::Entry> entries =
	    rows != nullptr ? rows->entries() : std::span<const model::ClipRows::Entry>{};
	kit_ = clip_.output != nullptr && clip_.output->type == OutputType::KIT;
	std::size_t taken = 0;
	for (const model::ClipRows::Entry& entry : entries) {
		const std::size_t i = taken;
		// The row's player where it stood (usually here), moved here; else a fresh one
		std::size_t found = rows_.size();
		for (std::size_t j = i; j < rows_.size(); ++j) {
			if (rows_[j].id == entry.id) {
				found = j;
				break;
			}
		}
		if (found < rows_.size()) {
			std::swap(rows_[i], rows_[found]);
		}
		else if (rows_.size() < rows_.capacity()) {
			// The player here may be a row found further on: it moves to the end, where the search still finds it
			if (i < rows_.size()) {
				rows_.push_back(rows_[i]);
			}
			else {
				rows_.emplace_back();
			}
			rows_[i].reset(entry.id);
		}
		else if (i < rows_.size()) {
			stop_dropped(song, rows_[i]);
			rows_[i].reset(entry.id); // no room for both: the player here goes
		}
		else {
#ifdef DELUGE_HOST
			rowPlayerRoomMisses += static_cast<uint32_t>(entries.size() - i);
#endif
			break;
		}
		RowPlayer& player = rows_[i];
		player.record = entry.record.get();
		player.index = i;
		player.pending = false;
		player.made_after = nullptr;
		player.drum = tracks != nullptr && player.record->kit_row ? tracks->drum_of(*player.record->kit_row) : nullptr;
		player.expression = entry.expression;
		// A box whose row was deleted since its table was built holds nothing: no set of it is played
		player.params =
		    entry.params != nullptr && entry.params->manager.containsAnyParamCollectionsIncludingExpression()
		        ? entry.params
		        : nullptr;
		player.arp = entry.arp;
		if (std::exchange(player.missed_steps, false)) {
			reseek_row(player); // a seek or step passed it over while pending: it stands where the clip does
		}
		++taken;
	}
	// The rows after are gone from the table, but a pending row made since the table was built
	std::size_t kept = taken;
	for (std::size_t j = taken; j < rows_.size(); ++j) {
		if (rows_[j].pending && rows_[j].made_after == rows) {
			if (j != kept) {
				rows_[kept] = rows_[j];
			}
			++kept;
		}
		else {
			stop_dropped(song, rows_[j]); // the row is gone: its note must not stick
		}
	}
	rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(kept), rows_.end());
}

void ClipPlayer::take_drums(const model::TrackEntry* tracks) noexcept {
	for (RowPlayer& player : rows_) {
		if (player.record != nullptr && !player.pending) {
			player.drum =
			    tracks != nullptr && player.record->kit_row ? tracks->drum_of(*player.record->kit_row) : nullptr;
		}
	}
}

std::size_t ClipPlayer::place_of(const NoteRow& row) const noexcept {
	const NoteRowVector& rows = clip_.noteRows;
	const NoteRow* first = rows.size() != 0 ? std::to_address(rows.begin()) : nullptr;
	return first != nullptr && &row >= first && &row < first + rows.size() ? static_cast<std::size_t>(&row - first)
	                                                                       : rows_.size();
}

RowPlayer* ClipPlayer::find(const NoteRow& row) noexcept {
	return const_cast<RowPlayer*>(std::as_const(*this).find(row));
}

const RowPlayer* ClipPlayer::find(const NoteRow& row) const noexcept {
#ifdef DELUGE_HOST
	if (!memory::onRenderTier() && deluge_audio_excluded_depth() == 0 && reachable()) {
		note_unheld_row_play_read(); // the render may be rewriting the players: an unheld reader reads the observation
	}
#endif
	const std::optional<project::NoteRowId> id = row.heard_row_id();
	if (!id) {
		return nullptr;
	}
	// A row made or dropped above this one moves it by one
	const std::size_t at = place_of(row);
	for (const std::size_t hint : {at, at + 1, at - 1}) {
		if (hint < rows_.size() && rows_[hint].id == *id) {
			return &rows_[hint];
		}
	}
	return row_player(*id);
}

void ClipPlayer::drop_row_sets(const NoteRow& row) noexcept {
	if (RowPlayer* player = claim(row)) {
		player->drum = nullptr;
		player->params = nullptr;
		player->expression = nullptr;
		player->arp = nullptr;
	}
}

RowPlayer* ClipPlayer::claim(const NoteRow& row) noexcept {
	if (memory::onRenderTier()) {
		return find(row);
	}
	if (reachable() && deluge_audio_excluded_depth() == 0) {
#ifdef DELUGE_HOST
		note_unheld_row_play_write();
#endif
		return nullptr; // the render may be rewriting the players: a write unheld goes nowhere
	}
	if (RowPlayer* player = find(row)) {
		return player;
	}
	const std::optional<project::NoteRowId> id = row.heard_row_id();
	if (!id) {
		return nullptr; // unbound
	}
	if (rows_.size() == rows_.capacity()) {
#ifdef DELUGE_HOST
		rowPlayerRoomMisses++;
#endif
		return nullptr;
	}
	RowPlayer& made = rows_.emplace_back();
	made.reset(*id);
	made.pending = true;
	made.made_after = clip_.newest_rows;
	return &made;
}

void ClipPlayer::copy_rows_from(const ClipPlayer& source) noexcept {
	const AudioExcludedSection section; // the render may be playing the source's players
	const NoteRowVector& rows = clip_.noteRows;
	const NoteRowVector& from = source.clip_.noteRows;
	for (std::size_t i = 0; i < rows.size() && i < from.size(); ++i) {
		const RowPlayer* had = source.find(from[i]);
		RowPlayer* player = had != nullptr ? claim(rows[i]) : nullptr;
		if (player != nullptr) {
			player->copy_play_state(*had);
		}
	}
	ticks_til_next_row_event_ = source.ticks_til_next_row_event_;
	rows_ticks_behind_ = source.rows_ticks_behind_;
	probability_ = source.probability_;
}

void ClipPlayer::observe() const noexcept {
	if (clip_.output != nullptr && clip_.output->type != OutputType::AUDIO) {
		static_cast<Instrument*>(clip_.output)->active_sets().observe(*this);
	}
}

bool ClipPlayer::reachable() const noexcept {
	// The render reads only the table it took: the newest one handed over is the interaction tier's
	return clip_.played_rows.load(std::memory_order_relaxed) != nullptr
	       || (!memory::onRenderTier() && clip_.newest_rows != nullptr);
}

RowPlayer* ClipPlayer::row_player(project::NoteRowId id) noexcept {
	return const_cast<RowPlayer*>(std::as_const(*this).row_player(id));
}

const RowPlayer* ClipPlayer::row_player(project::NoteRowId id) const noexcept {
	const auto it = std::ranges::find(rows_, id, &RowPlayer::id);
	return it != rows_.end() ? &*it : nullptr;
}

RowPlayer* ClipPlayer::row_player_of(const Drum& drum) noexcept {
#ifdef DELUGE_HOST
	if (!memory::onRenderTier() && deluge_audio_excluded_depth() == 0 && reachable()) {
		note_unheld_row_play_read(); // the render may be rewriting the players, as for find()
	}
#endif
	std::uint16_t& hint = const_cast<Drum&>(drum).rowPlayerHint;
	const std::size_t at = std::atomic_ref{hint}.load(std::memory_order_relaxed);
	if (at < rows_.size() && rows_[at].drum == &drum) {
		return &rows_[at];
	}
	for (std::size_t i = 0; i < rows_.size(); ++i) {
		if (rows_[i].drum == &drum) {
			std::atomic_ref{hint}.store(static_cast<std::uint16_t>(i), std::memory_order_relaxed);
			return &rows_[i];
		}
	}
	return nullptr;
}

void RowPlayer::reset(project::NoteRowId row) noexcept {
	*this = RowPlayer{};
	id = row;
}

void RowPlayer::copy_play_state(const RowPlayer& other) noexcept {
	pos_ = other.pos();
	repeat_count_ = other.repeat_count();
	reversed_ = other.reversed();
	sounding_ = other.sounding();
	ignore_note_ons_before_ = other.ignore_note_ons_before();
}

namespace {
#ifdef DELUGE_HOST
std::atomic<uint32_t> unheld_writes{0};
std::atomic<uint32_t> unheld_reads{0};
#endif
} // namespace

#ifdef DELUGE_HOST
void note_unheld_row_play_write() noexcept {
	unheld_writes.fetch_add(1, std::memory_order_relaxed);
}

void note_unheld_row_play_read() noexcept {
	unheld_reads.fetch_add(1, std::memory_order_relaxed);
}
#endif

uint32_t rowPlayReadsUnheld() noexcept {
#ifdef DELUGE_HOST
	return unheld_reads.load(std::memory_order_relaxed);
#else
	return 0;
#endif
}

uint32_t rowPlayWritesUnheld() noexcept {
#ifdef DELUGE_HOST
	return unheld_writes.load(std::memory_order_relaxed);
#else
	return 0;
#endif
}

bool render_walks_rows(const InstrumentClip& clip) {
	const bool walks = clip.beingRecordedFromClip != nullptr
	                   || (clip.isArrangementOnlyClip() && playbackHandler.recording == RecordingMode::ARRANGEMENT);
#ifdef DELUGE_HOST
	if (walks && !clip.noteRows.edits_hold() && memory::onRenderTier()) {
		render_row_list_read(); // a walk of a list whose edits no longer hold the render (sync_row_list_walk())
	}
#endif
	return walks;
}

RowPlayer* row_player_of(InstrumentClip& clip, const NoteRow& row) noexcept {
	return clip.player().find(row);
}

const RowPlayer* row_player_of(const InstrumentClip& clip, const NoteRow& row) noexcept {
	return clip.player().find(row);
}

namespace {
/// Whether a reader off the render must read the observation: the render may be writing the players.
bool reads_observed(const InstrumentClip& clip) {
	return !memory::onRenderTier() && deluge_audio_excluded_depth() == 0 && clip.player().reachable();
}
} // namespace

namespace {
/// @p row's player's view, read where nothing else may be writing it: the caller is the render, or holds it off.
RowPlayView view_of(const InstrumentClip& clip, const NoteRow& row) noexcept {
	const RowPlayer* player = clip.player().find(row);
	return player != nullptr ? player->view() : RowPlayView{};
}

/// The instrument's sets playing @p clip, or null: a reader off the render finds its rows' state observed there.
ActiveClipSets* observing_sets(const InstrumentClip& clip) noexcept {
	if (clip.output == nullptr || clip.output->type == OutputType::AUDIO) {
		return nullptr;
	}
	ActiveClipSets& sets = static_cast<Instrument*>(clip.output)->active_sets();
	return sets.clip() == &clip ? &sets : nullptr;
}
} // namespace

RowPlayView row_play_view(const InstrumentClip& clip, const NoteRow& row) noexcept {
	if (!reads_observed(clip)) {
		return view_of(clip, row);
	}
	// The render may be rewriting the players: the observation, keyed by the row's id, or the players held
	if (ActiveClipSets* sets = observing_sets(clip)) {
		const std::optional<project::NoteRowId> id = row.heard_row_id();
		if (!id) {
			return {};
		}
		if (const std::optional<RowPlayView> view = sets->observed(clip, *id)) {
			return *view;
		}
#ifdef DELUGE_HOST
		unobservedRowReads++;
#endif
	}
	const AudioExcludedSection section; // a clip its instrument does not play, or a row past those observed
	return view_of(clip, row);
}

uint32_t row_ignore_note_ons_before(const InstrumentClip& clip, const NoteRow& row) noexcept {
	std::optional<AudioExcludedSection> section;
	if (reads_observed(clip)) {
		section.emplace(); // the render may be rewriting the players
	}
	const RowPlayer* player = clip.player().find(row);
	return player != nullptr ? player->ignore_note_ons_before() : 0;
}

int32_t rows_ticks_behind_view(const InstrumentClip& clip) noexcept {
	if (!reads_observed(clip)) {
		return clip.player().rows_ticks_behind();
	}
	if (ActiveClipSets* sets = observing_sets(clip)) {
		if (const std::optional<int32_t> behind = sets->observed_rows_ticks_behind(clip)) {
			return *behind;
		}
	}
	const AudioExcludedSection section;
	return clip.player().rows_ticks_behind();
}

RowPlayer* row_player_to_write(InstrumentClip& clip, const NoteRow& row) noexcept {
	return clip.player().claim(row);
}

} // namespace deluge::players

extern "C" uint32_t deluge_row_play_writes_unheld(void) {
	return deluge::players::rowPlayWritesUnheld();
}

extern "C" uint32_t deluge_row_play_reads_unheld(void) {
	return deluge::players::rowPlayReadsUnheld();
}
