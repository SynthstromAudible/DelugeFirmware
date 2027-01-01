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
// Row publication's take of a staged batch and what it reaches: the render runs it, so it stays in SRAM (the
// interaction tier also runs it with the render held off). Publishing (row_publication.cpp) runs from SDRAM
// (sdram_sources.txt).

#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/note/row_publication.h"
#include "model/song/settings_publication.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "modulation/params/param_collection.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/clip_player.h"
#include "project/doc_note_row.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::model {

void destroy_row_set(ParamCollection& set) noexcept {
	set.~ParamCollection();
	delugeDealloc(&set);
}

void destroy_row_params(RowParams& box) noexcept {
	box.~RowParams(); // the manager's destructor destroys its collections
	memory::dealloc(&box);
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_retired_row_params{0};
std::atomic<uint32_t> g_row_params_swap_fallbacks{0};
} // namespace

uint32_t retired_row_params() noexcept {
	return g_retired_row_params.load(std::memory_order_relaxed);
}

uint32_t row_params_swap_fallbacks() noexcept {
	return g_row_params_swap_fallbacks.load(std::memory_order_relaxed);
}

void note_row_params_swap_fallback() noexcept {
	g_row_params_swap_fallbacks.fetch_add(1, std::memory_order_relaxed);
}
#endif

void RowPublishing::retire_params(RowParams& box) noexcept {
#ifdef DELUGE_HOST
	g_retired_row_params.fetch_add(1, std::memory_order_relaxed);
#endif
	box.older_retired = retiring_params_;
	box.retire_after = published_ + 1;
	retiring_params_ = &box;
}

void retire_row_params(RowParams& box) noexcept {
	if (box.tabled_by == nullptr) {
		destroy_row_params(box); // no table ever named it
		return;
	}
	RowPublishing* owner = nullptr;
	{
		const AudioExcludedSection section;
		owner = RowPublishing::is_live(box.tabled_by) ? box.tabled_by : nullptr;
	}
	if (owner == nullptr) {
		destroy_row_params(box); // its publishing has gone, and every table that named the box with it
		return;
	}
	// The row's expression set goes now, as the row does: marked gone, its players stop binding it (retire_row_set)
	box.manager.dropExpressionParamSet();
	// A table its publishing handed over may name it still: only the interaction tier retires it
	contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E493"_f);
	if (deluge_tier_current() == DELUGE_TIER_INTERACTION) {
		owner->retire_params(box);
	}
}

void RowPublishing::retire_set(ParamCollection& set) noexcept {
	set.retire_link() = {.next = retiring_, .after = published_ + 1};
	retiring_ = &set;
}

bool RowPublishing::is_live(const RowPublishing* publishing) noexcept {
	for (const RowPublishing* live = newest_live_; live != nullptr; live = live->older_live_) {
		if (live == publishing) {
			return true;
		}
	}
	return false;
}

void retire_row_set(ParamCollection& set) noexcept {
	RowPublishing* owner = nullptr;
	{
		const AudioExcludedSection section;
		set.mark_gone();
		owner = RowPublishing::is_live(set.tabled_by()) ? set.tabled_by() : nullptr;
	}
	if (owner == nullptr) {
		destroy_row_set(set); // its publishing has gone, and every table that named the set with it
		return;
	}
	// A table its publishing handed over may name it still: only the interaction tier retires it
	contract::check(deluge_tier_current() == DELUGE_TIER_INTERACTION, "E493"_f);
	if (deluge_tier_current() == DELUGE_TIER_INTERACTION) {
		owner->retire_set(set);
	}
}

void point_rows(InstrumentClip& clip, const ClipRows* rows) noexcept {
	const int32_t count = static_cast<int32_t>(clip.noteRows.size());
	for (int32_t i = 0; i < count; ++i) {
		NoteRow* row = &clip.noteRows[static_cast<std::size_t>(i)];
		const std::optional<project::NoteRowId> id = row->heard_row_id();
		row->bind_played(rows != nullptr && id ? rows->find(row->record_address(), *id, static_cast<std::size_t>(i))
		                                       : nullptr);
	}
}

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

void RowBatch::took(std::size_t i, ClipRows* displaced) const noexcept {
	displaced_[i] = displaced;
	taken_ = true;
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
	if (batch->settings) {
		take_staged_settings(song);
	}
	// The views first: a row the take seeks or stops reads its clip's length as the same operation left it
	for (const RowBatch::View& view : batch->views) {
		view.clip->take_view(view.view, view.render_writes);
	}
	// Then the lanes, so a row the take binds reads its lanes as the same operation left them
	batch->lanes.take();
	for (std::size_t i = 0; i < batch->entries.size(); ++i) {
		const RowBatch::Entry& entry = batch->entries[i];
		batch->took(i, entry.clip->played_rows.exchange(entry.rows, std::memory_order_acq_rel));
		if (entry.clip->noteRows.render_walks()) {
			point_rows(*entry.clip, entry.rows); // a list it does not walk is pointed by the interaction tier
		}
		const TrackTable* tracks = tracks_table_of(song);
		entry.clip->player().take_rows(
		    song, entry.rows,
		    tracks != nullptr && entry.clip->output != nullptr ? tracks->find(*entry.clip->output) : nullptr);
		if (entry.expect) {
			// The clip's next events, found again from its new rows: an edit asked, before they reached the render
			entry.clip->player().expect_rows();
			playbackHandler.expectEventRendered();
		}
	}
	taken_serial_.store(batch->serial, std::memory_order_release); // what it displaced may go now (reclaim_sets())
}

} // namespace deluge::model
