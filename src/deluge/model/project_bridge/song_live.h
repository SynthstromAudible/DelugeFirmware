#pragma once

#include "model/clip/clip_reconciler.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/record_followers.h"
#include "model/edits/take_follower.h"
#include "model/fx/master_channel.h"
#include "model/fx/song_stutter.h"
#include "model/instrument/kit_reconciler.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/clips.h"
#include "model/project_bridge/media_pool.h"
#include "model/song/output_pool.h"
#include "model/song/track_reconciler.h"
#include "modulation/params/param.h"

import std.compat;
import deluge.project.change_feed;
import deluge.project.retains;

/// @brief The parts of a song the engine holds as live objects, beside its model (`::Song::project`), until later
/// work turns them into model data.
struct SongLive {
	deluge::bridge::Clips clips;     ///< the session grid and the arrangement-only clips
	deluge::bridge::MediaPool media; ///< the output list
	/// The retains of the versions steps hold (project::StepRetain): on each drum they name, and on each output of a
	/// track they make or erase. A drum or an output stays while any is on it. Declared before the parked outputs and
	/// the hibernation, which follow them, so it outlives both.
	deluge::project::StoreRetains retains;
	/// Every output off the list: edited instruments the browser can wake, and outputs undo steps hold.
	deluge::model::OutputPool parked;
	/// What the track reconciler keeps of the list between its runs.
	deluge::model::TrackListState track_list;
	/// Clip whose loop length scales external input ticks (the sync master).
	Clip* sync_scaling_clip{nullptr};
	/// The stutter playing on one of the song's owners, if any, and its tape. Declared before the master channel, so it
	/// outlives it: the channel's destruction asks whether the master is the one stuttering.
	deluge::model::SongStutter stutter;
	/// The song's master channel: its chain around the reverb (master filters, FX, stutter, compressor), its settings
	/// and view; the song's ModelStack owner slot.
	deluge::model::MasterChannel master_channel;
	/// Snapshot of the global unpatched param values, captured while a param is held in automation mode so the live
	/// (overridden) value can be restored afterwards.
	std::array<int32_t, deluge::modulation::params::kMaxNumUnpatchedParams> unautomated_param_values{};
	/// Drums whose kit rows are gone, kept so a row re-added takes its drum back (the kit-row reconciler's).
	deluge::model::DrumHibernation drum_hibernation;
	/// Clips the model no longer holds, kept so a clip re-added under its id takes its object back (the clips stage's).
	deluge::model::UnlistedClips unlisted_clips;
	/// What the clips stage has still to do after an Edit wrote the clip lists.
	deluge::model::ClipStagePending clip_stage;
	/// The instrument clips' rows as published to the render, and the clips whose rows changed since.
	deluge::model::RowPublishing rows;
	/// The song's record changes, delivered to the engine's followers (each committed write, undo and redo).
	deluge::project::ChangeFeed feed;
	/// What of the engine follows the records the feed delivers. Declared after the feed it is set on.
	deluge::edits::RecordFollowers followers;
	/// What the song's take records put back do to the session: after followers, the feed's last store.
	deluge::edits::TakeFollower takes;
};
