/// @file
/// @brief The session's model edits (`session_model.h`) and the host's `SessionEdits` over them: the bodies legacy's
///        session view ran for its create, clone, remove, convert, overdub and arrangement-insert gestures, moved here
///        so the view and the session scene run one copy.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/ui.h"
#include "memory/heaps.h"
#include "model/edits/reversible_edit.h"
#include "model/topology/instance_list.h"
#include "modulation/action/action_type.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/playback_mode.h"
#include "project/lane_write_scope.h"

#include "gui/ui/shell_host/shell_host.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_host/output_blink.h"
#include "gui/ui/shell_host/output_swaps.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/arranger_root.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/new_colour.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/set_clip_colour.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/next_free_channel.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_menus.h"
#include "ui/scenes/services/follow.h"
#include "util/notify.h"
#include "util/string.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <new>
#include <optional>
#include <string>
#include <utility>

namespace deluge::gui::session_model {

namespace {

[[nodiscard]] std::unexpected<EditRefusal> refuse_with_popup(EditRefusal why, l10n::String text) {
	(void)deluge::base::notify::notice_popup(text, 0, false);
	return std::unexpected{why};
}

[[nodiscard]] std::unexpected<EditRefusal> out_of_ram() {
	deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
	return std::unexpected{EditRefusal::InsufficientRam};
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
		(void)deluge::base::notify::notice_popup(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED, 0, false);
	}
	if (instrument->type == OutputType::KIT) {
		clip->yScroll = 0;
	}
	return Error::NONE;
}

bool new_track_for_audio_clip(AudioClip& clip) {
	AudioOutput* output = currentSong->createNewAudioOutput();
	if (output == nullptr) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	clip.setOutput(setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&clip), output);
	return true;
}

bool new_track_for_instrument_clip(OutputType type, InstrumentClip& clip, bool copy_drums_from_clip,
                                   const storage::AcquireResult* acquired) {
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
				deluge::base::notify::notice(error);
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
			deluge::base::notify::notice(error);
			return false;
		}
	}
	else {
		return false;
	}
	if (!already_in_song) {
		currentSong->addOutput(clip.output);
	}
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
	edits::audioClipSettingFor(
	    static_cast<AudioClip&>(clip), "overdubsShouldCloneAudioTrack",
	    serialization::Value::makeNumber(currentSong->defaultAudioClipOverdubOutputCloning ? 1 : 0));
}

void resync_new_clip(Clip& clip, ModelStackWithTimelineCounter* stack) {
	if (session.hasPlaybackActive() && playbackHandler.isEitherClockActive() && currentSong->isClipActive(&clip)) {
		session.reSyncClip(stack, true);
	}
}

/// @brief @p clip inserted at session index @p index (clamped; at the top it takes the first clip's section and the
///        rows scroll follows it, at the end the last clip's), and its play position synced.
bool insert_and_resync(Clip& clip, int32_t index) {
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
	if (!clips.insertClipAt(&clip, index)) {
		return false;
	}
	deluge::model::clip_writes::adopt(*currentSong, clip);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	resync_new_clip(clip, setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&clip));
	return true;
}

/// @brief An identical copy of @p source, not yet in the session.
Clip* grid_clone(Clip& source) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(&source);
	if (source.clone(stack, false) != Error::NONE) {
		deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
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
		name += deluge::string::fromInt(counter++);
	}
	edits::clipSettingFor(target, "name", serialization::Value::makeScalar(std::string{name}));
}

} // namespace

std::expected<Clip*, EditRefusal> create_instrument_clip(OutputType type, std::optional<int32_t> index,
                                                         const storage::AcquireResult* acquired) {
	actionLogger.deleteAllLogs();
	void* memory = memory::alloc_fast(sizeof(InstrumentClip));
	if (memory == nullptr) {
		return out_of_ram();
	}
	auto* clip = new (memory) InstrumentClip(*currentSong);
	if (!new_track_for_instrument_clip(type, *clip, true, acquired)) {
		clip->~InstrumentClip();
		delugeDealloc(memory);
		return std::unexpected{EditRefusal::NothingThere};
	}
	setup_new_clip(*clip);
	if (index && !insert_and_resync(*clip, *index)) {
		clip->~InstrumentClip();
		delugeDealloc(memory);
		return out_of_ram();
	}
	return clip;
}

std::expected<Clip*, EditRefusal> create_audio_clip(std::optional<int32_t> index) {
	if (index) {
		actionLogger.deleteAllLogs();
	}
	void* memory = memory::alloc_fast(sizeof(AudioClip));
	if (memory == nullptr) {
		return out_of_ram();
	}
	auto* clip = new (memory) AudioClip(*currentSong);
	if (!new_track_for_audio_clip(*clip)) {
		clip->~AudioClip();
		delugeDealloc(memory);
		return out_of_ram();
	}
	setup_new_clip(*clip);
	if (index && !insert_and_resync(*clip, *index)) {
		clip->~AudioClip();
		delugeDealloc(memory);
		return out_of_ram();
	}
	return clip;
}

std::expected<Clip*, EditRefusal> clone_rows(Clip& source, int32_t index, bool above) {
	if (source.getCurrentlyRecordingLinearly()) {
		return refuse_with_popup(EditRefusal::RecordingInProgress, l10n::String::STRING_FOR_RECORDING_IN_PROGRESS);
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
		return refuse_with_popup(EditRefusal::FinalClip, l10n::String::STRING_FOR_CANT_REMOVE_FINAL_CLIP);
	}
	if (&clip == currentSong->getSyncScalingClip()) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::SYNC_SCALING);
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
		return refuse_with_popup(EditRefusal::InstrumentHasClips,
		                         l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS);
	}
	if (!static_cast<InstrumentClip&>(clip).isEmpty()) {
		return std::unexpected{EditRefusal::NotEmpty};
	}
	const int32_t index = currentSong->live.clips.session_clips.getIndexForClip(&clip);
	Clip* audio = currentSong->replaceInstrumentClipWithAudioClip(&clip, index);
	if (audio == nullptr) {
		return out_of_ram();
	}
	// The new audio track went in at the head of the song's order: one row down keeps the arrangement looking still.
	const auto& persistent = currentSong->persistentView;
	shell_host::set_arrangement_navigation(persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                                       persistent.xZoom[NAVIGATION_ARRANGEMENT], persistent.arrangementYScroll - 1);
	return audio;
}

std::expected<Clip*, EditRefusal> pending_overdub(Clip& source, int32_t index, OverDubType nature) {
	if (currentSong->getPendingOverdubWithOutput(source.output) != nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return refuse_with_popup(EditRefusal::RecordingToArrangement,
		                         l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT);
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
			return refuse_with_popup(EditRefusal::OverdubWhileSoloing,
			                         l10n::String::STRING_FOR_CANT_CREATE_OVERDUB_WHILE_CLIPS_SOLOING);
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

std::expected<ArrangementPlacement, EditRefusal> insert_into_arrangement(Clip& clip, int32_t pressed_x,
                                                                         int32_t pressed_y) {
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return refuse_with_popup(EditRefusal::RecordingToArrangement,
		                         l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT);
	}
	actionLogger.deleteAllLogs();
	Output& output = *clip.output;
	const int32_t row_scroll = currentSong->getOutputIndex(&output) - pressed_y;
	shell_host::set_arrangement_navigation(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT],
	                                       currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT], row_scroll);

	const int32_t pressed_pos = arrangerColumnPos(pressed_x);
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
		return refuse_with_popup(EditRefusal::BreachesMaxLength,
		                         l10n::String::STRING_FOR_CLIP_WOULD_BREACH_MAX_ARRANGEMENT_LENGTH);
	}
	// The instance goes in whole (the host shows an error); the insert files no undo step, the history wiped after it
	const std::expected<project::InstanceId, EditRefusal> placed = shell_host::arrangement_edits().add_instance(
	    {.track = project::TrackId{output.id().value_or(0)}, .pos = start}, project::ClipId{clip.id()}, length);
	if (!placed) {
		return std::unexpected{placed.error()};
	}
	actionLogger.deleteAllLogs();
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
	edits::SetClipColour edit{*edits::clipAddressFor(clip), offset};
	edits::apply(ctx, edit);
}

std::expected<Clip*, EditRefusal> grid_new_track(OutputType type, uint32_t section,
                                                 const storage::AcquireResult* acquired) {
	const std::expected<Clip*, EditRefusal> made = type == OutputType::AUDIO
	                                                   ? create_audio_clip(std::nullopt)
	                                                   : create_instrument_clip(type, std::nullopt, acquired);
	if (!made) {
		return made;
	}
	return grid_place_new_clip(*made, section, nullptr, nullptr, acquired);
}

namespace {

/// @brief The session redrawn for a song a landed preset changed, at a tick this wakes.
void redraw_landed() {
	base::notify::raise(base::notify::Dirty::OutputChanged);
	gui::ui::ShellRuntime::armTickSoon();
}

} // namespace

void complete_new_track(OutputType type, int32_t index, const storage::AcquireResult* acquired) {
	if (create_instrument_clip(type, index, acquired)) {
		redraw_landed();
	}
}

void complete_change_output_type(OutputType type, Instrument* old, const storage::AcquireResult* acquired) {
	Instrument* const instrument = acquired != nullptr ? currentSong->applyChangeOutputType(old, *acquired)
	                                                   : currentSong->changeOutputType(old, type);
	if (instrument != nullptr) {
		// The held clip has the new instrument now: its type blinks, and the knobs go on it.
		shell_host::blink_output_type(instrument->type, instrument->getActiveClip());
		deluge::gui::shell_host::focus_knobs_on(instrument->getActiveClip());
	}
	redraw_landed();
}

void complete_navigate(int32_t offset, Output* old, const storage::AcquireResult* acquired) {
	const project::Channel before = shell_host::channel_of(*old);
	Output* const output = acquired != nullptr
	                           ? currentSong->applyNavigateThroughPresets(static_cast<Instrument*>(old), *acquired)
	                           : currentSong->navigateThroughPresetsForInstrument(old, offset);
	// A MIDI or CV track that moved channel blinks its type, and the screen names its new channel.
	if (acquired == nullptr && output == old && shell_host::channel_of(*old) != before) {
		shell_host::blink_output_type(old->type, sessionClipForLayout());
		redraw_landed();
	}
	if (output != old) {
		deluge::gui::shell_host::focus_knobs_on(output->getActiveClip());
		redraw_landed();
	}
}

void complete_new_track_clone(uint32_t section, Clip* source, const storage::AcquireResult* acquired) {
	(void)grid_create_clip(section, nullptr, source, acquired);
	(void)deluge::base::notify::notice_popup("COPIED", 0, false);
	redraw_landed();
}

void focus_clip(Clip* clip) {
	if (clip != nullptr) {
		currentSong->setCurrentClip(clip);
		deluge::gui::shell_host::focus_knobs_on(clip);
		return;
	}
	// The knobs leave the clip a press held: a stutter on it ends with the press (legacy's `clipPressEnded`).
	if (isUIModeActive(UI_MODE_STUTTERING)) {
		deluge::gui::shell_host::end_knobs_stutter();
	}
	deluge::gui::shell_host::focus_knobs_on(currentSong);
}

bool record_arrangement() {
	Buttons::recordButtonPressUsedUp = true;
	if (playbackHandler.playbackState != 0) {
		return false;
	}
	Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
	deluge::ui::scenes::services::Follow& follow = gui::shared_arrangement_follow();
	follow.playback_started(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]);
	// Cleared before playback is set up or the new instances are placed.
	currentSong->clearArrangementBeyondPos(follow.start_scroll(), action);
	if (const Error error = currentSong->placeFirstInstancesOfActiveClips(follow.start_scroll());
	    error != Error::NONE) {
		deluge::base::notify::notice(error);
		return false;
	}
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.setupPlaybackUsingInternalClock();
	arrangement.playbackStartedAtPos = follow.start_scroll(); // after playback is set up
	indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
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
	deluge::gui::shell_host::rewrite_view_leds();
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
		return refuse_with_popup(EditRefusal::CantConvertType, l10n::String::STRING_FOR_CANT_CONVERT_TYPE);
	}
	// A copy that stays on its track is one undo step (grid_place_new_clip); one that moves to another track or makes
	// one has no undo yet, so the history goes
	if (target_output != source->output) {
		actionLogger.deleteAllLogs();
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
	if (clip == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(clip);
	clip->setSection(static_cast<uint8_t>(section));
	if (clip->type == ClipType::INSTRUMENT) {
		static_cast<InstrumentClip*>(clip)->onKeyboardScreen = false;
	}
	auto& clips = currentSong->live.clips.session_clips;
	// A clip that stays on its track reaches the model by id, one undo step; one moving to another track or making one
	// goes in directly (a clip changing track, and track Edits, come with P5-5)
	if (target_output != nullptr && (source == nullptr || target_output == source->output)) {
		// A track made since the main loop last refreshed the records (a new track's first clip, then this one) comes
		// in first: the AddClip names it
		bridge::refresh_topology_if_dirty(*currentSong);
		edits::Context ctx{*currentSong, currentSong->project};
		const std::expected<project::ClipId, Error> handed =
		    edits::hand_in(ctx, *clip, model::ClipList::SESSION, 0,
		                   edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                      .addition = ActionAddition::NOT_ALLOWED,
		                                      .break_history_without_step = true},
		                   nullptr);
		if (!handed) {
			return out_of_ram(); // the hand-in let go of the clip
		}
	}
	else if (!clips.insertClipAt(clip, 0)) {
		clip->~Clip();
		delugeDealloc(clip);
		return out_of_ram();
	}
	else {
		deluge::model::clip_writes::adopt(*currentSong, *clip);
	}
	// A copy that goes to another track (or a new one) moves there once it is in the session.
	if (source != nullptr && source->type == ClipType::INSTRUMENT) {
		auto* instrument_clip = static_cast<InstrumentClip*>(clip);
		if (target_output == nullptr) {
			if (!new_track_for_instrument_clip(source->output->type, *instrument_clip, false, acquired)) {
				clips.erase(clips.begin());
				deluge::model::clip_writes::adopt(*currentSong, *clip);
				clip->~Clip();
				delugeDealloc(clip);
				return std::unexpected{EditRefusal::NothingThere};
			}
			target_output = instrument_clip->output;
		}
		else if (target_output != source->output) {
			if (instrument_clip->changeInstrument(stack, static_cast<Instrument*>(target_output), nullptr,
			                                      InstrumentRemoval::NONE)
			    != Error::NONE) {
				(void)deluge::base::notify::notice_popup(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED, 0, false);
			}
			if (target_output->type == OutputType::KIT) {
				instrument_clip->yScroll = 0;
			}
		}
	}
	else if (source != nullptr && source->type == ClipType::AUDIO) {
		if (target_output == nullptr) {
			if (AudioOutput* output = currentSong->createNewAudioOutput(); output != nullptr) {
				target_output = output;
			}
			else {
				(void)deluge::base::notify::notice_popup(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED, 0, false);
			}
		}
		if (target_output != nullptr && target_output != source->output && target_output->type == OutputType::AUDIO) {
			static_cast<AudioOutput*>(target_output)->cloneFrom(static_cast<AudioOutput*>(source->output));
			bridge::cloneOutputMappings(*source->output, *target_output, *currentSong); // the learned knobs it cloned
			static_cast<AudioClip*>(clip)->setOutput(stack, target_output);
		}
	}
	resync_new_clip(*clip, stack);
	if (target_output == nullptr && clip->output->getActiveClip() == nullptr) {
		clip->output->setActiveClip(stack);
	}
	currentSong->setCurrentClip(clip);
	// A new track in the grid has its hue before it is first drawn.
	give_track_a_hue(*clip->output);
	return clip;
}

} // namespace deluge::gui::session_model

namespace deluge::gui::shell_host {

void toggle_affect_entire() {
	currentSong->persistentView.affectEntire = !currentSong->persistentView.affectEntire;
	deluge::gui::shell_host::focus_knobs_on(currentSong);
}

namespace {

namespace sm = session_model;
using ::deluge::ui::scenes::bind::ClipPlace;
using ::deluge::ui::scenes::bind::EditRefusal;

::Clip* clip_for(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
}

Output* output_for(uint32_t id) {
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == std::optional<uint32_t>{id}) {
			return output;
		}
	}
	return nullptr;
}

OutputType output_type_of(project::TrackKind kind) {
	switch (kind) {
	case project::TrackKind::KIT:
		return OutputType::KIT;
	case project::TrackKind::MIDI_OUT:
		return OutputType::MIDI_OUT;
	case project::TrackKind::CV:
		return OutputType::CV;
	case project::TrackKind::AUDIO:
		return OutputType::AUDIO;
	default:
		return OutputType::SYNTH;
	}
}

std::expected<project::ClipAddress, EditRefusal> address_of(std::expected<::Clip*, EditRefusal> made) {
	if (!made) {
		return std::unexpected{made.error()};
	}
	return project::ClipAddress{.clip_id = (*made)->id()};
}

class HostSessionEdits final : public deluge::ui::scenes::bind::SessionEdits {
public:
	std::expected<project::ClipAddress, EditRefusal> create_clip(project::TrackKind kind, ClipPlace place) override {
		const OutputType type = output_type_of(kind);
		const std::optional<int32_t> index = place.row;
		if (type == OutputType::AUDIO) {
			return address_of(sm::create_audio_clip(index));
		}
		if (type == OutputType::SYNTH || type == OutputType::KIT) {
			// The preset comes off the card: the acquisition's completion makes the clip.
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrack,
			    .outputType = type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .clipIndex = index.value_or(0),
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::create_instrument_clip(type, index, nullptr));
	}

	std::expected<project::ClipAddress, EditRefusal> clone_clip(project::ClipAddress from, ClipPlace place) override {
		::Clip* source = clip_for(from);
		if (source == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (place.row) {
			const int32_t source_index = currentSong->live.clips.session_clips.getIndexForClip(source);
			return address_of(sm::clone_rows(*source, *place.row, *place.row < source_index));
		}
		Output* target = place.track ? output_for(*place.track) : nullptr;
		// Onto the new-track column, a synth or kit's copy needs a preset for its new track, off the card: the
		// acquisition's completion copies it and says "COPIED" (legacy's `gridClonePad`).
		if (target == nullptr && source->type == ClipType::INSTRUMENT
		    && (source->output->type == OutputType::SYNTH || source->output->type == OutputType::KIT)) {
			if (source->getCurrentlyRecordingLinearly()) {
				return std::unexpected{EditRefusal::CantCloneRecording};
			}
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrackClone,
			    .outputType = source->output->type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .targetSection = place.section,
			    // The source's liveness is re-checked when the preset lands: a clip deleted meanwhile is not read.
			    .oldInstrument = static_cast<Instrument*>(source->output),
			    .sourceClip = source,
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_create_clip(place.section, target, source, nullptr));
	}

	std::expected<project::ClipAddress, EditRefusal> create_clip_in_track(uint32_t output_id,
	                                                                      uint8_t section) override {
		Output* output = output_for(output_id);
		if (output == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_create_clip_in_track(section, *output));
	}

	std::expected<void, EditRefusal> remove_clip(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::remove_clip(*clip, false);
	}

	std::expected<void, EditRefusal> delete_clip(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::remove_clip(*clip, true);
	}

	std::expected<project::ClipAddress, EditRefusal> convert_to_audio(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::convert_to_audio(*clip));
	}

	std::expected<project::ClipAddress, EditRefusal> pending_overdub(project::ClipAddress above, int32_t row,
	                                                                 bool continuous_layering) override {
		::Clip* source = clip_for(above);
		if (source == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::pending_overdub(
		    *source, row, continuous_layering ? OverDubType::ContinuousLayering : OverDubType::Normal));
	}

	std::expected<deluge::ui::scenes::bind::ArrangementPlacement, EditRefusal>
	insert_into_arrangement(project::ClipAddress address, int32_t pressed_x, int32_t pressed_y) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::insert_into_arrangement(*clip, pressed_x, pressed_y);
	}

	void shift_clip_colour(project::ClipAddress address, int8_t offset) override {
		if (::Clip* clip = clip_for(address)) {
			sm::shift_clip_colour(*clip, offset);
		}
	}

	std::expected<project::ClipAddress, EditRefusal> create_grid_track(project::TrackKind kind,
	                                                                   uint8_t section) override {
		const OutputType type = output_type_of(kind);
		if (type == OutputType::SYNTH || type == OutputType::KIT) {
			// The preset comes off the card: the acquisition's completion makes and places the clip.
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrackGrid,
			    .outputType = type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .targetSection = section,
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_new_track(type, section, nullptr));
	}

	void focus_clip(std::optional<project::ClipAddress> address) override {
		if (!address) {
			sm::focus_clip(nullptr);
		}
		else if (::Clip* clip = clip_for(*address)) {
			sm::focus_clip(clip);
		}
	}

	bool record_arrangement() override { return sm::record_arrangement(); }

	void transpose(int8_t offset) override { currentSong->commandTranspose(offset); }

	void toggle_affect_entire() override { shell_host::toggle_affect_entire(); }

	bool end_arrangement_record() override { return sm::end_arrangement_record(); }

	void set_rows_scroll(int32_t scroll) override { currentSong->persistentView.songViewYScroll = scroll; }

	void set_layout(bool grid) override { sm::set_layout(grid); }

	void show_layout(bool grid) override {
		if (grid) {
			sm::give_tracks_hues(); // as the grid's first draw gives them
		}
		currentSong->persistentView.sessionLayout =
		    grid ? SessionLayoutType::SessionLayoutTypeGrid : SessionLayoutType::SessionLayoutTypeRows;
	}

	void scroll_grid(int32_t dx, int32_t dy) override { sm::scroll_grid(dx, dy); }

	bool move_clip(project::ClipAddress address, int8_t direction) override {
		::Clip* clip = clip_for(address);
		return clip != nullptr && sm::move_clip(*clip, direction);
	}
};

class HostSessionMenus final : public ::deluge::ui::scenes::bind::SessionMenus {
public:
	void convert_to_audio(project::ClipAddress address) override {
		// The session view's own convert: the model's edit, then the new clip takes the knobs and its name shows.
		if (::Clip* clip = clip_for(address)) {
			if (const auto made = sm::convert_to_audio(*clip); made) {
				deluge::gui::shell_host::focus_knobs_on(*made);
				shell_host::blink_output_type(OutputType::AUDIO, *made);
				base::notify::raise(base::notify::Dirty::OutputChanged);
				gui::ui::ShellRuntime::armTickSoon();
			}
		}
	}
};

} // namespace

::deluge::ui::scenes::bind::SessionMenus& session_menus() {
	static constinit HostSessionMenus menus;
	return menus;
}

deluge::ui::scenes::bind::SessionEdits& session_edits() {
	static constinit HostSessionEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
