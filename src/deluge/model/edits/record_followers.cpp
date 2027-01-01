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

#include "model/edits/record_followers.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "model/baselines.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_access.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/song_settings_projection.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_note_row.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.music.core;
import deluge.project.change_feed;

namespace deluge::edits {

namespace {

/// @brief The sets bound to @p set follow its manager, which was @p before (none: an empty one).
void follow_manager(::Song& song, const project::OwnerKey& set,
                    const project::Shared<project::DocParamManager>& before) {
	static const project::DocParamManager kNone;
	follow_param_set(song, set, before ? *before : kNone);
}

/// Each output re-reads its record (Output::projectRecord).
void restored(::Song& song, const project::PairsOf<project::OutputRecords>& restored) {
	for (const auto& pair : restored) {
		// A parked output follows its record too: the track list re-lists it as it is
		Output* output = song.outputForId(pair.key);
		if (output == nullptr) {
			output = song.live.parked.find(project::TrackId{pair.key});
		}
		if (output != nullptr && output->doc() != nullptr) {
			output->projectRecord(song);
		}
	}
}

/// Each owner's params follow its baselines; the reverb's sidechain reads its params again.
void restored(::Song& song, const project::PairsOf<project::BaselineRecords>& restored) {
	for (const auto& pair : restored) {
		model::follow_baselines(song, pair.key);
	}
	if (!restored.empty()) {
		// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
}

/// Each drum in a kit re-reads its record (Drum::projectRecord: a sound's slot; its channel, note and arp the render
/// takes from the next track table); a hibernated one re-reads it when it wakes.
void restored(::Song& song, const project::PairsOf<project::DrumRecords>& restored) {
	for (const auto& pair : restored) {
		if (Drum* drum = song.drumForId(pair.key); drum != nullptr) {
			drum->projectRecord();
		}
	}
}

/// The song's key lays every scale-mode clip's rows out and colours them: their colours are worked out again. The
/// scale mapper's transition scales were the changes' the restore took back: it starts again from the key it meets.
void restored(::Song& song, const project::PairsOf<project::ScaleRecord>& restored) {
	if (!restored.empty()) {
		song.project.scale.scale_mapper = music::ScaleMapper{};
		base::notify::raise(base::notify::Dirty::RowColours);
	}
}

/// A clip's mode moves its rows across the pads: their colours are worked out again.
void restored(::Song& /*song*/, const project::PairsOf<project::ClipModeRecords>& restored) {
	if (!restored.empty()) {
		base::notify::raise(base::notify::Dirty::RowColours);
	}
}

/// An audio clip's record goes back with its sample: the clip follows it (AudioClip::followRecord).
void restored(::Song& song, const project::PairsOf<project::AudioClipRecords>& restored) {
	for (const auto& pair : restored) {
		::Clip* found = song.clipForId(pair.key);
		if (found == nullptr || found->type != ClipType::AUDIO) {
			continue; // its clip went, and its sample with it
		}
		runtime::sample_restored(song, *static_cast<::AudioClip*>(found));
	}
}

/// A clip's engine copies follow its fields (bridge::project_clip_fields); a clip whose length or direction went back
/// plays from its next tick, and its colour is drawn again.
void restored(::Song& song, const project::PairsOf<project::ClipFieldRecords>& restored) {
	for (const auto& pair : restored) {
		::Clip* clip = song.clipForId(pair.key);
		if (clip == nullptr) {
			continue; // kept unlisted for an undo: it follows its record as it comes back (clip_reconciler's take_back)
		}
		bridge::project_clip_fields(song, *clip);
		if (pair.before && pair.after && pair.before->loop_length != pair.after->loop_length) {
			// The output follows the length, and a playing clip resyncs to it
			runtime::clip_length_changed(song, *clip, static_cast<uint32_t>(pair.before->loop_length), true);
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

/// Each row whose mute @p changed flips, its clip playing, plays as its mute leaves it: a muted row's note stopped, an
/// unmuted row resumed from the play position (NoteRow::toggleMute's follow-up), in one MoveSection. A row made or
/// erased flips nothing.
void follow_mutes(::Song& song, const project::PairsOf<project::NoteRowRecords>& changed) {
	for (const auto& pair : changed) {
		if (!pair.before || !pair.after || pair.before->muted == pair.after->muted) {
			continue;
		}
		::InstrumentClip* clip = bridge::instrument_clip_at(song, pair.key.clip);
		::NoteRow* row = clip != nullptr ? bridge::row_at(song, pair.key) : nullptr;
		if (row == nullptr || !playbackHandler.isEitherClockActive() || !song.isClipActive(clip)) {
			continue;
		}
		const playback::MoveSection section{"follow_mutes"}; // the row's play state is the render's: held off
		if (pair.after->muted) {
			bridge::stop_row_note(song, *clip, *row);
		}
		else {
			bridge::resume_row_note(song, *clip, *row);
			clip->expectEvent();
		}
	}
}

/// Each clip a row went back in plays it from its next tick.
void restored(::Song& song, const project::PairsOf<project::NoteRowRecords>& restored) {
	for (const auto& pair : restored) {
		::InstrumentClip* clip = bridge::instrument_clip_at(song, pair.key.clip);
		if (clip == nullptr) {
			continue;
		}
		clip->expectEvent();
		// A kit row whose link went back plays another drum (the reconciler relinked it): a held arp note of the
		// drum it played ends, as SetNoteRowKitRow's apply ends it
		if (pair.before && pair.after && pair.before->kit_row != pair.after->kit_row && clip->output != nullptr
		    && clip->output->type == OutputType::KIT) {
			static_cast<::Kit&>(*clip->output).rederive_arp_after_rows(*clip);
		}
	}
}

/// A clip's sets follow its manager (follow_param_set): each lane republished, each cable and CC that came or went
/// patched again. A manager erased leaves them reading no lanes.
void restored(::Song& song, const project::PairsOf<project::ClipParamRecords>& restored) {
	for (const auto& pair : restored) {
		follow_manager(song, {.owner = project::OwnerId::clip(pair.key), .clip_id = std::nullopt}, pair.before);
	}
}

/// Each set bound to an instrument's or drum's manager follows it, as a clip's does.
void restored(::Song& song, const project::PairsOf<project::BackedParamRecords>& restored) {
	for (const auto& pair : restored) {
		follow_manager(song, {.owner = pair.key.owner, .clip_id = pair.key.clip_id}, pair.before);
	}
}

/// Each lane's collection is told: an unautomated lane plays its value now, an automated one from the playhead.
void restored(::Song& song, const project::PairsOf<project::ParamLaneRecords>& restored) {
	for (const auto& pair : restored) {
		const std::optional<bridge::LaneTarget> lane = bridge::lane_exact_found(song, pair.key);
		if (!lane) {
			continue;
		}
		const project::DocAutoParam* now = song.project.read_lane(pair.key);
		if (now == nullptr) {
			continue;
		}
		const bool automated_now = !now->nodes().empty();
		// What played before the lane went back (noted as the restore took it away), else what its player plays still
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

/// The master channel plays the chain as it stands now (model::followRecord).
void restored(::Song& song, const project::PairsOf<project::MasterChainRecord>& restored) {
	if (!restored.empty()) {
		model::followRecord(*song.live.master_channel.effectsOwner());
	}
}

/// The runtime follows the song's settings (bridge::project_song_settings): the clock, the sync-scaling clip, the
/// reverb. A restore back below 1000 BPM while playing resets the play position, unless the arrangement records.
void restored(::Song& song, const project::PairsOf<project::SongSettingsRecord>& restored) {
	const auto bpm_of = [&](uint64_t samples_per_timer_tick_big) {
		return song.calculateBPM(static_cast<float>(samples_per_timer_tick_big) / 4294967296.0F);
	};
	for (const auto& pair : restored) {
		const project::SongSettings& before = *pair.before;
		bridge::project_song_settings(song, before);
		// The set tempo the restore leaves and the one it puts back: what tempo automation plays is not the restore's
		const uint64_t left = before.samples_per_timer_tick_big;
		const uint64_t now = song.settings().samples_per_timer_tick_big;
		if (&song == currentSong && left != now && bpm_of(left) >= 1000 && bpm_of(now) < 1000
		    && playbackHandler.recording != RecordingMode::ARRANGEMENT) {
			playbackHandler.forceResetPlayPos(&song);
		}
	}
}

/// The engine fields the table plays (commands, inputs) are projected again from it, and the learned knobs' index is
/// rebuilt before the next message.
void restored(::Song& song, const project::PairsOf<project::MappingRecords>& restored) {
	for (const auto& pair : restored) {
		bridge::followRestoredTable(song, *pair.before, *pair.after);
	}
}

} // namespace

template <class S>
void RecordFollowers::Follower<S>::operator()(const project::Change& change) const {
	// A row's note follows its mute on both causes: a mute's writer writes the record alone
	if constexpr (std::is_same_v<S, project::NoteRowRecords>) {
		follow_mutes(*song, change.pairs().template of<S>());
	}
	if (change.cause() == project::Cause::Restore) {
		restored(*song, change.pairs().template of<S>());
	}
}

void RecordFollowers::follow_on(::Song& song, project::ChangeFeed& feed) {
	std::apply(
	    [&](auto&... follower) {
		    ((follower.song = &song), ...);
		    (feed.follow<typename std::remove_cvref_t<decltype(follower)>::Store>(follower), ...);
	    },
	    followers_);
}

} // namespace deluge::edits
