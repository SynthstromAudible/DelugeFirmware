/// @file
/// @brief The session's model edits (`session_model.h`): the bodies the session's create, clone, remove, convert,
///        overdub and arrangement-insert gestures run, one copy for every caller.

#include "model/session/session_model.h"
#include "model/edits/track_edits.h"

#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/new_colour.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_colour.h"
#include "model/edits/setting_edit.h"
#include "model/edits/setting_step.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/clips.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/media_pool.h"
#include "model/project_bridge/song_live.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "model/song/song_view_state.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_snapshot.h"
#include "modulation/action/action_type.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/next_free_channel.h"
#include "project/play_request.h"
#include "project/topology/ids.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "util/outcome.h"

import std.compat;
import deluge.base.text.number_format;
import deluge.serialization.value;

namespace deluge::model::session_model {

namespace {

using base::notify::FollowUp;
using base::notify::kNoId;
using base::notify::OutcomeKind;
using base::notify::Refusal;
using base::notify::RefusalOutcome;
using base::notify::Where;

/// @brief Refused for @p why, the UI told.
[[nodiscard]] std::unexpected<EditRefusal> refuse(EditRefusal why) {
	outcome::raise(OutcomeKind::SessionEditRefused, RefusalOutcome{static_cast<uint8_t>(why)});
	return std::unexpected{why};
}

[[nodiscard]] std::unexpected<EditRefusal> out_of_ram() {
	outcome::failed(Error::INSUFFICIENT_RAM, Where::SessionEdit);
	return std::unexpected{EditRefusal::InsufficientRam};
}

/// @brief The UI told of an edit that went on despite @p what.
void noted(Refusal what) {
	outcome::raise(OutcomeKind::SessionEditNoted, RefusalOutcome{static_cast<uint8_t>(what)});
}

/// @return @p clip's id, or none for no clip.
uint32_t id_of(const ::Clip* clip) {
	return clip != nullptr ? clip->id() : kNoId;
}

/// @brief @p output, made or woken for a new track, listed at @p place in the song's order by a CreateTrack, one undo
///        step; the first place scrolls the arrangement a row, as a track added at the start always has. A grid's new
///        track (@p hue) has its hue first, so the step's records hold it.
/// @return The step it opened; null when none could (the history broken).
Action* create_track_step(Output& output, int32_t place, bool hue) {
	if (hue) {
		give_track_a_hue(output);
	}
	edits::Context ctx{*currentSong, currentSong->project};
	edits::CreateTrack create{edits::park_new_output(*currentSong, output), place};
	Action* step = nullptr;
	if (edits::apply(ctx, create, edits::kTrackStep, &step) == Error::NONE && place <= 0) {
		currentSong->persistentView.arrangementYScroll++;
		if (step != nullptr) {
			actionLogger.updateAction(step); // a redo scrolls as the gesture did
		}
	}
	return step;
}

/// @brief The preset @p acquired holds, put on @p clip: on a new track (@p copy_drums_from_clip: the clip keeps its
///        drums and takes the instrument whole) or by changing the clip's instrument.
Error set_preset(InstrumentClip* clip, OutputType type, bool* already_in_song, bool copy_drums_from_clip,
                 const storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		return acquired.error;
	}
	Instrument* instrument = acquired.instrument;
	*already_in_song = acquired.alreadyInSong;
	if (acquired.wasHibernating) {
		currentSong->removeInstrumentFromHibernationList(instrument);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(clip);
	if (copy_drums_from_clip) {
		Error error = clip->setAudioInstrument(instrument, currentSong, true, nullptr);
		if (error != Error::NONE) {
			// Most likely INSUFFICIENT_RAM loading the kit's samples: the instrument goes back where it came from
			// (deleted, or hibernating if edited); one already in the song is left alone, and a preset parsed from a
			// file is released by its delivery.
			if (!*already_in_song && !acquired.loadedFromFile) {
				currentSong->deleteOrAddToHibernationListOutput(instrument);
			}
			return error;
		}
		if (type == OutputType::KIT) {
			clip->setupAsNewKitClipIfNecessary(stack);
		}
		return Error::NONE;
	}
	if (clip->changeInstrument(stack, instrument, nullptr, InstrumentRemoval::NONE) != Error::NONE) {
		noted(Refusal::SwitchingToTrackFailed);
	}
	if (instrument->type == OutputType::KIT) {
		clip->yScroll = 0;
	}
	return Error::NONE;
}

/// @brief @p clip on a new audio track, made at the start of the song's order in a new track step (in @p step; null
///        when none opened), with its hue first for a grid (@p hue).
bool new_track_for_audio_clip(AudioClip& clip, Action** step, bool hue) {
	AudioOutput* output = currentSong->createNewAudioOutput(nullptr, false);
	if (output == nullptr) {
		return false;
	}
	*step = create_track_step(*output, 0, hue);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	clip.setOutput(setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&clip), output);
	return true;
}

/// @brief @p clip on a new track of @p type (a synth's or kit's from the preset @p acquired holds), made at the start
///        of the song's order in a new track step (in @p step; null when none opened, or the track was in the song),
///        with its hue first for a grid (@p hue).
bool new_track_for_instrument_clip(OutputType type, InstrumentClip& clip, bool copy_drums_from_clip,
                                   const storage::AcquireResult* acquired, Action** step, bool hue) {
	bool already_in_song = false;
	if (type == OutputType::SYNTH || type == OutputType::KIT) {
		// A synth or kit track is made from a preset something else acquired: the preset acquirer for a gesture, the
		// fixture loader for a scenario. Nothing walks the card from here.
		if (acquired == nullptr) {
			return false;
		}
		const Error error = set_preset(&clip, type, &already_in_song, copy_drums_from_clip, *acquired);
		if (error != Error::NONE || already_in_song) {
			if (error != Error::NONE) {
				outcome::failed(error, Where::SessionEdit);
			}
			return false;
		}
	}
	else if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		clip.output = currentSong->getNonAudioInstrumentToSwitchTo(type, Availability::INSTRUMENT_UNUSED, 0, -1,
		                                                           &already_in_song);
		bridge::mark_topology_dirty();
		if (clip.output == nullptr) {
			return false;
		}
		if (const Error error = clip.setNonAudioInstrument(static_cast<Instrument*>(clip.output), currentSong);
		    error != Error::NONE) {
			outcome::failed(error, Where::SessionEdit);
			return false;
		}
	}
	else {
		return false;
	}
	*step = already_in_song ? nullptr : create_track_step(*clip.output, 0, hue);
	if (clip.output->getActiveClip() == nullptr) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		clip.output->setActiveClip(setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&clip));
	}
	return true;
}

/// @brief A new clip's own state: a colour, stopped and unarmed; a bar long in the grid (and not playing), the
///        rows' zoomed width (at least a bar) otherwise; an audio clip's overdub cloning from the song's default.
void setup_new_clip(Clip& clip) {
	clip.setColourOffset(new_clip_colour(*currentSong, clip));
	clip.soloingInSessionMode = false;
	clip.wasActiveBefore = false;
	clip.isPendingOverdub = false;
	clip.isUnfinishedAutoOverdub = false;
	clip.setArmState(ArmState::OFF);
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		clip.setLoopLength(currentSong->getBarLength());
		clip.activeIfNoSolo = false;
	}
	else {
		const uint32_t shown = currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
		clip.setLoopLength(static_cast<int32_t>(std::max(shown, currentSong->getBarLength())));
		if (playbackHandler.playbackState
		    && (currentPlaybackMode == &arrangement || !playbackHandler.isEitherClockActive())) {
			clip.activeIfNoSolo = false;
		}
	}
	if (clip.type != ClipType::AUDIO) {
		return;
	}
	if (currentSong->defaultAudioClipOverdubOutputCloning == -1) {
		currentSong->defaultAudioClipOverdubOutputCloning = 1;
		for (Clip* other : currentSong->live.clips.session_clips) {
			if (other->type == ClipType::AUDIO && other->armedForRecording) {
				currentSong->defaultAudioClipOverdubOutputCloning =
				    static_cast<AudioClip*>(other)->overdubsShouldCloneOutput;
				break;
			}
		}
	}
	const project::LaneWriteScope fresh{project::LaneWrite::Fresh}; // the new clip's own record, before it is listed
	edits::audioClipSettingFor(
	    static_cast<AudioClip&>(clip), "overdubsShouldCloneAudioTrack",
	    serialization::Value::make_integer(currentSong->defaultAudioClipOverdubOutputCloning ? 1 : 0));
}

void resync_new_clip(Clip& clip, ModelStackWithTimelineCounter* stack) {
	if (session.hasPlaybackActive() && playbackHandler.isEitherClockActive() && currentSong->isClipActive(&clip)) {
		session.reSyncClip(stack, true);
	}
}

/// @brief @p clip, made with its own recipe, handed to the model at session index @p index under @p step (a new
///        track's); with none, in a clip step of its own (the history broken when none can open). On failure the
///        hand-in let go of it.
bool hand_in_clip(Clip& clip, int32_t index, Action* step) {
	edits::Context ctx{*currentSong, currentSong->project};
	const std::expected<project::ClipId, Error> handed =
	    step != nullptr ? edits::hand_in(ctx, clip, model::ClipList::SESSION, index, step)
		                : edits::hand_in(ctx, clip, model::ClipList::SESSION, index,
		                                 edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                                    .addition = ActionAddition::NOT_ALLOWED,
		                                                    .break_history_without_step = true},
		                                 nullptr);
	return handed.has_value();
}

/// @brief @p clip, made for a new session row, handed to the model at session index @p index (clamped; at the top it
///        takes the first clip's section and the rows scroll follows it, at the end the last clip's) under @p step (a
///        new track's; none opens a clip step of its own), and its play position synced. On failure the hand-in let
///        go of it.
bool hand_in_and_resync(Clip& clip, int32_t index, Action* step) {
	auto& clips = currentSong->live.clips.session_clips;
	if (std::ssize(clips) == 0) {
		index = 0;
		clip.setSection(0);
	}
	else if (index <= 0) {
		index = 0;
		clip.setSection(clips[0]->section());
		currentSong->persistentView.songViewYScroll++;
	}
	else if (index >= std::ssize(clips)) {
		index = static_cast<int32_t>(std::ssize(clips));
		clip.setSection(clips[std::ssize(clips) - 1]->section());
	}
	if (!hand_in_clip(clip, index, step)) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	resync_new_clip(clip, setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&clip));
	return true;
}

/// @brief An identical copy of @p source, not yet in the session.
Clip* grid_clone(Clip& source) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&source);
	if (source.clone(stack, false) != Error::NONE) {
		outcome::failed(Error::INSUFFICIENT_RAM, Where::SessionEdit);
		return nullptr;
	}
	return static_cast<Clip*>(stack->getTimelineCounter());
}

/// @brief @p target named after @p source: its name, or with a number appended (from 2, or from the number the
///        name ends in) until no clip on @p output has it.
void copy_clip_name(const Clip& source, Clip& target, Output& output) {
	if (source.name.empty()) {
		return;
	}
	std::string name = source.name;
	const size_t whole = name.size();
	size_t stem = whole;
	while (stem > 0 && std::isdigit(static_cast<unsigned char>(name[stem - 1])) != 0) {
		stem--;
	}
	int32_t counter = stem < whole ? std::atoi(name.c_str() + stem) : 2;
	while (output.getClipFromName(name.c_str()) != nullptr) {
		name.resize(stem);
		name += deluge::base::text::int_text(counter++);
	}
	edits::clipSettingFor(target, "name", serialization::Value::make_text(std::string{name}));
}

} // namespace

namespace {

/// @brief A new instrument clip on a new track, in the session at @p index when there is one; the track's step (null
///        when none opened) in @p step, for the clip to join; a grid's track (@p hue) with its hue.
std::expected<Clip*, EditRefusal> make_instrument_clip(OutputType type, std::optional<int32_t> index,
                                                       const storage::AcquireResult* acquired, Action** step,
                                                       bool hue) {
	void* memory = memory::alloc_fast(sizeof(InstrumentClip));
	if (memory == nullptr) {
		return out_of_ram();
	}
	auto* clip = new (memory) InstrumentClip(*currentSong);
	if (!new_track_for_instrument_clip(type, *clip, true, acquired, step, hue)) {
		clip->~InstrumentClip();
		delugeDealloc(memory);
		return std::unexpected{EditRefusal::NothingThere};
	}
	setup_new_clip(*clip);
	if (index && !hand_in_and_resync(*clip, *index, *step)) {
		return out_of_ram(); // the hand-in let go of the clip
	}
	return clip;
}

/// @brief A new audio clip on a new audio track, placed as make_instrument_clip's.
std::expected<Clip*, EditRefusal> make_audio_clip(std::optional<int32_t> index, Action** step, bool hue) {
	void* memory = memory::alloc_fast(sizeof(AudioClip));
	if (memory == nullptr) {
		return out_of_ram();
	}
	auto* clip = new (memory) AudioClip(*currentSong);
	if (!new_track_for_audio_clip(*clip, step, hue)) {
		clip->~AudioClip();
		delugeDealloc(memory);
		return out_of_ram();
	}
	setup_new_clip(*clip);
	if (index && !hand_in_and_resync(*clip, *index, *step)) {
		return out_of_ram(); // the hand-in let go of the clip
	}
	return clip;
}

} // namespace

std::expected<Clip*, EditRefusal> create_instrument_clip(OutputType type, std::optional<int32_t> index,
                                                         const storage::AcquireResult* acquired) {
	Action* step = nullptr;
	return make_instrument_clip(type, index, acquired, &step, false);
}

std::expected<Clip*, EditRefusal> create_audio_clip(std::optional<int32_t> index) {
	Action* step = nullptr;
	return make_audio_clip(index, &step, false);
}

std::expected<Clip*, EditRefusal> clone_rows(Clip& source, int32_t index, bool above) {
	if (source.getCurrentlyRecordingLinearly()) {
		return refuse(EditRefusal::RecordingInProgress);
	}
	auto& clips = currentSong->live.clips.session_clips;
	if (above) {
		index++;
	}
	index = std::clamp<int32_t>(index, 0, static_cast<int32_t>(std::ssize(clips)));
	// One undo step: the clips stage makes the clone, under the id the Edit minted.
	edits::Context ctx{*currentSong, currentSong->project};
	edits::AddClip clone{project::TrackId{source.output->id().value_or(0)}, model::ClipList::SESSION, index,
	                     project::ClipId{source.id()}};
	const Error error =
	    edits::apply(ctx, clone, edits::StepOpening{ActionType::CLIP_EDIT, ActionAddition::NOT_ALLOWED});
	Clip* const clip =
	    error == Error::NONE && clone.id() ? currentSong->clipForId(std::to_underlying(*clone.id())) : nullptr;
	if (clip == nullptr) {
		return out_of_ram();
	}
	if (above) {
		currentSong->persistentView.songViewYScroll++;
	}
	clip->setSection(static_cast<uint8_t>((clip->section() + 1) % kMaxNumSections));
	copy_clip_name(source, *clip, *source.output);
	return clip;
}

std::expected<void, EditRefusal> remove_clip(Clip& clip, bool gesture) {
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E373", "H373");
	auto& clips = currentSong->live.clips.session_clips;
	const int32_t index = clips.getIndexForClip(&clip);
	// The last real session clip may not go. Pending overdubs do not count: they go when playback stops, which would
	// leave the song with none.
	const bool another_remains =
	    std::ranges::any_of(clips, [&](Clip* other) { return other != &clip && !other->isPendingOverdub; });
	if (std::ssize(clips) == 1 || (!clip.isPendingOverdub && !another_remains)) {
		return refuse(EditRefusal::FinalClip);
	}
	if (&clip == currentSong->getSyncScalingClip()) {
		outcome::raise(OutcomeKind::SyncScalingChanged);
		return std::unexpected{EditRefusal::SyncScalingClip};
	}
	clip.stopAllNotesPlaying(currentSong); // any MIDI-controlled auditioning or stuck notes
	midiFollow.removeClip(&clip);
	currentSong->removeSessionClip(&clip, index, false, gesture);
	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session) {
		session.launchSchedulingMightNeedCancelling();
	}
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E067", "H067");
	return {};
}

std::expected<Clip*, EditRefusal> convert_to_audio(Clip& clip) {
	if (clip.type != ClipType::INSTRUMENT) {
		return std::unexpected{EditRefusal::CantConvertType};
	}
	// A track with arrangement instances or another session clip does not become an audio track.
	if (clip.output->clipHasInstance(*currentSong, &clip)
	    || currentSong->getClipWithOutput(clip.output, false, &clip)) {
		return refuse(EditRefusal::InstrumentHasClips);
	}
	if (InstrumentClip::refusedForNotes(static_cast<InstrumentClip*>(&clip), nullptr)) {
		return std::unexpected{EditRefusal::NotEmpty};
	}
	// One step: the audio track takes the track's place, and its audio clip the clip's
	edits::Context ctx{*currentSong, currentSong->project};
	const std::optional<edits::ClipPlace> place = edits::place_of(*currentSong, clip);
	const std::expected<AudioOutput*, Error> converted =
	    edits::convert_to_audio(ctx, *clip.output, &static_cast<InstrumentClip&>(clip), edits::kTrackStep);
	if (!converted) {
		return converted.error() == Error::INSUFFICIENT_RAM ? out_of_ram() : std::unexpected{EditRefusal::NothingThere};
	}
	return edits::clip_at(*currentSong, place);
}

std::expected<Clip*, EditRefusal> pending_overdub(Clip& source, int32_t index, OverDubType nature) {
	if (currentSong->getPendingOverdubWithOutput(source.output) != nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return refuse(EditRefusal::RecordingToArrangement);
	}
	// A source recording linearly (not tempoless) is armed to stop.
	if (playbackHandler.isEitherClockActive() && source.getCurrentlyRecordingLinearly()
	    && source.armState == ArmState::OFF) {
		// No pending overdub of its output exists (above), so the stop takes no clip out of the list: index holds
		session.apply({.kind = playback::LaunchCommand::Kind::TOGGLE,
		               .clip = project::ClipId{source.id()},
		               .button_latency = kInternalButtonPressLatency});
	}
	Clip* overdub = currentSong->createPendingNextOverdubBelowClip(&source, index, nature);
	if (overdub == nullptr) {
		if (currentSong->anyClipsSoloing) {
			return refuse(EditRefusal::OverdubWhileSoloing);
		}
		return std::unexpected{EditRefusal::NothingThere};
	}
	session.scheduleOverdubToStartRecording(overdub, &source);
	if (playbackHandler.recording == RecordingMode::OFF) {
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.setLedStates();
	}
	// A tempoless recording ends now, and playback restarts.
	if (!playbackHandler.isEitherClockActive()) {
		playbackHandler.finishTempolessRecording(true, kInternalButtonPressLatency, false);
	}
	return overdub;
}

std::expected<ArrangementPlacement, EditRefusal>
insert_into_arrangement(Clip& clip, int32_t pressed_pos, int32_t pressed_y,
                        ui::scenes::bind::ArrangementEdits& arrangement) {
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return refuse(EditRefusal::RecordingToArrangement);
	}
	Output& output = *clip.output;
	const int32_t row_scroll = currentSong->getOutputIndex(&output) - pressed_y;
	currentSong->persistentView.arrangementYScroll = row_scroll;

	const int32_t length = clip.loopLength();
	const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
	int32_t start = pressed_pos;
	// After the instance before the pressed position if it reaches past it, then after each following one that starts
	// before the new instance would end: each time to the next zoom column after the instance it clears.
	const model::InstanceList instances = model::instances_of(*currentSong, output);
	const auto after = [zoom](const model::InstanceView& other) {
		return ((other.pos + other.length - 1) / zoom + 1) * zoom;
	};
	int32_t i = instances.first_at_or_after(start) - 1;
	if (i >= 0 && i < instances.size() && instances[i].pos + instances[i].length > start) {
		start = after(instances[i]);
	}
	for (++i; i >= 0 && i < instances.size() && instances[i].pos < start + length; ++i) {
		start = after(instances[i]);
	}
	if (start > kMaxSequenceLength - length) {
		return refuse(EditRefusal::BreachesMaxLength);
	}
	// The instance goes in whole (an error it met is reported), in an undo step of its own
	const std::expected<project::InstanceId, ::deluge::ui::scenes::bind::InstanceRefusal> placed =
	    arrangement.add_instance({.track = project::TrackId{output.id().value_or(0)}, .pos = start},
		                         project::ClipId{clip.id()}, length);
	if (!placed) {
		if (placed.error().error.has_value()) {
			outcome::failed(static_cast<Error>(placed.error().error->code), Where::SessionEdit);
		}
		return std::unexpected{placed.error().why};
	}
	return ArrangementPlacement{
	    .output_id = output.id().value_or(0),
	    .instance_id = static_cast<uint32_t>(*placed),
	    .pos = start,
	    .length = length,
	    .later_by = start - pressed_pos,
	    .row_scroll = row_scroll,
	};
}

void shift_clip_colour(Clip& clip, int8_t offset) {
	edits::Context ctx{*currentSong, currentSong->project};
	const project::ClipAddress address = *edits::clipAddressFor(clip);
	edits::SetClipColour edit{address, offset};
	// A run of nudges of one clip's colour is one step
	(void)edits::apply(ctx, edit,
	                   edits::setting_step(edits::setting_run(std::pair{address, std::string{"colourOffset"}})));
}

namespace {

std::expected<Clip*, EditRefusal> place_new_clip(Clip* clip, uint32_t section, Output* target_output, Clip* source,
                                                 const storage::AcquireResult* acquired, Action* step, bool new_track);

} // namespace

std::expected<Clip*, EditRefusal> grid_new_track(OutputType type, uint32_t section,
                                                 const storage::AcquireResult* acquired) {
	Action* step = nullptr; // the new track's, which the clip joins
	const std::expected<Clip*, EditRefusal> made =
	    type == OutputType::AUDIO ? make_audio_clip(std::nullopt, &step, true)
		                          : make_instrument_clip(type, std::nullopt, acquired, &step, true);
	if (!made) {
		return made;
	}
	return place_new_clip(*made, section, nullptr, nullptr, acquired, step, true);
}

namespace {

/// @brief The session redrawn for a song a landed preset changed, at a tick this wakes.
void redraw_landed() {
	base::notify::raise(base::notify::Dirty::OutputChanged);
	outcome::follow_up(FollowUp::ArmTickSoon);
}

} // namespace

void complete_new_track(OutputType type, int32_t index, const storage::AcquireResult* acquired) {
	if (create_instrument_clip(type, index, acquired)) {
		redraw_landed();
	}
}

void complete_change_output_type(OutputType type, Instrument* old, const storage::AcquireResult* acquired,
                                 const edits::StepOpening& opening) {
	Instrument* const instrument = acquired != nullptr ? currentSong->applyChangeOutputType(old, *acquired, opening)
	                                                   : currentSong->changeOutputType(old, type, opening);
	if (instrument != nullptr) {
		// The held clip has the new instrument now: its type blinks, and the knobs go on it.
		const uint32_t held = id_of(instrument->getActiveClip());
		outcome::raise(OutcomeKind::OutputTypeBlink,
		               base::notify::BlinkOutcome{static_cast<uint8_t>(instrument->type), held});
		outcome::follow_up(FollowUp::KnobsOnClip, held);
	}
	redraw_landed();
}

void complete_navigate(int32_t offset, Output* old, const storage::AcquireResult* acquired,
                       const edits::StepOpening& opening, const ::Clip* held) {
	const project::Channel before = deluge::model::output_swaps::channel_of(*old);
	Output* const output = acquired != nullptr ? currentSong->applyNavigateThroughPresets(static_cast<Instrument*>(old),
	                                                                                      *acquired, opening)
	                                           : currentSong->navigateThroughPresetsForInstrument(old, offset, opening);
	// A MIDI or CV track that moved channel blinks its type, and the screen names its new channel.
	if (acquired == nullptr && output == old && deluge::model::output_swaps::channel_of(*old) != before) {
		outcome::raise(OutcomeKind::OutputTypeBlink,
		               base::notify::BlinkOutcome{static_cast<uint8_t>(old->type), id_of(held)});
		redraw_landed();
	}
	if (output != old) {
		outcome::follow_up(FollowUp::KnobsOnClip, id_of(output->getActiveClip()));
		redraw_landed();
	}
}

void complete_new_track_clone(uint32_t section, Clip* source, const storage::AcquireResult* acquired) {
	(void)grid_create_clip(section, nullptr, source, acquired);
	noted(Refusal::Copied);
	redraw_landed();
}

void focus_clip(Clip* clip) {
	if (clip != nullptr) {
		currentSong->setCurrentClip(clip);
		outcome::follow_up(FollowUp::KnobsOnClip, clip->id());
		return;
	}
	// The knobs leave the clip a press held: a stutter on it ends with the press.
	outcome::follow_up(FollowUp::EndKnobsStutter);
	outcome::follow_up(FollowUp::KnobsOnSong);
}

bool record_arrangement(const project::PlayRequest& request) {
	if (playbackHandler.playbackState != 0) {
		return false;
	}
	Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
	// Recorded from the arranger's scroll, which the arranger's follow measures from.
	const int32_t start = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	outcome::follow_up(FollowUp::ArrangementPlaybackBegan, static_cast<uint32_t>(start));
	// Cleared before playback is set up or the new instances are placed.
	currentSong->clearArrangementBeyondPos(start, action);
	if (const Error error = currentSong->placeFirstInstancesOfActiveClips(start); error != Error::NONE) {
		outcome::failed(error, Where::SessionEdit);
		return false;
	}
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.setupPlaybackUsingInternalClock(request);
	arrangement.playbackStartedAtPos = start; // after playback is set up
	outcome::raise(OutcomeKind::RecordArmChanged, base::notify::FlagOutcome{true});
	return true;
}

bool end_arrangement_record() {
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT) {
		return false;
	}
	currentSong->endInstancesOfActiveClips(playbackHandler.getActualArrangementRecordPos());
	// Before getArrangementRecordPos(), which detaches the cloned clip.
	currentSong->resumeClipsClonedForArrangementRecording();
	playbackHandler.recording = RecordingMode::OFF;
	outcome::follow_up(FollowUp::RewriteViewLeds);
	playbackHandler.setLedStates();
	return true;
}

namespace {

constexpr float kHueStep = 22.5882352941f;
constexpr float kFirstHue = 192 - kHueStep + 1;
/// @brief The hue the last new track took (main's `lastColour`).
float last_hue = kFirstHue;

} // namespace

void give_track_a_hue(Output& output) {
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Fresh}; // a new track's first hue
	if (output.colour != 0) {
		return;
	}
	last_hue = std::fmod(last_hue + kHueStep + 192, 192);
	output.setColour(static_cast<int16_t>(last_hue));
}

void restart_track_hues() {
	last_hue = kFirstHue;
}

void give_tracks_hues() {
	// Tracks already in the song, shown in the grid: no step records their first hue, and the history stays
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Runtime};
	for (Clip* clip : currentSong->live.clips.session_clips) {
		give_track_a_hue(*clip->output);
	}
}

void set_layout(bool grid) {
	auto& v = currentSong->persistentView;
	if (grid) {
		give_tracks_hues();
		v.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		v.songGridScrollX = 0;
		v.songGridScrollY = 0;
	}
	else {
		v.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		v.songViewYScroll = static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips)) - kDisplayHeight;
	}
}

void scroll_grid(int32_t dx, int32_t dy) {
	auto& v = currentSong->persistentView;
	int32_t tracks = 0;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		tracks += output->getActiveClip() != nullptr ? 1 : 0;
	}
	v.songGridScrollY = std::clamp<int32_t>(v.songGridScrollY - dy, 0, kMaxNumSections - kDisplayHeight);
	v.songGridScrollX =
	    std::clamp<int32_t>(v.songGridScrollX + dx, 0, std::max<int32_t>(0, tracks - kDisplayWidth + 1));
}

bool move_clip(Clip& clip, int8_t direction) {
	auto& clips = currentSong->live.clips.session_clips;
	const int32_t from = clips.getIndexForClip(&clip);
	const int32_t to = from + direction;
	if (from < 0 || to < 0 || to >= std::ssize(clips)) {
		return false;
	}
	edits::Context ctx{*currentSong, currentSong->project};
	edits::MoveClip move{project::ClipId{clip.id()}, to};
	(void)edits::apply(ctx, move,
	                   edits::StepOpening{.type = ActionType::CLIP_EDIT,
	                                      .addition = ActionAddition::NOT_ALLOWED,
	                                      .break_history_without_step = true});
	return true;
}

std::expected<Clip*, EditRefusal> grid_create_clip(uint32_t section, Output* target_output, Clip* source,
                                                   const storage::AcquireResult* acquired) {
	if (source == nullptr) {
		return target_output != nullptr ? grid_create_clip_in_track(section, *target_output)
		                                : std::unexpected{EditRefusal::NothingThere};
	}
	if (target_output != nullptr
	    && (source->output->type == OutputType::AUDIO) != (target_output->type == OutputType::AUDIO)) {
		return refuse(EditRefusal::CantConvertType);
	}
	Clip* clip = grid_clone(*source);
	if (clip == nullptr) {
		return std::unexpected{EditRefusal::InsufficientRam};
	}
	copy_clip_name(*source, *clip, target_output != nullptr ? *target_output : *source->output);
	return grid_place_new_clip(clip, section, target_output, source, acquired);
}

std::expected<Clip*, EditRefusal> grid_create_clip_in_track(uint32_t section, Output& target_output) {
	Clip* source = nullptr;
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->output == &target_output) {
			source = clip;
			break;
		}
	}
	if (source == nullptr) {
		source = target_output.getActiveClip();
	}
	if (source == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	// A copy of the track's first clip, emptied.
	Clip* clip = grid_clone(*source);
	if (clip == nullptr) {
		return std::unexpected{EditRefusal::InsufficientRam};
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	// Cleared of everything, recording nothing: the clear is the new clip's recipe, before it reaches the model
	clip->clear(nullptr, stack, true, true);
	setup_new_clip(*clip);
	return grid_place_new_clip(clip, section, &target_output, nullptr, nullptr);
}

std::expected<Clip*, EditRefusal> grid_place_new_clip(Clip* clip, uint32_t section, Output* target_output, Clip* source,
                                                      const storage::AcquireResult* acquired) {
	return place_new_clip(clip, section, target_output, source, acquired, nullptr, false);
}

namespace {

/// @brief A copy's target audio track takes its source's settings and learned knobs, as one Edit of the copy's step:
///        its undo is the versions of the records it wrote (the source's too: a looper or sampler source becomes a
///        player).
class CloneAudioTrack final : public edits::ReversibleEdit {
public:
	CloneAudioTrack(AudioOutput& from, AudioOutput& to) : from_{from}, to_{to} {}
	[[nodiscard]] std::expected<edits::Inverse, Error> apply(edits::Context& ctx) override {
		to_.cloneFrom(&from_);
		bridge::cloneOutputMappings(from_, to_, ctx.song); // the learned knobs it cloned
		return edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	AudioOutput& from_;
	AudioOutput& to_;
};

/// @brief @p clip, a copy of @p source made on its track, handed in there at the session's top and moved onto
///        @p target, as one CLIP_EDIT step: an instrument copy by edits::move_clip_to_output (onto or off a kit, as a
///        copy of it in its place), an audio copy by a SetClipTrack after its target takes @p source's track settings.
/// @return The clip on @p target (an instrument copy moved onto or off a kit is a copy of @p clip); refused when the
///         hand-in failed, which let go of @p clip, or a failed move left no clip in its place.
std::expected<Clip*, EditRefusal> copy_onto_track(Clip& clip, Clip& source, Output& target) {
	edits::Context ctx{*currentSong, currentSong->project};
	Action* step = nullptr;
	if (!edits::hand_in(ctx, clip, model::ClipList::SESSION, 0,
	                    edits::StepOpening{.type = ActionType::CLIP_EDIT,
	                                       .addition = ActionAddition::NOT_ALLOWED,
	                                       .break_history_without_step = true},
	                    &step)
	         .has_value()) {
		return out_of_ram(); // the hand-in let go of the clip
	}
	if (clip.type == ClipType::INSTRUMENT) {
		const std::optional<edits::ClipPlace> place = edits::place_of(*currentSong, clip);
		const edits::StepOpening joining{.type = ActionType::CLIP_EDIT, .addition = ActionAddition::ALLOWED};
		if (edits::move_clip_to_output(ctx, static_cast<InstrumentClip&>(clip), target, joining) != Error::NONE) {
			noted(Refusal::SwitchingToTrackFailed);
		}
		// The clip in its place: the copy a kit move put there, or the clip itself
		Clip* const placed = edits::clip_at(*currentSong, place);
		if (placed == nullptr) {
			return std::unexpected{EditRefusal::NothingThere}; // a failed move took it out and put nothing back
		}
		if (target.type == OutputType::KIT && placed->type == ClipType::INSTRUMENT) {
			static_cast<InstrumentClip*>(placed)->yScroll = 0;
		}
		return placed;
	}
	if (target.type == OutputType::AUDIO && source.output->type == OutputType::AUDIO) {
		CloneAudioTrack clone{static_cast<AudioOutput&>(*source.output), static_cast<AudioOutput&>(target)};
		edits::SetClipTrack move{project::ClipId{clip.id()}, project::TrackId{target.id().value_or(0)}};
		// With no step (none could open, the history broken), the edits still land, held by none
		if (edits::apply(ctx, clone, step) != Error::NONE || edits::apply(ctx, move, step) != Error::NONE) {
			noted(Refusal::SwitchingToTrackFailed);
		}
	}
	return &clip;
}

/// @brief grid_place_new_clip(), the clip on a new track made in @p step when @p new_track (a grid new track's); a copy
///        onto the new-track column makes its track first, its clip joining that track's step.
std::expected<Clip*, EditRefusal> place_new_clip(Clip* clip, uint32_t section, Output* target_output, Clip* source,
                                                 const storage::AcquireResult* acquired, Action* step, bool new_track) {
	if (clip == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(clip);
	clip->setSection(static_cast<uint8_t>(section));
	if (clip->type == ClipType::INSTRUMENT) {
		static_cast<InstrumentClip*>(clip)->onKeyboardScreen = false;
	}
	// A copy onto the new-track column: its track first, a new track step the clip joins
	if (target_output == nullptr && source != nullptr) {
		if (source->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			if (!new_track_for_instrument_clip(source->output->type, *instrument_clip, false, acquired, &step, true)) {
				clip->~Clip();
				delugeDealloc(clip);
				return std::unexpected{EditRefusal::NothingThere};
			}
			target_output = instrument_clip->output;
			new_track = true;
		}
		else if (AudioOutput* output = currentSong->createNewAudioOutput(nullptr, false); output != nullptr) {
			output->cloneFrom(static_cast<AudioOutput*>(source->output));
			step = create_track_step(*output, 0, true);
			bridge::cloneOutputMappings(*source->output, *output, *currentSong); // the learned knobs it cloned
			static_cast<AudioClip*>(clip)->setOutput(stack, output);
			target_output = output;
			new_track = true;
		}
		else {
			noted(Refusal::SwitchingToTrackFailed);
		}
	}
	// A clip on a new track, or one that stays on its track, reaches the model by id, one undo step
	const bool other_track =
	    !new_track && source != nullptr && target_output != nullptr && target_output != source->output;
	if (!other_track) {
		if (!hand_in_clip(*clip, 0, step)) {
			return out_of_ram(); // the hand-in let go of the clip
		}
	}
	// A copy that goes to another track is handed in on its source's track, then moves there in the same step
	else if (std::expected<Clip*, EditRefusal> moved = copy_onto_track(*clip, *source, *target_output);
	         moved.has_value()) {
		clip = *moved;
		stack->setTimelineCounter(clip); // a copy in the clip's place, moved onto or off a kit
	}
	else {
		return std::unexpected{moved.error()};
	}
	resync_new_clip(*clip, stack);
	if (new_track && clip->output->getActiveClip() == nullptr) {
		clip->output->setActiveClip(stack);
	}
	currentSong->setCurrentClip(clip);
	// A new track in the grid has its hue before it is first drawn.
	give_track_a_hue(*clip->output);
	return clip;
}

} // namespace

} // namespace deluge::model::session_model
