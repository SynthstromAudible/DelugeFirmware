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

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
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
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/edit.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/write_recorder.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/kit_reconciler.h"
#include "model/output.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/song_settings_projection.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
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
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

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

void Follow<project::OutputRecords>::restored(Context& ctx, const project::PairsOf<project::OutputRecords>& restored) {
	for (const auto& pair : restored) {
		// A parked output follows its record too: the track list re-lists it as it is
		Output* output = ctx.song.outputForId(pair.key);
		if (output == nullptr) {
			output = ctx.song.live.parked.find(project::TrackId{pair.key});
		}
		if (output != nullptr && output->doc() != nullptr) {
			output->projectRecord(ctx.song);
		}
	}
}

void Follow<project::BaselineRecords>::restored(Context& ctx,
                                                const project::PairsOf<project::BaselineRecords>& restored) {
	for (const auto& pair : restored) {
		model::follow_baselines(ctx.song, pair.key);
	}
	if (!restored.empty()) {
		// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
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
	       || ctx.song.live.drum_hibernation.held(row);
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

void Follow<project::DrumRecords>::restored(Context& ctx, const project::PairsOf<project::DrumRecords>& restored) {
	for (const auto& pair : restored) {
		if (Drum* drum = ctx.song.drumForId(pair.key); drum != nullptr) {
			drum->projectRecord();
		}
	}
}

namespace {

/// @return Whether the clip @p id is there: listed in @p ctx's song, or kept unlisted for an undo.
[[nodiscard]] bool clip_there(const Context& ctx, uint32_t id) {
	return ctx.song.clipForId(id) != nullptr || ctx.song.live.unlisted_clips.holds(project::ClipId{id});
}

/// @brief The sets bound to @p set follow its manager, which was @p before (none: an empty one).
void follow_manager(Context& ctx, const project::OwnerKey& set,
                    const project::Shared<project::DocParamManager>& before) {
	static const project::DocParamManager kNone;
	follow_param_set(ctx.song, set, before ? *before : kNone);
}

} // namespace

bool Follow<project::NoteRowRecords>::admits_among(const Context& ctx, const project::NoteRowAddress& key,
                                                   const project::Shared<project::DocNoteRow>& back,
                                                   const project::PairsOf<project::NoteRowRecords>& pairs) {
	if (!back || ctx.model.read_note_row(key) != nullptr) {
		return true; // a row dropped, or one there to take the version
	}
	if (!ctx.model.holds_row_presence(key.clip)) {
		return false; // a kit row comes back with its drum, never by its own record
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
	restore_each(Way::Drop);
	restore_each(Way::There);
	// A melodic row put back at another pitch takes its place in its clip's order (its rows are kept sorted, and
	// found, by the pitch the row itself holds: it takes its record's). A kit clip's rows keep the order the user gave
	// them, whatever their y.
	std::vector<project::ClipId> sorted;
	for (std::size_t i = 0; i < pairs.size(); i++) {
		const project::ClipId id = pairs[i].key.clip;
		if (ways[i] != Way::There || std::ranges::contains(sorted, id) || !ctx.model.holds_row_presence(id)) {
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

void Follow<project::NoteRowRecords>::restored(Context& ctx,
                                               const project::PairsOf<project::NoteRowRecords>& restored) {
	for (const auto& pair : restored) {
		if (::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, pair.key.clip)) {
			clip->expectEvent();
		}
	}
}

bool Follow<project::ClipParamRecords>::admits(const Context& ctx, const uint32_t& key,
                                               const project::Shared<project::DocParamManager>& back) {
	return !back || clip_there(ctx, key);
}

void Follow<project::ClipParamRecords>::restored(Context& ctx,
                                                 const project::PairsOf<project::ClipParamRecords>& restored) {
	for (const auto& pair : restored) {
		follow_manager(ctx, {.owner = project::OwnerId::clip(pair.key), .clip_id = std::nullopt}, pair.before);
	}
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

void Follow<project::BackedParamRecords>::restored(Context& ctx,
                                                   const project::PairsOf<project::BackedParamRecords>& restored) {
	for (const auto& pair : restored) {
		follow_manager(ctx, {.owner = pair.key.owner, .clip_id = pair.key.clip_id}, pair.before);
	}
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

void Follow<project::ParamLaneRecords>::restored(Context& ctx,
                                                 const project::PairsOf<project::ParamLaneRecords>& restored) {
	for (const auto& pair : restored) {
		const std::optional<bridge::LaneTarget> lane = bridge::lane_exact_found(ctx.song, pair.key);
		if (!lane) {
			continue;
		}
		const project::DocAutoParam* now = ctx.model.read_lane(pair.key);
		if (now == nullptr) {
			continue;
		}
		const bool automated_now = !now->nodes().empty();
		// What played before the lane went back (noted as restore() took it away), else what its player plays still
		const std::optional<int32_t> was = pair.before ? bridge::played_at(pair.key, *pair.before) : std::nullopt;
		const int32_t before = was.value_or(players::shownValue(*lane->collection, lane->param_id));
		// What played while it last held this version, where a frame or a revert noted it (an expression lane plays a
		// note's value); else an unautomated lane plays its value, an automated one from the playhead once its player
		// looks again
		const std::optional<int32_t> played = bridge::played_at(pair.key, *now);
		const int32_t after = played           ? *played
		                      : !automated_now ? project::base_value(bridge::frame_of(*lane).baseline, *now,
		                                                             lane->collection->paramRange())
		                                       : before;
		lane->collection->notifyParamModifiedInSomeWay(
		    *lane, {.before = before,
			        .after = after,
			        .automation_changed = true,
			        .automated_before = pair.before && !pair.before->nodes().empty(),
			        .automated_now = automated_now});
	}
}

void Follow<project::ClipModeRecords>::restored(Context& /*ctx*/,
                                                const project::PairsOf<project::ClipModeRecords>& restored) {
	if (!restored.empty()) {
		base::notify::raise(base::notify::Dirty::RowColours);
	}
}

void Follow<project::ClipFieldRecords>::restored(Context& ctx,
                                                 const project::PairsOf<project::ClipFieldRecords>& restored) {
	for (const auto& pair : restored) {
		::Clip* clip = ctx.song.clipForId(pair.key);
		if (clip == nullptr) {
			continue; // kept unlisted for an undo: it follows its record as it comes back (clip_reconciler's take_back)
		}
		bridge::project_clip_fields(ctx.song, *clip);
		if (pair.before && pair.after && pair.before->loop_length != pair.after->loop_length) {
			// The output follows the length, and a playing clip resyncs to it
			runtime::clip_length_changed(ctx.song, *clip, static_cast<uint32_t>(pair.before->loop_length), true);
		}
		const bool timing = !pair.before || !pair.after || pair.before->loop_length != pair.after->loop_length
		                    || pair.before->sequence_direction != pair.after->sequence_direction;
		if (timing) {
			clip->expectEvent();
		}
		if (!pair.before || !pair.after || pair.before->colour_offset != pair.after->colour_offset) {
			clip->notify_content_changed();
		}
	}
}

void Follow<project::AudioClipRecords>::restored(Context& ctx,
                                                 const project::PairsOf<project::AudioClipRecords>& restored) {
	for (const auto& pair : restored) {
		::Clip* found = ctx.song.clipForId(pair.key);
		if (found == nullptr || found->type != ClipType::AUDIO) {
			continue; // its clip went, and its sample with it
		}
		runtime::sample_restored(ctx.song, *static_cast<::AudioClip*>(found));
	}
}

void Follow<project::MasterChainRecord>::restored(Context& ctx,
                                                  const project::PairsOf<project::MasterChainRecord>& restored) {
	if (!restored.empty()) {
		model::followRecord(*ctx.song.live.master_channel.effectsOwner());
	}
}

bool Follow<project::SongSettingsRecord>::admits(const Context& ctx, const std::monostate& /*key*/,
                                                 const project::Shared<project::SongSettings>& back) {
	const std::optional<uint32_t> clip = back ? back->sync_scaling.clip_id : std::nullopt;
	return !clip || ctx.song.clipForId(*clip) != nullptr;
}

void Follow<project::SongSettingsRecord>::restored(Context& ctx,
                                                   const project::PairsOf<project::SongSettingsRecord>& restored) {
	const auto bpm_of = [&](uint64_t samples_per_timer_tick_big) {
		return ctx.song.calculateBPM(static_cast<float>(samples_per_timer_tick_big) / 4294967296.0F);
	};
	for (const auto& pair : restored) {
		const project::SongSettings& before = *pair.before;
		bridge::project_song_settings(ctx.song, before);
		// The set tempo the undo leaves and the one it restores: what tempo automation plays is not the undo's
		const uint64_t left = before.samples_per_timer_tick_big;
		const uint64_t now = ctx.song.settings().samples_per_timer_tick_big;
		if (&ctx.song == currentSong && left != now && bpm_of(left) >= 1000 && bpm_of(now) < 1000
		    && playbackHandler.recording != RecordingMode::ARRANGEMENT) {
			playbackHandler.forceResetPlayPos(&ctx.song);
		}
	}
}

void Follow<project::MappingRecords>::restored(Context& ctx,
                                               const project::PairsOf<project::MappingRecords>& restored) {
	for (const auto& pair : restored) {
		bridge::followRestoredTable(ctx.song, *pair.before, *pair.after);
	}
}

void restore_and_follow(Context& ctx, const project::CapturedVersions& restored) {
	// The records go back in one operation: the list follows them at its end, once, an output it wakes finding its
	// lanes back already
	{
		const model::RecordOperation operation{ctx.song};
		project::for_each_store(project::CapturedStores{},
		                        [&]<class S>(S /*store*/) { Follow<S>::restore(ctx, restored.template of<S>()); });
	}
	project_restored(ctx, restored);
}

void project_restored(Context& ctx, const project::CapturedVersions& restored) {
	project::for_each_store(project::CapturedStores{},
	                        [&]<class S>(S /*store*/) { Follow<S>::restored(ctx, restored.template of<S>()); });
}

} // namespace deluge::edits
