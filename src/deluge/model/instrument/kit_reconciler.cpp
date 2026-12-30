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

#include "model/instrument/kit_reconciler.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/clip/clip_array.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_tree.h"
#include "project/lane_write_scope.h"

#include "io/midi/mapping_index_stale.h"
#include "model/project_bridge/topology_bridge.h"

#include "model/action/action_logger.h"
#include "model/action/rebuilt_sample_loads.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/instrument/drum_build.h"
#include "model/instrument/kit.h"
#include "model/model_log.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/param_address.h"
#include "project/parts.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::model {

namespace {

/// Destroys a drum no list, render or record holds any more, through the retire list: a render block, or the published
/// track table, may still name it.
void destroy_drum(Drum* drum) {
	drum->kit = nullptr;
	AudioEngine::retire(drum);
}

/// Silences @p drum and takes it off @p kit's render list, as a row's removal does before it lets the drum go.
void stop_drum(::Kit& kit, Drum* drum) {
	drum->drumWontBeRenderedForAWhile();
	if (drum->type == DrumType::SOUND) {
		kit.renderingDrums.remove(static_cast<SoundDrum*>(drum));
	}
}

/// Gives each row of @p kit's clips the drum its link names where it plays another: a drum of @p drums, or none for a
/// row whose link was cleared or that plays a drum not in @p drums.
void relink_rows(::Song& song, ::Kit& kit, std::span<Drum* const> drums) {
	const auto drum_for = [&](project::KitRowId id) -> Drum* {
		const auto at =
		    std::ranges::find_if(drums, [&](const Drum* d) { return d->id() && project::KitRowId{*d->id()} == id; });
		return at != drums.end() ? *at : nullptr;
	};
	for (ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->output != &kit || clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t i = 0; i < std::ssize(instrument_clip->noteRows); i++) {
				NoteRow& row = instrument_clip->noteRows[i];
				const std::optional<project::KitRowId> link = row.doc_kit_row();
				Drum* target = link ? drum_for(*link) : nullptr;
				const bool cleared = !link && row.drum != nullptr && row.drum->id().has_value();
				// A row still playing a drum the list no longer holds (its kit row gone) plays none
				const bool gone = row.drum != nullptr && !std::ranges::contains(drums, row.drum);
				if ((target == nullptr && !cleared && !gone) || row.drum == target) {
					continue;
				}
				alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
				row.setDrum(target, &kit,
				            bridge::row_stack_of(memory, song, static_cast<::InstrumentClip&>(*clip), row));
			}
		}
	}
}

} // namespace

void DrumHibernation::keep(project::KitRowId id, Drum* drum) {
	drums_.emplace_back(id, drum);
}

Drum* DrumHibernation::take(project::KitRowId id) {
	const auto at = std::ranges::find(drums_, id, &std::pair<project::KitRowId, Drum*>::first);
	if (at == drums_.end()) {
		return nullptr;
	}
	Drum* drum = at->second;
	drums_.erase(at);
	return drum;
}

bool DrumHibernation::holds(project::KitRowId id) const {
	return std::ranges::contains(drums_, id, &std::pair<project::KitRowId, Drum*>::first);
}

bool DrumHibernation::held(project::KitRowId id) const {
	return std::ranges::contains(holds_, id, &std::pair<project::KitRowId, int32_t>::first);
}

void DrumHibernation::let_go(::Song& song, project::KitRowId id) {
	// The records follow a drum the history lets go: no step holds them, whichever is open
	const deluge::project::LaneWriteScope lifetime{deluge::project::LaneWrite::Load};
	Drum* drum = take(id);
	if (drum == nullptr) {
		return;
	}
	deluge::bridge::drop_held_params(drum);
	bridge::release_owner_lanes(song, project::OwnerId::drum(std::to_underlying(id)));
	if (drum->doc() != nullptr) {
		song.removeDocDrum(drum);
		drum->unbindModel();
	}
	destroy_drum(drum);
}

void DrumHibernation::let_go_kit(::Song& song, const ::Kit& kit) {
	std::vector<project::KitRowId> ids;
	for (const auto& [id, drum] : drums_) {
		if (drum->kit == &kit) {
			ids.push_back(id);
		}
	}
	for (const project::KitRowId id : ids) {
		let_go(song, id);
	}
}

void DrumHibernation::let_go_all(::Song& song) {
	while (!drums_.empty()) {
		let_go(song, drums_.back().first);
	}
	retired_.clear(); // their records go with the song
}

void DrumHibernation::hold(std::span<const project::KitRowId> ids) {
	holds_.reserve(holds_.size() + ids.size()); // the one allocation: past it, nothing throws
	for (const project::KitRowId id : ids) {
		const auto at = std::ranges::find(holds_, id, &std::pair<project::KitRowId, int32_t>::first);
		if (at != holds_.end()) {
			at->second++;
		}
		else {
			holds_.emplace_back(id, 1);
		}
	}
}

void DrumHibernation::release(::Song& song, project::KitRowId id) {
	const auto at = std::ranges::find(holds_, id, &std::pair<project::KitRowId, int32_t>::first);
	if (at == holds_.end() || --at->second > 0) {
		return;
	}
	holds_.erase(at);
	if (holds(id)) {
		let_go(song, id);
	}
	else if (const auto retired = std::ranges::find(retired_, id); retired != retired_.end()) {
		retired_.erase(retired);
		forget_records(song, id);
	}
}

void DrumHibernation::settle(::Song& song) {
	while (!drums_.empty()) {
		const project::KitRowId id = drums_.back().first;
		if (!held(id)) {
			let_go(song, id);
			continue;
		}
		const bool listed = std::ranges::contains(retired_, id);
		if (!listed) {
			retired_.reserve(retired_.size() + 1); // the one allocation, before the drum goes: past it, nothing throws
		}
		retire(take(id));
		if (!listed) {
			retired_.push_back(id);
		}
	}
}

void DrumHibernation::rebuilt(project::KitRowId id) {
	std::erase(retired_, id);
}

void DrumHibernation::retire(Drum* drum) {
	deluge::bridge::drop_held_params(drum);
	if (drum->doc() != nullptr) {
		if (drum->type == DrumType::SOUND) {
			static_cast<SoundDrum*>(drum)->releaseSlot(); // its record stays as it is, for the step that holds its row
		}
		drum->unbindModel();
	}
	destroy_drum(drum);
}

void DrumHibernation::forget_records(::Song& song, project::KitRowId id) {
	// No step holds them, whichever is open
	const deluge::project::LaneWriteScope lifetime{deluge::project::LaneWrite::Load};
	bridge::release_owner_lanes(song, project::OwnerId::drum(std::to_underlying(id)));
	if (song.project.drum_structure.find(std::to_underlying(id)) != nullptr) {
		song.project.drum_structure.remove(std::to_underlying(id),
		                                   deluge::edits::sink<deluge::project::DrumRecords>(song.project));
		deluge::bridge::forgetDrumMappings(song, std::to_underlying(id));
	}
}

void DrumHibernation::let_go_unheld(::Song& song) {
	std::vector<project::KitRowId> unheld;
	for (const auto& [id, drum] : drums_) {
		if (!std::ranges::contains(holds_, id, &std::pair<project::KitRowId, int32_t>::first)) {
			unheld.push_back(id);
		}
	}
	for (const project::KitRowId id : unheld) {
		let_go(song, id);
	}
}

std::size_t DrumHibernation::record_bytes(const ::Song& song, project::KitRowId id) const noexcept {
	if (!holds(id) && !std::ranges::contains(retired_, id)) {
		return 0;
	}
	const project::DocDrum* record = song.project.drum_structure.find(std::to_underlying(id));
	std::size_t bytes = record != nullptr ? sizeof(*record) + record->heap_bytes() : 0;
	// Its param managers, each clip's and its own, stay with it
	for (const auto& [key, manager] : song.project.backed_params.by_owner) {
		if (key.owner == project::OwnerId::drum(std::to_underlying(id))) {
			bytes += project::record_bytes(manager);
		}
	}
	return bytes;
}

std::optional<project::TrackId> seed_kit_rows(::Song& song, const ::Kit& kit) {
	const std::optional<uint32_t> id = kit.id();
	if (!id) {
		return std::nullopt;
	}
	// Only a kit of the song: the records hold no track for an output another song, or no song yet, holds
	bool in_song = false;
	for (const Output* output = song.live.media.first_output; output != nullptr && !in_song; output = output->next) {
		in_song = output == &kit;
	}
	if (!in_song) {
		return std::nullopt;
	}
	project::Topology& topology = song.project.topology;
	const project::TrackId track{*id};
	const project::Track* at = topology.track(track);
	if (at == nullptr || !at->device.kit || kit.rows_song_ != &song) {
		// The render reads a kit's rows through its track's record (Kit::rows_view): a track inserted, or a record
		// seeded, while it reads would move them under it
		AudioExcludedSection section;
		if (at == nullptr) {
			(void)topology.add_track(
			    project::Track{.id = track, .device = project::Device{.kind = project::DeviceKind::KIT}},
			    deluge::edits::sink<deluge::project::TrackRecords>(song.project),
			    deluge::edits::sink<deluge::project::TrackOrderRecord>(song.project));
		}
		if (!topology.track(track)->device.kit) {
			// The first time the records see the kit on its track, its rows are the ones it held itself
			topology.write_track(track, deluge::edits::sink<deluge::project::TrackRecords>(song.project))
			    .value()
			    ->device.kit = kit.own_rows();
		}
		kit.rows_song_ = &song;
	}
	return track;
}

project::Kit* kit_record(::Song& song, const ::Kit& kit) {
	const std::optional<project::TrackId> track = seed_kit_rows(song, kit);
	if (!track) {
		return nullptr;
	}
	// Where a step holds the track's version the write copies it, the step keeping the rows the render may be reading
	// alive; the pointer reads the live version, valid until its next write
	return &*song.project.topology.write_track(*track, deluge::edits::sink<deluge::project::TrackRecords>(song.project))
	             .value()
	             ->device.kit;
}

const project::Kit* kit_rows_record(::Song& song, const ::Kit& kit) {
	const std::optional<project::TrackId> track = seed_kit_rows(song, kit);
	if (!track) {
		return nullptr;
	}
	const project::Track* const at = song.project.topology.track(*track);
	return at != nullptr && at->device.kit ? &*at->device.kit : nullptr;
}

void release_kit_rows(::Song& song, ::Kit& kit) {
	const project::Kit* record = kit_rows_record(song, kit);
	AudioExcludedSection section; // the render reads a kit's rows: its own, or through its song's records
	if (record != nullptr) {
		kit.own_rows_ = *record;
		forget_kit_rows(song, project::TrackId{*kit.id()});
	}
	kit.rows_song_ = nullptr;
}

void kit_rows_reordered(const ::Song& song) {
	bridge::mark_topology_dirty();
	if (&song == currentSong) {
		markMappingIndexStale();
	}
}

void forget_kit_rows(::Song& song, project::TrackId track) {
	if (std::optional<project::RecordWriter<project::Track>> at = song.project.topology.write_track(
	        track, deluge::edits::sink<deluge::project::TrackRecords>(song.project))) {
		(*at)->device.kit.reset();
	}
}

void reconcile_kit(::Song& song, ::Kit& kit) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the kit's records follow what the kit holds
	const project::Kit* record = kit_rows_record(song, kit);
	if (record == nullptr) {
		return;
	}
	std::vector<Drum*> listed(kit.pool().unordered().begin(), kit.pool().unordered().end());
	// Detach first: a drum whose row is gone hibernates before any drum is built
	for (Drum*& drum : listed) {
		if (drum == nullptr || !drum->id()
		    || std::ranges::contains(record->rows, project::KitRowId{*drum->id()}, &project::KitRow::id)) {
			continue;
		}
		stop_drum(kit, drum);
		song.live.drum_hibernation.keep(project::KitRowId{*drum->id()}, drum);
		drum = nullptr;
	}
	std::vector<Drum*> next;
	next.reserve(record->rows.size() + listed.size());
	bool built_any = false;
	for (const project::KitRow& row : record->rows) {
		const auto in_list = std::ranges::find_if(
		    listed, [&](const Drum* d) { return d != nullptr && d->id() && project::KitRowId{*d->id()} == row.id; });
		Drum* drum = nullptr;
		if (in_list != listed.end()) {
			drum = *in_list;
			*in_list = nullptr;
		}
		else if (Drum* kept = song.live.drum_hibernation.take(row.id); kept != nullptr) {
			drum = kept;
		}
		else if (const std::expected<Drum*, Error> built = build_drum(song, kit, row.id); built) {
			drum = *built;
			built_any = true;
			song.live.drum_hibernation.rebuilt(row.id);
		}
		else {
			// The row plays no drum; the next record write tries again
			model_log::warn("reconcile_kit: no drum for kit row {} (error {})"_f, std::to_underlying(row.id),
			                static_cast<int>(built.error()));
		}
		if (drum != nullptr) {
			drum->kit = &kit;
			next.push_back(drum);
		}
	}
	kit.relink_drums(next, song);
	relink_rows(song, kit, next);
	// A drum built while the song plays loads its samples now; a load's drums load with the song's. One an undo or redo
	// rebuilt binds what is in memory and reads the rest in after it: the reversion never waits on the card
	if (built_any && &song == currentSong) {
		if (actionLogger.reverting()) {
			kit.loadAllAudioFiles(false);
			rebuiltSampleLoads.note(kit);
		}
		else {
			kit.loadAllAudioFiles(true);
		}
	}
	kit.resolve_selected_drum();
}

void reconcile_kit_rows(::Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::KIT) {
			reconcile_kit(song, static_cast<::Kit&>(*output));
		}
	}
}

} // namespace deluge::model
