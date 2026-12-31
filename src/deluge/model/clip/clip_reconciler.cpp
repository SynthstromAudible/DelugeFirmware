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

#include "model/clip/clip_reconciler.h"

#include "base/error.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_follow.h"
#include "libdeluge/system.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/arp_record.h"
#include "project/capture_stores.h"
#include "project/containers.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "util/notify.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::model {
namespace {

using project::ClipId;
using project::ClipPlaces;

/// Every clip of @p song's runtime lists.
[[nodiscard]] std::vector<::Clip*> runtime_clips(::Song& song) {
	std::vector<::Clip*> clips;
	for (const ClipArray* array : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		clips.insert(clips.end(), array->begin(), array->end());
	}
	return clips;
}

[[nodiscard]] ::Clip* find(std::span<::Clip* const> clips, ClipId id) {
	const auto at = std::ranges::find_if(clips, [&](const ::Clip* clip) { return ClipId{clip->id()} == id; });
	return at != clips.end() ? *at : nullptr;
}

/// Takes the clip kept for @p id, its engine following its record (a restore while no list held it wrote only the
/// record): one its removal detached goes back onto its output, stopped; a made clip comes as its maker left it (a
/// take's plays on). nullptr when none is kept or it cannot go back.
::Clip* take_back(::Song& song, ClipId id) {
	const std::optional<ClipLaunch> launch = song.live.unlisted_clips.launch_at_removal(id);
	const auto [clip, detached] = song.live.unlisted_clips.take(id);
	if (clip != nullptr) {
		bridge::project_clip_fields(song, *clip);
	}
	if (clip == nullptr || !detached) {
		return clip;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (clip->undoDetachmentFromOutput(setupModelStackWithTimelineCounter(memory, &song, clip)) != Error::NONE) {
		song.live.unlisted_clips.keep(id, clip, launch);
		return nullptr;
	}
	clip->activeIfNoSolo = false;
	clip->setArmState(ArmState::OFF);
	return clip;
}

/// A clone of @p source under @p id, on the source's output; nullptr when there is no memory for it. The clone's own
/// records are fresh: no step holds them, as undoing its place keeps the clip whole and a redo takes it back so.
::Clip* clone_of(::Song& song, ::Clip& source, ClipId id) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, &source);
	const edits::RecordNothing fresh{song.project};
	if (source.clone(stack, false, std::to_underlying(id)) != Error::NONE) {
		return nullptr;
	}
	return static_cast<::Clip*>(stack->getTimelineCounter());
}

/// Takes @p clip out of the session's play: unsoloed and stopped (the write that took it out cleared the session macros
/// that launched it, or the restore put them back as they were).
void leave_session(::Song& song, ::Clip& clip) {
	if (clip.soloingInSessionMode) {
		session.unsoloClip(&clip);
	}
	if (clip.isActiveOnOutput() && playbackHandler.isEitherClockActive()) {
		clip.expectNoFurtherTicks(&song);
	}
	clip.activeIfNoSolo = false;
}

/// Stops @p clip, still in its list (unsoloing reads the session's clips).
void stop(::Song& song, ::Clip& clip) {
	if (song.getCurrentClip() == &clip) {
		song.runtimeView.currentClip = nullptr; // not setCurrentClip(): that would keep it as the previous clip
	}
	clip.stopAllNotesPlaying(&song);
	midiFollow.removeClip(&clip);
	clip.abortRecording();
	clip.setArmState(ArmState::OFF);
	leave_session(song, clip);
}

/// A clip whose place went, stopped and still to be kept unlisted, with how it played as it went.
struct Dropped {
	::Clip* clip;
	std::optional<ClipLaunch> launch;
};

/// Stops @p clip, whose place is gone, and adds it to @p dropped with how it played until now.
void stop_removed(::Song& song, ::Clip& clip, std::vector<Dropped>& dropped) {
	std::optional<ClipLaunch> launch = clip_writes::launch_of(song, ClipId{clip.id()});
	stop(song, clip);
	dropped.push_back({.clip = &clip, .launch = launch});
}

/// Detaches @p clip, out of the lists, from its output, keeping the output and its rows' drums named so it can go back;
/// the output then picks its active clip among the clips still listed.
void detach(::Song& song, ::Clip& clip) {
	Output* output = clip.output;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	clip.detachFromOutput(setupModelStackWithTimelineCounter(memory, &song, &clip), false, false, true);
	if (output == nullptr || song.live.parked.has(*output) || output->getActiveClip() != nullptr) {
		return; // a pooled output plays no clip
	}
	// Another of its instances' clips, as its records hold them, else a session clip: the published table follows the
	// records once the reconcile is done, and may still name this clip (a redo taking out an instance and its clip)
	Clip* next = nullptr;
	for (const InstanceView instance : records_of(song, *output)) {
		if (instance.clip != nullptr && instance.clip != &clip) {
			next = instance.clip;
			break;
		}
	}
	if (next == nullptr) {
		if (Clip* session = song.getSessionClipWithOutput(output); session != &clip) {
			next = session;
		}
	}
	ModelStack* stack = setupModelStackWithSong(memory, &song);
	if (next != nullptr) {
		output->setActiveClip(stack->addTimelineCounter(next));
	}
	else {
		output->setupWithoutActiveClip(stack);
	}
}

/// Room in @p array for @p count clips.
[[nodiscard]] bool room_for(ClipArray& array, size_t count) {
	return count <= array.size() || array.reserveExtra(static_cast<int32_t>(count - array.size())).has_value();
}

/// Gives @p array exactly @p clips, in order (room made beforehand); nothing when it holds them already.
void set_list(ClipArray& array, std::span<::Clip* const> clips) {
	if (std::ranges::equal(array, clips)) {
		return;
	}
	array.clear();
	for (::Clip* clip : clips) {
		(void)array.insertClipAt(clip, static_cast<int32_t>(array.size())); // reserved above
	}
}

} // namespace

void clone_source(::Song& song, ClipId clip, ClipId source) {
	song.live.clip_stage.clone_sources.emplace_back(clip, source);
}

namespace {

/// Makes the runtime lists match the places, after a write or a restore changed those of @p written: a clip placed
/// that the runtime lacks is taken back or made, one of @p written the runtime lists with no place is stopped and kept
/// unlisted, and both lists take the places' order. A copy made on another track than its source's joins @p moves.
void match_lists(::Song& song, ClipStagePending& pending, std::span<const ClipId> written,
                 std::vector<ClipMove>& moves) {
	const auto sources = std::exchange(pending.clone_sources, {});
	ClipPlaces& places = song.project.clip_places;
	// Room first, so nothing below is left half done: with none, the records go back to what the runtime holds
	if (!room_for(song.live.clips.session_clips, places.session().size())
	    || !room_for(song.live.clips.arrangement_only_clips, places.arrangement_only().size())) {
		clip_writes::adopt_all(song);
		return;
	}
	const std::vector<::Clip*> before = runtime_clips(song);
	std::vector<::Clip*> brought;

	const auto make = [&](ClipId id) -> ::Clip* {
		// In a revert, detached from an output not listed or adopted yet, or with no params there to take yet: the
		// pairs that list it, or hold its lanes there, come later in the same revert (a kit swap's copy, redone), and
		// then this. Outside a revert nothing more is coming: it is taken back, or left unmade, now. A made clip holds
		// its own params and goes back as its maker left it; a MIDI or CV clip takes no parked lanes.
		if (const UnlistedClip* kept = song.live.unlisted_clips.find(id);
		    project::current_lane_write() == project::LaneWrite::Undo && kept != nullptr && kept->detached
		    && kept->clip->output != nullptr
		    && (song.getOutputIndex(kept->clip->output) < 0 || kept->clip->output->doc() == nullptr
		        || (kept->clip->output->type != OutputType::MIDI_OUT && kept->clip->output->type != OutputType::CV
		            && !bridge::can_take_parked(song, bridge::ParamOwner{kept->clip->output}, *kept->clip)))) {
			pending.waiting.push_back(id);
			return nullptr;
		}
		if (::Clip* clip = take_back(song, id); clip != nullptr) {
			brought.push_back(clip);
			return clip;
		}
		const auto source = std::ranges::find(sources, id, &std::pair<ClipId, ClipId>::first);
#if ALPHA_OR_BETA_VERSION
		// The records name a clip that is neither kept nor to be cloned: a runtime list writer did not record
		deluge::contract::check(source != sources.end(), "E482"_f);
#endif
		::Clip* original = source != sources.end() ? find(before, source->second) : nullptr;
		::Clip* clip = original != nullptr ? clone_of(song, *original, id) : nullptr;
		if (clip != nullptr) {
			brought.push_back(clip);
			// A copy on another track than its source's moves there once listed
			const std::optional<project::TrackId> track = places.track_of(id);
			if (track && clip->output != nullptr && clip->output->id() != std::to_underlying(*track)) {
				moves.push_back({.clip = id, .copy = true});
			}
		}
		return clip;
	};
	// The places' clips in order, each found or made; one there is nothing to make from leaves the model, which follows
	// what the runtime can hold
	std::vector<ClipId> unmade;
	const auto wanted = [&](std::span<const ClipId> ids) {
		std::vector<::Clip*> clips;
		for (const ClipId id : ids) {
			::Clip* clip = find(before, id);
			clip = clip != nullptr ? clip : make(id);
			if (clip == nullptr) {
				if (!std::ranges::contains(pending.waiting, id)) {
					unmade.push_back(id);
				}
				continue;
			}
			clips.push_back(clip);
		}
		return clips;
	};
	const std::vector<::Clip*> session_list = wanted(places.session());
	const std::vector<::Clip*> arrangement_list = wanted(places.arrangement_only());
	if (!unmade.empty()) {
		const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime};  // the model follows the runtime
		const deluge::edits::Shield<project::ClipPlaceRecords> shield{song.project}; // no step holds the follow
		for (const ClipId id : unmade) {
			places.erase(id, deluge::edits::sink<project::ClipPlaceRecords>(song.project));
		}
	}
	(void)places.take_written(); // those erases leave the lists as they are matched here

	std::vector<Dropped> dropped;
	for (::Clip* clip : before) {
		const ClipId id{clip->id()};
		const project::ClipPlace* place = places.find(id);
		if (place == nullptr && std::ranges::contains(written, id)) {
			stop_removed(song, *clip, dropped);
		}
		else if (place != nullptr && place->list == project::ClipList::ArrangementOnly
		         && song.live.clips.session_clips.getIndexForClip(clip) >= 0) {
			leave_session(song, *clip); // a deleted session clip its arrangement instances still play
		}
	}
	{
		// Both lists whole, at once: the render walks them, and a clip moving between them is in one (room made above,
		// so nothing allocates here)
		AudioExcludedSection section;
		set_list(song.live.clips.session_clips, session_list);
		set_list(song.live.clips.arrangement_only_clips, arrangement_list);
	}
	for (const auto& [clip, launch] : dropped) {
		detach(song, *clip);
		song.live.unlisted_clips.keep(ClipId{clip->id()}, clip, launch);
	}

	for (::Clip* clip : brought) {
		if (clip->output != nullptr && clip->output->getActiveClip() == nullptr) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, &song, clip));
		}
	}
}

/// Moves each of @p moved whose runtime output is not its records' track onto that track's output: its params go with
/// it, and the output it left picks another active clip. An instrument a restore moved clips back onto then takes up
/// the play: an arrangement instance playing one of them resumes, or its session clip is the active one, positioned.
void move_clips(::Song& song, const std::vector<ClipMove>& moved) {
	std::vector<std::pair<Output*, InstrumentClip*>> favoured; // the first clip moved onto each output
	std::vector<Instrument*> restored;                         // each instrument a restore moved clips back onto
	for (const ClipMove& move : moved) {
		const ClipId id = move.clip;
		::Clip* clip = song.clipForId(std::to_underlying(id));
		const std::optional<project::TrackId> track = song.project.clip_places.track_of(id);
		Output* target = track ? song.outputForId(std::to_underlying(*track)) : nullptr;
		Output* left = clip != nullptr ? clip->output : nullptr;
		if (left == nullptr || target == nullptr || left == target
		    || (clip->type == ClipType::AUDIO) != (target->type == OutputType::AUDIO)) {
			continue;
		}
		// A kit's rows are its drums: a clip moves to or from a kit only as a copy (edits::replace_track's swap)
		deluge::contract::check(!(clip->type != ClipType::AUDIO && !move.copy
		                          && (left->type == OutputType::KIT || target->type == OutputType::KIT)),
		                        "E490"_f);
		const std::optional<project::ArpRecord> arp = clip->fields().values.arp;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStack* stack = setupModelStackWithSong(memory, &song);
		auto* const on_clip = stack->addTimelineCounter(clip);
		Error error = Error::NONE;
		if (clip->type == ClipType::AUDIO) {
			// The whole move, its param clone included: between the detach and setOutput the clip has no output, and
			// the render reads the clip's output and its voice sample
			AudioExcludedSection section;
			error = static_cast<AudioClip*>(clip)->changeOutput(on_clip, target);
		}
		else {
			// Its params backed up on the instrument it leaves, and found or cloned on the target: from the clip moved
			// onto the target before it when the target has none backed up
			auto* const instrument_clip = static_cast<InstrumentClip*>(clip);
			const auto at = std::ranges::find(favoured, target, &std::pair<Output*, InstrumentClip*>::first);
			error = instrument_clip->changeInstrument(
			    on_clip, static_cast<Instrument*>(target), nullptr, InstrumentRemoval::NONE,
			    at != favoured.end() ? at->second : nullptr, move.keep_rows_with_midi_input, true);
			if (at == favoured.end()) {
				favoured.emplace_back(target, instrument_clip);
			}
		}
		if (error != Error::NONE) {
			deluge::base::notify::notice(error); // on its new track with no params of its own, as the move left it
		}
		if (move.keeps_arp && clip->type == ClipType::INSTRUMENT) {
			bridge::put_clip_arp(song, *clip, arp); // the restore's, which the move to a synth replaced
			if (auto* instrument = static_cast<Instrument*>(target); !std::ranges::contains(restored, instrument)) {
				restored.push_back(instrument);
			}
		}
		if (song.live.parked.has(*left)) {
			continue; // a pooled output plays no clip (an undone run's later track, its clips moved back)
		}
		left->pickAnActiveClipIfPossible(stack, true);
		// An undo moves the clip back while its instance is still on the row it leaves, so the pick can take the clip
		// that is no longer the output's: it takes a session clip of its own instead, or none
		if (Clip* active = left->getActiveClip(); active != nullptr && active->output != left) {
			left->detachActiveClip(&song);
			if (Clip* own = song.getSessionClipWithOutput(left); own != nullptr) {
				left->setActiveClip(stack->addTimelineCounter(own));
			}
		}
	}
	for (Instrument* instrument : restored) {
		song.instrumentSwapped(instrument);
	}
}

/// Adds to @p moves each clip of @p written that no Edit moved and whose place names another track than its output's:
/// a restore put its place back there. A kit on either side is left: a clip reaches or leaves a kit only as a copy
/// (edits::replace_track's swap), so a kit swap's copy a restore names on the old track is one a later pair of the same
/// undo erases, and the original it stands for comes back on its own track.
void follow_restored_tracks(::Song& song, std::span<const ClipId> written, std::vector<ClipMove>& moves) {
	for (const ClipId id : written) {
		if (std::ranges::contains(moves, id, &ClipMove::clip)) {
			continue;
		}
		const ::Clip* clip = song.clipForId(std::to_underlying(id));
		const std::optional<project::TrackId> track = song.project.clip_places.track_of(id);
		if (clip == nullptr || !track || clip->output == nullptr
		    || clip->output->id() == std::optional{std::to_underlying(*track)}) {
			continue;
		}
		const Output* target = song.outputForId(std::to_underlying(*track));
		if (target != nullptr && clip->output->type != OutputType::KIT && target->type != OutputType::KIT) {
			moves.push_back({.clip = id, .keeps_arp = true});
		}
	}
}

} // namespace

void reconcile_clips(::Song& song) {
	ClipStagePending& pending = song.live.clip_stage;
	std::vector<ClipMove> moved = std::exchange(pending.moved, {});
	const std::vector<ClipId> waited = std::exchange(pending.waiting, {}); // listed now, or waiting again
	if (const project::model_vector<ClipId> written = song.project.clip_places.take_written();
	    !written.empty() || !waited.empty()) {
		match_lists(song, pending, written, moved);
		// A clip that waited follows its restored track as the written ones do
		std::vector<ClipId> restored{written.begin(), written.end()};
		for (const ClipId id : waited) {
			if (!std::ranges::contains(restored, id)) {
				restored.push_back(id);
			}
		}
		follow_restored_tracks(song, restored, moved);
	}
	move_clips(song, moved);
}

void settle_waiting_clips(::Song& song) {
	if (song.live.clip_stage.waiting.empty()) {
		return;
	}
	// Its end reconciles (or an outer operation's, which ends later), outside the revert: nothing waits there, so the
	// topology, which publishes only once every placed clip is listed, publishes again
	const RecordOperation operation{song};
}

} // namespace deluge::model
