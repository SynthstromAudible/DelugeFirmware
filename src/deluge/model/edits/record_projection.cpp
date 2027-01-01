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

#include "model/edits/record_projection.h"

#include "model/drum/drum.h"
#include "model/project_bridge/lane_access.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "processing/players/playing_value.h"

#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/edit.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit_reconciler.h"
#include "model/output.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/song_settings_projection.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import deluge.project.change_feed;

namespace deluge::edits {

namespace {

/// @return Whether the output @p id is there: on @p ctx's song's list, or in its pool.
[[nodiscard]] bool output_there(const Context& ctx, uint32_t id) {
	return ctx.song.outputForId(id) != nullptr || ctx.song.live.parked.find(project::TrackId{id}) != nullptr;
}

} // namespace

bool Follow<project::OutputRecords>::admits(const Context& ctx, const uint32_t& key,
                                            const project::Shared<project::DocOutput>& back) {
	return !back || output_there(ctx, key);
}

project::Shared<project::DocOutput>
Follow<project::OutputRecords>::settled(const Context& ctx, const uint32_t& key,
                                        project::Shared<project::DocOutput> back,
                                        const project::Shared<project::DocOutput>& current) {
	return back || !output_there(ctx, key) ? back : current;
}

bool Follow<project::BaselineRecords>::admits(const Context& ctx, const project::OwnerId& key,
                                              const project::Shared<project::DocBaselines>& back) {
	return !back || key.kind != project::OwnerId::Kind::INSTRUMENT || output_there(ctx, key.id);
}

bool Follow<project::BaselineRecords>::fits(const Context& ctx, const project::OwnerId& key,
                                            const project::Shared<project::DocBaselines>& back,
                                            const project::PairsOf<project::BaselineRecords>& /*pairs*/) {
	if (!back || ctx.step_end == nullptr || ctx.step_end->of(key) == nullptr) {
		return true;
	}
	return project::routes_still_fit(ctx.model, key, ctx.model.baselines, *ctx.step_end, bridge::depthOfCableWord);
}

project::Shared<project::DocBaselines>
Follow<project::BaselineRecords>::settled(const Context& ctx, const project::OwnerId& key,
                                          project::Shared<project::DocBaselines> back,
                                          const project::Shared<project::DocBaselines>& current) {
	return back || key.kind != project::OwnerId::Kind::INSTRUMENT || !output_there(ctx, key.id) ? back : current;
}

bool Follow<project::TrackRecords>::admits(const Context& ctx, const project::TrackId& key,
                                           const project::Shared<project::Track>& back) {
	return !back || output_there(ctx, std::to_underlying(key));
}

void Follow<project::TrackRecords>::restore(Context& ctx, const project::PairsOf<project::TrackRecords>& pairs) {
	if (pairs.empty()) {
		return;
	}
	model::RecordOperation operation{ctx.song}; // at its end the kits follow their rows, and the table republishes
	FollowDefault<project::TrackRecords>::restore(ctx, pairs);
}

namespace {

/// @return Whether the drum @p id is there: in a kit of @p ctx's song, kept by its hibernation, or retired with its
///        records held by an undo step (which rebuilds it from them).
[[nodiscard]] bool drum_there(const Context& ctx, uint32_t id) {
	const project::KitRowId row{id};
	return ctx.song.drumForId(id) != nullptr || ctx.song.live.drum_hibernation.holds(row)
	       || ctx.song.live.retains.drums.retained(row);
}

} // namespace

bool Follow<project::DrumRecords>::admits(const Context& ctx, const uint32_t& key,
                                          const project::Shared<project::DocDrum>& back) {
	return !back || drum_there(ctx, key);
}

project::Shared<project::DocDrum>
Follow<project::DrumRecords>::settled(const Context& ctx, const uint32_t& key, project::Shared<project::DocDrum> back,
                                      const project::Shared<project::DocDrum>& current) {
	return back || !drum_there(ctx, key) ? back : current;
}

namespace {

/// @return Whether the clip @p id is there: listed in @p ctx's song, or kept unlisted for an undo.
[[nodiscard]] bool clip_there(const Context& ctx, uint32_t id) {
	return ctx.song.clipForId(id) != nullptr || ctx.song.live.unlisted_clips.holds(project::ClipId{id});
}

} // namespace

bool Follow<project::NoteRowRecords>::admits_among(const Context& ctx, const project::NoteRowAddress& key,
                                                   const project::Shared<project::DocNoteRow>& back,
                                                   const project::PairsOf<project::NoteRowRecords>& pairs) {
	if (!back || ctx.model.read_note_row(key) != nullptr || !ctx.model.orders_rows_by_pitch(key.clip)) {
		return true; // a row dropped, one there to take the version, or a kit row: made at its clip's end, its place
		             // the clip's order's (RowOrderRecords, restored after the rows)
	}
	const project::DocClip* clip = ctx.model.resolveClip(project::ClipAddress{std::to_underlying(key.clip)});
	if (clip == nullptr) {
		return true;
	}
	// A row at the pitch keeps it unless the step puts that row back elsewhere, or drops it
	const auto keeps_pitch = [&](const project::DocNoteRow& row) {
		if (row.y != back->y) {
			return false;
		}
		const auto pair = std::ranges::find_if(pairs, [&](const auto& each) {
			return row.row_id && each.key == project::NoteRowAddress{.clip = key.clip, .row = *row.row_id};
		});
		return pair == pairs.end() || (pair->before && pair->before->y == back->y);
	};
	return std::ranges::none_of(clip->note_rows, keeps_pitch);
}

void Follow<project::NoteRowRecords>::restore(Context& ctx, const project::PairsOf<project::NoteRowRecords>& pairs) {
	enum class Way : uint8_t { Drop, There, Make };
	std::vector<Way> ways;
	ways.reserve(pairs.size());
	for (const auto& pair : pairs) {
		ways.push_back(!pair.after ? Way::Drop : ctx.model.read_note_row(pair.key) != nullptr ? Way::There : Way::Make);
	}
	const auto restore_each = [&](Way way) {
		for (std::size_t i = 0; i < pairs.size(); i++) {
			if (ways[i] == way) {
				project::NoteRowRecords::restore(ctx.model, pairs[i].key, pairs[i].after,
				                                 deluge::edits::sink<project::NoteRowRecords>(ctx.model));
			}
		}
	};
	// A melodic row dropped, or put back at another pitch, ends the note it sounds first, as a regroup's move or merge
	// does: the note's off goes out at the pitch it sounds
	for (std::size_t i = 0; i < pairs.size(); i++) {
		const project::NoteRowAddress& key = pairs[i].key;
		if (ways[i] == Way::Make || !ctx.model.orders_rows_by_pitch(key.clip)) {
			continue;
		}
		const project::DocNoteRow* live = ctx.model.read_note_row(key);
		if (live == nullptr || (ways[i] == Way::There && live->y == pairs[i].after->y)) {
			continue;
		}
		::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, key.clip);
		::NoteRow* row = clip != nullptr ? bridge::row_at(ctx.song, key) : nullptr;
		if (row != nullptr) {
			const playback::MoveSection section{"row_pitch_restore"}; // the row's play state is the render's: held off
			bridge::stop_row_note(ctx.song, *clip, *row);
		}
	}
	restore_each(Way::Drop);
	restore_each(Way::There);
	// A melodic row put back at another pitch takes its place in its clip's order (its rows are kept sorted, and
	// found, by the pitch the row itself holds: it takes its record's). A kit clip's rows take the order its own record
	// gives them (RowOrderRecords), whatever their y.
	std::vector<project::ClipId> sorted;
	for (std::size_t i = 0; i < pairs.size(); i++) {
		const project::ClipId id = pairs[i].key.clip;
		if (ways[i] != Way::There || std::ranges::contains(sorted, id) || !ctx.model.orders_rows_by_pitch(id)) {
			continue;
		}
		sorted.push_back(id);
		if (::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, id)) {
			for (NoteRow& row : clip->noteRows) {
				row.setY(row.y());
			}
			for (int32_t r = 1; r < std::ssize(clip->noteRows); r++) {
				for (int32_t j = r; j > 0 && clip->noteRows[j - 1].y() > clip->noteRows[j].y(); j--) {
					clip->noteRows.swapRows(j - 1, j);
				}
			}
		}
	}
	restore_each(Way::Make);
}

bool Follow<project::ClipPlaceRecords>::admits(const Context& ctx, const project::ClipId& key,
                                               const project::Shared<project::ClipPlace>& back) {
	return !back || clip_there(ctx, std::to_underlying(key));
}

bool Follow<project::ClipParamRecords>::admits(const Context& ctx, const uint32_t& key,
                                               const project::Shared<project::DocParamManager>& back) {
	return !back || clip_there(ctx, key);
}

bool Follow<project::BackedParamRecords>::admits(const Context& ctx, const project::BackedParamKey& key,
                                                 const project::Shared<project::DocParamManager>& back) {
	if (!back) {
		return true;
	}
	return key.owner.kind == project::OwnerId::Kind::DRUM ? drum_there(ctx, key.owner.id)
	                                                      : output_there(ctx, key.owner.id);
}

bool Follow<project::BackedParamRecords>::fits(const Context& ctx, const project::BackedParamKey& key,
                                               const project::Shared<project::DocParamManager>& back,
                                               const project::PairsOf<project::BackedParamRecords>& pairs) {
	if (!back) {
		return true;
	}
	const auto pair = std::ranges::find(pairs, key, &project::PairsOf<project::BackedParamRecords>::value_type::key);
	if (pair != pairs.end() && pair->before && pair->before->cables == back->cables) {
		return true; // the set goes back to a list it held
	}
	const std::optional<project::OwnerId> owner =
	    project::baseline_owner_of(ctx.model, {.owner = key.owner, .clip_id = key.clip_id});
	if (!owner) {
		return true;
	}
	const project::Baselines& after =
	    ctx.step_end != nullptr && ctx.step_end->of(*owner) != nullptr ? *ctx.step_end : ctx.model.baselines;
	const project::Shared<project::DocParamManager> now = project::BackedParamRecords::live(ctx.model, key);
	const std::span<const project::DocCable> held =
	    now ? std::span<const project::DocCable>{now->cables} : std::span<const project::DocCable>{};
	return project::set_still_fits(ctx.model.baselines, held, after, back->cables, *owner, bridge::depthOfCableWord);
}

void Follow<project::ParamLaneRecords>::restore(Context& ctx,
                                                const project::PairsOf<project::ParamLaneRecords>& pairs) {
	for (const auto& pair : pairs) {
		const std::optional<bridge::LaneTarget> lane = bridge::lane_exact_found(ctx.song, pair.key);
		if (lane) {
			modulation::endTake(*lane->collection); // no command the render makes reaches a copy of what goes back
			if (const project::DocAutoParam* leaving = ctx.model.read_lane(pair.key)) {
				bridge::note_played(pair.key, *leaving, players::shownValue(*lane->collection, lane->param_id));
			}
		}
		project::ParamLaneRecords::restore(ctx.model, pair.key, pair.after,
		                                   deluge::edits::sink<project::ParamLaneRecords>(ctx.model));
		// A lane the restore made has a player only now
		const std::optional<bridge::LaneTarget> now = lane ? lane : bridge::lane_exact_found(ctx.song, pair.key);
		if (now) {
			modulation::markLanesChanged(*now->collection); // republished for the render at the next publish
		}
	}
}

bool Follow<project::SongSettingsRecord>::admits(const Context& ctx, const std::monostate& /*key*/,
                                                 const project::Shared<project::SongSettings>& back) {
	const std::optional<uint32_t> clip = back ? back->sync_scaling.clip_id : std::nullopt;
	return !clip || ctx.song.clipForId(*clip) != nullptr;
}

void restore_and_follow(Context& ctx, const project::CapturedVersions& restored) {
	// The records go back in one operation: the list follows them at its end, once, an output it wakes finding its
	// lanes back already
	{
		const model::RecordOperation operation{ctx.song};
		project::for_each_store(project::CapturedStores{},
		                        [&]<class S>(S /*store*/) { Follow<S>::restore(ctx, restored.template of<S>()); });
	}
	ctx.song.live.feed.deliver(project::Change{restored, project::Cause::Restore});
}

} // namespace deluge::edits
