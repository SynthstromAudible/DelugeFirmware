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

#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "io/midi/mapping_index_stale.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/song/track_reconciler.h"
#include "model/song/track_replace.h"
#include "model/topology/track_table.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/capture_stores.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> CreateTrack::apply(Context& ctx) {
	::Output* const output = ctx.song.live.parked.find(id_);
	if (output == nullptr || ctx.model.topology.track(id_) != nullptr) {
		return std::unexpected(Error::BUG);
	}
	{
		model::RecordOperation operation{ctx.song}; // the list follows the track at its end, inside this Edit's frame
		const auto count = static_cast<int32_t>(ctx.model.topology.track_count());
		(void)ctx.model.topology.add_track(bridge::track_of(*output),
		                                   static_cast<std::size_t>(std::clamp(place_, 0, count)),
		                                   deluge::edits::sink<deluge::project::TrackRecords>(ctx.model),
		                                   deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
	}
	ctx.song.adoptOutput(output); // its records, in this Edit's step
	if (&ctx.song == currentSong) {
		output->resyncLFOs(); // synced LFOs roll from the song's position, as a listed output's do
	}
	return Inverse{};
}

std::expected<Inverse, Error> DeleteTrack::apply(Context& ctx) {
	const project::Topology& topology = ctx.model.topology;
	const project::Track* const track = topology.track(id_);
	::Output* const output = ctx.song.outputForId(std::to_underlying(id_));
	if (track == nullptr || output == nullptr || topology.track_count() <= 1
	    || std::ranges::any_of(track->instances, [](const project::Instance& instance) {
		       return std::to_underlying(instance.clip) != 0;
	       })) {
		return std::unexpected(Error::BUG);
	}
	{
		model::RecordOperation operation{ctx.song}; // the list follows the track at its end, inside this Edit's frame
		writes::clear(ctx, *output);                // none of its instances plays a clip, so none is lost
		ctx.song.clearRecordingFromReferencesTo(output); // their records, in this Edit's step
		ctx.song.releaseFromList(*output, true);         // a kit's rows its own, read while its track is there
		ctx.model.topology.remove_track(id_, deluge::edits::sink<deluge::project::TrackRecords>(ctx.model),
		                                deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
	}
	return Inverse{};
}

std::expected<Inverse, Error> MoveTrack::apply(Context& ctx) {
	project::Topology& topology = ctx.model.topology;
	const auto tracks = topology.tracks();
	const auto at = std::ranges::find(tracks, track_, &project::Track::id);
	if (at == tracks.end() || (direction_ != 1 && direction_ != -1)) {
		return std::unexpected(Error::BUG);
	}
	const std::ptrdiff_t place = std::distance(tracks.begin(), at) + direction_;
	if (place < 0 || place >= std::ssize(tracks)) {
		return Inverse{}; // at the end of the order: nothing moves
	}
	model::RecordOperation operation{ctx.song}; // the list follows the order inside this Edit's frame
	topology.move_track(track_, static_cast<std::size_t>(place),
	                    deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
	model::reconcile_tracks(ctx.song);
	return Inverse{};
}

std::expected<Inverse, Error> ReplaceTrack::apply(Context& ctx) {
	::Output* const old = ctx.song.outputForId(std::to_underlying(old_track_));
	::Output* const now = ctx.song.live.parked.find(new_track_);
	if (old == nullptr || now == nullptr || old->type == OutputType::AUDIO) {
		return std::unexpected(Error::BUG);
	}
	std::vector<project::ClipId> clips;
	for (const ClipArray* list : {&ctx.song.live.clips.session_clips, &ctx.song.live.clips.arrangement_only_clips}) {
		for (const ::Clip* clip : *list) {
			if (clip->output == old) {
				clips.push_back(project::ClipId{clip->id()});
			}
		}
	}
	// A convert to audio: the track has no clips left to move (convert_to_audio removed its one)
	if (now->type == OutputType::AUDIO) {
		if (!clips.empty()) {
			return std::unexpected(Error::BUG);
		}
		model::replace_track_with_audio(ctx.song, *old, static_cast<::AudioOutput&>(*now));
		return Inverse{};
	}
	auto& replacing = static_cast<::Instrument&>(*now);
	model::replace_track_records(ctx.song, static_cast<::Instrument&>(*old), replacing, keep_rows_with_midi_input_);
	ctx.song.instrumentSwapped(&replacing);
	// A kit's clips were swapped for copies (replace_track): its undo lists the originals again, with nothing to move
	if (!moves_clips_back_ || clips.empty() || old->type == OutputType::KIT || now->type == OutputType::KIT) {
		return Inverse{};
	}
	return make_inverse<SetClipsTrack>(std::move(clips), old_track_, keep_rows_with_midi_input_);
}

std::expected<Inverse, Error> SetClipsTrack::apply(Context& ctx) {
	std::vector<project::ClipId> moving;
	std::optional<project::TrackId> from;
	for (const project::ClipId clip : clips_) {
		if (const std::optional<project::TrackId> track = ctx.model.topology.track_of(clip)) {
			from = from.value_or(*track);
			moving.push_back(clip);
		}
	}
	if (!from) {
		// Nothing of its left to move (a later undo took the clips away): its way back moves nothing either
		return make_inverse<SetClipsTrack>(std::vector<project::ClipId>{}, track_, keep_rows_with_midi_input_);
	}
	{
		model::RecordOperation operation{ctx.song}; // the clips stage moves them at its end
		for (const project::ClipId clip : moving) {
			model::clip_writes::set_track(ctx.song, clip, track_, keep_rows_with_midi_input_);
		}
	}
	if (::Output* target = ctx.song.outputForId(std::to_underlying(track_));
	    target != nullptr && target->type != OutputType::AUDIO) {
		ctx.song.instrumentSwapped(static_cast<::Instrument*>(target));
	}
	return make_inverse<SetClipsTrack>(std::move(moving), *from, keep_rows_with_midi_input_);
}

namespace {

/// One of @p old's clips to swap: its id, its list and place there, and its launch state.
struct Original {
	project::ClipId id;
	model::ClipList list;
	int32_t index;
	model::ClipLaunch launch;
};

/// @return @p old's clips, session clips first in list order, then arrangement-only ones.
[[nodiscard]] std::vector<Original> originals_of(Context& ctx, const ::Output& old) {
	std::vector<Original> originals;
	for (const auto [array, list] :
	     {std::pair{&ctx.song.live.clips.session_clips, model::ClipList::SESSION},
	      std::pair{&ctx.song.live.clips.arrangement_only_clips, model::ClipList::ARRANGEMENT_ONLY}}) {
		for (int32_t i = 0; i < std::ssize(*array); ++i) {
			const ::Clip* clip = (*array)[i];
			if (clip->output == &old) {
				const project::ClipId id{clip->id()};
				originals.push_back(
				    {id, list, i, model::clip_writes::launch_of(ctx.song, id).value_or(model::ClipLaunch{})});
			}
		}
	}
	return originals;
}

/// @brief Swaps each of @p old's clips for a copy, in @p step (opened by the first Edit through @p opening when null):
///        the copy in its original's place, the instances playing the original pointed at it, the original removed
///        and kept unlisted, its launch state handed over.
/// @return The first error, with what came before it in the step.
Error swap_clips(Context& ctx, ::Output& old, const StepOpening& opening, Action*& step) {
	const project::TrackId track{old.id().value_or(0)};
	bool opened = false;
	const auto in_step = [&](ReversibleEdit& edit) {
		if (!std::exchange(opened, true)) {
			return apply(ctx, edit, opening, &step);
		}
		return opening.run ? apply(ctx, edit, step, *opening.run) : apply(ctx, edit, step);
	};
	const std::vector<Original> originals = originals_of(ctx, old);
	for (const Original& original : originals) {
		// The copy goes in before its original, which its removal then takes out: the copy holds its place
		AddClip copy{track, original.list, original.index, original.id};
		if (const Error error = in_step(copy); error != Error::NONE) {
			return error;
		}
		const project::ClipId copy_id = *copy.id();
		if (const project::Track* record = ctx.model.topology.track(track); record != nullptr) {
			std::vector<project::Instance> playing;
			for (const project::Instance& instance : record->instances) {
				if (instance.clip == original.id) {
					playing.push_back(instance);
				}
			}
			for (const project::Instance& instance : playing) {
				SetInstanceClip point{track, instance.id, copy_id, instance.length};
				if (const Error error = in_step(point); error != Error::NONE) {
					return error;
				}
				if (step != nullptr) {
					lead_newest_pairs(*step); // the track's instances, which the replace's pairs version after them
				}
			}
		}
		RemoveClip remove{original.id};
		if (const Error error = in_step(remove); error != Error::NONE) {
			return error;
		}
		ClipLaunchHandOver hand_over{original.id, copy_id, original.launch, true};
		if (const Error error = in_step(hand_over); error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

} // namespace

std::expected<Inverse, Error> ClipLaunchHandOver::apply(Context& ctx) {
	if (ctx.song.clipForId(std::to_underlying(to_)) == nullptr) {
		return std::unexpected(Error::BUG);
	}
	if (copy_mute_) {
		(void)bridge::applyPendingMappingOps(ctx.song); // the render's writes land first
		ctx.model.mappings.copy_clip_mute(std::to_underlying(from_), std::to_underlying(to_),
		                                  deluge::edits::sink<deluge::project::MappingRecords>(ctx.model));
		markMappingIndexStale();
	}
	(void)model::clip_writes::give_launch(ctx.song, to_, launch_);
	return make_inverse<ClipLaunchHandOver>(to_, from_, back_, false, launch_);
}

namespace {

/// A run of preset steps: the track it started on, which keys its step, and the track it is on now.
struct PresetRun {
	project::TrackId origin;
	project::TrackId current;
};

std::optional<PresetRun> preset_run; ///< The latest run, which a step on its current track continues.

/// @return Whether the newest step holds @p opening's run.
[[nodiscard]] bool newest_holds(const StepOpening& opening) {
	const Action* const newest = actionLogger.firstAction[BEFORE];
	return opening.run && newest != nullptr && holds_run(*newest, *opening.run);
}

/// @return @p opening, its preset run keyed by @p leaving when the newest step does not hold the run: a step the run
///         opens afresh (its own after another gesture's) starts from the track it leaves, not from where the broken
///         run started.
[[nodiscard]] StepOpening keyed_from(StepOpening opening, project::TrackId leaving) {
	if (opening.run && opening.run->key == MergeKey::PresetRun && !newest_holds(opening)) {
		opening.run->scope = std::to_underlying(leaving);
	}
	return opening;
}

} // namespace

std::optional<project::TrackId> preset_run_origin(project::TrackId current) {
	if (!preset_run || preset_run->current != current || !newest_holds(preset_run_step(preset_run->origin))) {
		return std::nullopt; // no run on the track, or its step is not the newest: another step came between
	}
	return preset_run->origin;
}

StepOpening preset_step_on(project::TrackId track) {
	return preset_run_step(preset_run_origin(track).value_or(track));
}

bool step_back_to_run_origin(const ::Output& landed, project::TrackId current) {
	const std::optional<project::TrackId> origin = preset_run_origin(current);
	if (!origin || landed.id() != std::to_underlying(*origin)) {
		return false;
	}
	if (!actionLogger.revert(BEFORE, false, false)) {
		return false; // refused (and noticed): the landed device replaces as any other
	}
	actionLogger.deleteLog(AFTER); // back where the run started: nothing to redo
	preset_run.reset();
	return true;
}

void preset_run_landed(const StepOpening& opening, project::TrackId now) {
	if (!opening.run || opening.run->key != MergeKey::PresetRun) {
		return;
	}
	if (!newest_holds(opening)) {
		preset_run.reset(); // its step opened afresh, from the track it left (keyed_from): the next turn starts one
		return;
	}
	preset_run = PresetRun{.origin = project::TrackId{static_cast<uint32_t>(opening.run->scope)}, .current = now};
}

Error replace_track(Context& ctx, ::Instrument& old, ::Instrument& now, StepOpening opening, Action** step,
                    bool keep_rows_with_midi_input) {
	const project::TrackId leaving{old.id().value_or(0)};
	opening = keyed_from(opening, leaving);
	const bool kit = old.type == OutputType::KIT || now.type == OutputType::KIT;
	const bool in_run = newest_holds(opening);
	// In a run, a kit's clips are the run's copies already; any other instrument's are originals, which a kit swaps
	if (!kit || (in_run && old.type == OutputType::KIT)) {
		ReplaceTrack edit{leaving, park_new_output(ctx.song, now), keep_rows_with_midi_input, !in_run};
		Action* opened = nullptr;
		const Error error = apply(ctx, edit, opening, &opened);
		if (opened != nullptr) {
			lead_newest_pairs(*opened); // the tracks go back before the clip moves read them
		}
		if (step != nullptr) {
			*step = opened;
		}
		return error;
	}
	if (in_run) {
		// A non-kit's clips in a run are the run's originals, which its first step moves back on undo (SetClipsTrack,
		// their track records not versioned): the step goes back to where the run started, and the replace records
		// afresh from there, its swap copying the clips on their own track. The run stays one step.
		const int32_t place = ctx.song.getOutputIndex(&old);
		if (!actionLogger.revert(BEFORE, false, false)) {
			return Error::UNSPECIFIED; // refused (and noticed): the track stays as it is
		}
		actionLogger.deleteLog(AFTER); // the run's step goes on: nothing to redo
		::Output* const origin = ctx.song.getOutputFromIndex(place);
		if (origin == &now) {
			return Error::NONE; // the run is back where it started
		}
		if (origin == nullptr || origin->type == OutputType::AUDIO) {
			return Error::BUG;
		}
		return replace_track(ctx, static_cast<::Instrument&>(*origin), now, opening, step, keep_rows_with_midi_input);
	}
	Action* swap_step = nullptr;
	Error error = swap_clips(ctx, old, opening, swap_step);
	// Handed in only once the swap is done, failed or not: each of its edits ends in a reconcile, which parks a
	// handed-in output, and parking puts its sounds to sleep (their samples let go); an edit with no step to record
	// into would then let go of the output itself
	ReplaceTrack edit{leaving, park_new_output(ctx.song, now), keep_rows_with_midi_input};
	if (error == Error::NONE && swap_step == nullptr) {
		error = apply(ctx, edit, opening, &swap_step); // no clips to swap: the replace opens the step
	}
	else if (error == Error::NONE) {
		error = opening.run ? apply(ctx, edit, swap_step, *opening.run) : apply(ctx, edit, swap_step);
	}
	// A failure leaves what it did undoable in the step; an edit with no step to record into broke the history
	// (kTrackStep's break_history_without_step)
	if (error == Error::NONE && swap_step != nullptr) {
		lead_newest_pairs(*swap_step); // the tracks go back before the clips the swap listed or took away
	}
	if (step != nullptr) {
		*step = error == Error::NONE ? swap_step : nullptr;
	}
	return error;
}

Error move_clip_to_output(Context& ctx, ::InstrumentClip& clip, ::Output& target, StepOpening opening, Action** step) {
	const std::optional<ClipPlace> place = place_of(ctx.song, clip);
	::Output* const left = clip.output;
	if (!place || left == nullptr || left == &target) {
		return Error::BUG;
	}
	const project::TrackId leaving{left->id().value_or(0)};
	opening = keyed_from(opening, leaving);
	const project::ClipId id{clip.id()};
	Action* in = nullptr;
	bool opened = false;
	const auto in_step = [&](ReversibleEdit& edit) {
		if (!std::exchange(opened, true)) {
			return apply(ctx, edit, opening, &in);
		}
		return opening.run ? apply(ctx, edit, in, *opening.run) : apply(ctx, edit, in);
	};
	const auto done = [&](Error error) {
		if (step != nullptr) {
			*step = in;
		}
		return error;
	};

	// A target new to the song is listed at its start, as Song::addOutput lists one: the arrangement scrolls a row,
	// so the tracks already there stay still
	const bool listed = target.id() && ctx.model.topology.track(project::TrackId{*target.id()}) != nullptr;
	const project::TrackId to = listed ? project::TrackId{*target.id()} : park_new_output(ctx.song, target);
	if (!listed) {
		CreateTrack create{to, 0};
		if (const Error error = in_step(create); error != Error::NONE) {
			return done(error);
		}
		ctx.song.persistentView.arrangementYScroll++;
	}

	if (left->type == OutputType::KIT || target.type == OutputType::KIT) {
		// A kit's rows are its drums: the clip goes as a copy in its place, on the target's track, and the original is
		// removed and kept for the undo
		const model::ClipLaunch launch = model::clip_writes::launch_of(ctx.song, id).value_or(model::ClipLaunch{});
		AddClip copy{to, place->list, place->index, id};
		if (const Error error = in_step(copy); error != Error::NONE) {
			return done(error);
		}
		RemoveClip remove{id};
		if (const Error error = in_step(remove); error != Error::NONE) {
			return done(error);
		}
		ClipLaunchHandOver hand_over{id, *copy.id(), launch, true};
		if (const Error error = in_step(hand_over); error != Error::NONE) {
			return done(error);
		}
	}
	else {
		SetClipTrack move{id, to};
		if (const Error error = in_step(move); error != Error::NONE) {
			return done(error);
		}
	}

	// The track left with no clips goes, as Song::deleteOrHibernateOutputIfNoClips takes it
	const auto has_clip = [&](const ClipArray& clips) {
		for (std::size_t i = 0; i < clips.size(); ++i) {
			if (clips[i]->output == left) {
				return true;
			}
		}
		return false;
	};
	if (!has_clip(ctx.song.live.clips.session_clips) && !has_clip(ctx.song.live.clips.arrangement_only_clips)) {
		DeleteTrack remove{leaving};
		if (const Error error = in_step(remove); error != Error::NONE) {
			return done(error);
		}
	}
	if (!listed && in != nullptr) {
		actionLogger.updateAction(in); // a redo scrolls as the gesture did
	}
	return done(Error::NONE);
}

std::expected<::AudioOutput*, Error> convert_to_audio(Context& ctx, ::Output& old, ::InstrumentClip* clip,
                                                      StepOpening opening) {
	if (old.type == OutputType::AUDIO || !old.id()) {
		return std::unexpected(Error::BUG);
	}
	const std::optional<ClipPlace> place = clip != nullptr ? place_of(ctx.song, *clip) : std::nullopt;
	if (clip != nullptr && (!place || clip->output != &old)) {
		return std::unexpected(Error::BUG);
	}
	::AudioOutput* const audio = ctx.song.createNewAudioOutput(nullptr, false); // a new track's, unlisted
	if (audio == nullptr) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	const project::TrackId to = park_new_output(ctx.song, *audio);
	Action* in = nullptr;
	bool opened = false;
	const auto in_step = [&](ReversibleEdit& edit) {
		if (!std::exchange(opened, true)) {
			return apply(ctx, edit, opening, &in);
		}
		return opening.run ? apply(ctx, edit, in, *opening.run) : apply(ctx, edit, in);
	};
	// The clip is made before its instrument clip leaves the list, which it takes its timing from; its mute command
	// comes over in the step (the hand-over's)
	::AudioClip* const made = clip != nullptr ? ctx.song.makeAudioClipFrom(*clip, *audio, false) : nullptr;
	if (clip != nullptr && made == nullptr) {
		return std::unexpected(Error::INSUFFICIENT_RAM); // nothing done: the audio output waits unheld in the pool
	}
	// A failure leaves what it did undoable in the step; an edit with no step to record into broke the history
	// (kTrackStep's break_history_without_step). The audio clip, made but not handed in, goes
	const auto failed = [&](Error error) -> std::expected<::AudioOutput*, Error> {
		if (made != nullptr) {
			ctx.song.deleteClipObject(made, false, InstrumentRemoval::NONE);
		}
		return std::unexpected(error);
	};
	const project::ClipId original{clip != nullptr ? clip->id() : 0};
	const model::ClipLaunch back = clip != nullptr
	                                   ? model::clip_writes::launch_of(ctx.song, original).value_or(model::ClipLaunch{})
	                                   : model::ClipLaunch{};
	model::ClipLaunch launch = back;
	// While playing, the audio clip of a playing clip starts silent, unsoloed (Song::makeAudioClipFrom); the undo gives
	// the original its own launch state back
	if (clip != nullptr && playbackHandler.playbackState && ctx.song.isClipActive(clip)) {
		launch.active_if_no_solo = false;
		launch.soloing = false;
	}
	if (clip != nullptr) {
		// The instrument clip leaves the list, kept for the undo: the track then has no clips for the replace to move
		RemoveClip remove{original};
		if (const Error error = in_step(remove); error != Error::NONE) {
			return failed(error);
		}
	}
	ReplaceTrack replace{project::TrackId{*old.id()}, to};
	if (const Error error = in_step(replace); error != Error::NONE) {
		return failed(error);
	}
	if (in != nullptr) {
		lead_newest_pairs(*in); // the tracks go back before the clips the step listed or took away
	}
	if (made == nullptr) {
		ctx.song.setupWokenOutput(*audio); // with no clip to play, it is set up as a woken track is
		return audio;
	}
	const std::expected<project::ClipId, Error> added = hand_in(ctx, *made, place->list, place->index, in);
	if (!added) {
		return std::unexpected(added.error()); // hand_in let go of the clip
	}
	ClipLaunchHandOver hand_over{original, *added, launch, true, back};
	if (const Error error = in_step(hand_over); error != Error::NONE) {
		return std::unexpected(error);
	}
	return audio;
}

std::optional<ClipPlace> place_of(const ::Song& song, const ::Clip& clip) {
	if (const int32_t at = song.live.clips.session_clips.getIndexForClip(&clip); at >= 0) {
		return ClipPlace{.list = model::ClipList::SESSION, .index = at};
	}
	if (const int32_t at = song.live.clips.arrangement_only_clips.getIndexForClip(&clip); at >= 0) {
		return ClipPlace{.list = model::ClipList::ARRANGEMENT_ONLY, .index = at};
	}
	return std::nullopt;
}

::Clip* clip_at(const ::Song& song, const std::optional<ClipPlace>& place) {
	if (!place) {
		return nullptr;
	}
	const ClipArray& clips = place->list == model::ClipList::SESSION ? song.live.clips.session_clips
	                                                                 : song.live.clips.arrangement_only_clips;
	return place->index >= 0 && place->index < std::ssize(clips) ? clips[place->index] : nullptr;
}

project::TrackId park_new_output(::Song& song, ::Output& output) {
	if (!song.live.parked.is_parked(output)) {
		song.claimOutputId(output);
		song.live.parked.hand_in(output); // never listed: nothing to put to sleep
	}
	return project::TrackId{*output.id()};
}

} // namespace deluge::edits
