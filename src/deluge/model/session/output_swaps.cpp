#include "gui/ui/shell_host/output_swaps.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "base/panic.h"
#include "base/string_format.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/output_blink.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_held.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/lane_write_scope.h"
#include "project/next_free_channel.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/load/preset_acquirer.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <cstring>
#include <optional>

namespace deluge::gui::shell_host {
namespace {

project::ChannelAvailability availability_of(Availability availability) {
	switch (availability) {
	case Availability::ANY:
		return project::ChannelAvailability::Any;
	case Availability::INSTRUMENT_AVAILABLE_IN_SESSION:
		return project::ChannelAvailability::NotActiveInSession;
	case Availability::INSTRUMENT_UNUSED:
		return project::ChannelAvailability::Unused;
	}
	return project::ChannelAvailability::Unused;
}

/// The screen shows the clip's track afresh, and its type blinks when the gesture asked.
void show_output(OutputType type, const ::Clip& clip, bool do_blink) {
	if (do_blink) {
		blink_output_type(type, &clip);
	}
	base::notify::raise(base::notify::Dirty::OutputChanged);
}

/// The channel a navigation by @p offset moves @p clip's MIDI or CV track to; none when every channel it may land on is
/// taken. A track the navigation replaces gives its own channel up.
std::optional<project::Channel> next_channel_for(Song& song, ::InstrumentClip& clip, int32_t offset,
                                                 Availability availability, bool replaceable) {
	auto& old = *static_cast<NonAudioInstrument*>(clip.output);
	const OutputType type = old.type;
	const bool midi = type == OutputType::MIDI_OUT;
	// A MIDI track the navigation replaces gives its slot up, so the song is asked as if it were on none. A CV track
	// keeps its channels in every answer; the walk frees a track on both itself.
	const Output* const ignoring = midi && replaceable ? &old : nullptr;
	const project::ChannelQuery query{
	    .in_session =
	        [&](project::TrackKind, project::Channel c) {
		        // MIDI keeps a channel for any clip in session, CV only for an active one.
		        return midi ? song.doesNonAudioSlotHaveClipInSession(type, c.channel, c.suffix, ignoring)
		                    : song.doesNonAudioSlotHaveActiveClipInSession(type, c.channel);
	        },
	    .taken =
	        [&](project::TrackKind, project::Channel c) {
		        for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
			        if (output != ignoring && output->matchesPreset(type, c.channel, c.suffix, nullptr, nullptr)) {
				        return true;
			        }
		        }
		        return false;
	        },
	    .max_suffix = [&](int32_t channel) { return song.getMaxMIDIChannelSuffix(channel, ignoring); },
	};
	const project::Channel from{.channel = old.getChannel(),
	                            .suffix = midi ? static_cast<MIDIInstrument&>(old).channelSuffix : -1};
	return project::next_free_channel(midi ? project::TrackKind::MIDI_OUT : project::TrackKind::CV, from, offset,
	                                  availability_of(availability), replaceable, query);
}

/// A MIDI or CV clip's navigation: re-channels its track when the navigation replaces it and no track holds the new
/// channel, else moves the clip to the track there, or to a new one. Returns the instrument the clip plays on, or null
/// when it stayed.
::Instrument* navigate_non_audio(::ModelStackWithTimelineCounter* stack, ::InstrumentClip& clip, int32_t offset,
                                 bool do_blink) {
	Song& song = *stack->song;
	const OutputType type = clip.output->type;
	Availability availability = Availability::ANY;
	const bool replaceable = song.shouldOldOutputBeReplaced(&clip, &availability);
	auto& old = *static_cast<NonAudioInstrument*>(clip.output);

	const std::optional<project::Channel> next = next_channel_for(song, clip, offset, availability, replaceable);
	if (!next) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NO_UNUSED_CHANNELS));
		return nullptr;
	}
	const int32_t channel = next->channel;
	const int32_t suffix = next->suffix;

	::Instrument* instrument = song.getInstrumentFromPresetSlot(type, channel, suffix, nullptr, nullptr, false);
	// A CV track on both is found on either channel.
	if (instrument == &old) {
		instrument = nullptr;
	}

	if (replaceable && instrument == nullptr) {
		// The track and every clip on it move: its channel is all that changes.
		if (playbackHandler.isEitherClockActive()) {
			clip.output->getActiveClip()->expectNoFurtherTicks(&song);
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		memcpy(memory, stack, sizeof(ModelStack));
		clip.output->stopAnyAuditioning(reinterpret_cast<ModelStack*>(memory));
		edits::trackSettingFor(old, "channel", serialization::Value::make_integer(channel));
		if (type == OutputType::MIDI_OUT) {
			edits::trackSettingFor(old, "channelSuffix", serialization::Value::make_integer(suffix));
		}
		instrument = &old;
	}
	else {
		const bool already_in_song = instrument != nullptr;
		if (instrument == nullptr && type == OutputType::MIDI_OUT) {
			instrument = song.grabHibernatingMIDIInstrument(channel, suffix);
		}
		if (instrument == nullptr) {
			instrument = StorageManager::createNewNonAudioInstrument(type, channel, suffix);
			if (instrument == nullptr) {
				display->displayError(Error::INSUFFICIENT_RAM);
				return nullptr;
			}
			// A new MIDI track keeps the old one's knob assignments; either keeps its default velocity.
			if (type == OutputType::MIDI_OUT) {
				static_cast<MIDIInstrument*>(instrument)->copyModKnobCCsFrom(static_cast<MIDIInstrument&>(old));
			}
			instrument->setDefaultVelocity(old.defaultVelocity);
		}
		(void)clip.changeInstrument(stack, instrument, nullptr, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED,
		                            nullptr, true);
		if (!already_in_song) {
			song.addOutput(instrument);
		}
	}

	show_output(type, clip, do_blink);

	// A named MIDI preset's name covers its channel, so the channel shows in a popup.
	if (type == OutputType::MIDI_OUT && !instrument->name.empty()) {
		char buffer[12];
		if (channel < 16) {
			slotToString(channel + 1, suffix, buffer, 1);
		}
		else if (channel == MIDI_CHANNEL_MPE_LOWER_ZONE || channel == MIDI_CHANNEL_MPE_UPPER_ZONE) {
			strcpy(buffer, (channel == MIDI_CHANNEL_MPE_LOWER_ZONE) ? "Lower" : "Upper");
		}
		else {
			strcpy(buffer, "Transpose");
		}
		display->popupTextTemporary(buffer);
	}
	return instrument;
}

#if ALPHA_OR_BETA_VERSION
/// Freezes when a sound drum of an acquired kit has no param manager anywhere.
void check_kit_params(Song& song, ::Instrument& instrument, const storage::AcquireResult& acquired) {
	if (instrument.type != OutputType::KIT) {
		return;
	}
	auto& kit = static_cast<Kit&>(instrument);
	for (Drum* drum : kit.drums()) {
		if (drum->type != DrumType::SOUND) {
			continue;
		}
		auto* sound = static_cast<SoundDrum*>(drum);
		if (bridge::held_params(sound, nullptr) || song.findParamManagerForDrum(&kit, sound)) {
			continue;
		}
		if (acquired.loadedFromFile) {
			FREEZE_WITH_ERROR("E103");
		}
		else if (acquired.alreadyInSong) {
			FREEZE_WITH_ERROR("E104");
		}
		else {
			FREEZE_WITH_ERROR("E105"); // a kit that was hibernating
		}
	}
}
#endif

/// A synth's or kit's navigation, once its preset is acquired: the whole track swaps when the navigation replaces it
/// and the preset is not in the song yet, else the clip moves to the preset's track. Returns the instrument, or null
/// when the acquisition failed.
::Instrument* navigate_sound(::ModelStackWithTimelineCounter* stack, ::InstrumentClip& clip,
                             const storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		if (acquired.error != Error::NO_ERROR_BUT_GET_OUT) {
			display->displayError(acquired.error);
		}
		display->removeWorkingAnimation();
		return nullptr;
	}
	Song& song = *stack->song;
	const OutputType type = clip.output->type;
	const bool replaceable = song.shouldOldOutputBeReplaced(&clip);
	auto* old = static_cast<::Instrument*>(clip.output);
	::Instrument* instrument = acquired.instrument;
	if (acquired.wasHibernating) {
		song.removeInstrumentFromHibernationList(instrument);
	}
#if ALPHA_OR_BETA_VERSION
	check_kit_params(song, *instrument, acquired);
#endif

	if (replaceable && !acquired.alreadyInSong) {
		song.replaceInstrument(old, instrument);
	}
	else {
		// The clip has no arrangement instance here, so it moves alone.
		instrument->setDefaultVelocity(old->defaultVelocity);
		(void)clip.changeInstrument(stack, instrument, nullptr, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED,
		                            nullptr, true);
		if (!acquired.alreadyInSong) {
			song.addOutput(instrument);
		}
	}

	if (type == OutputType::KIT) {
		clip.ensureScrollWithinKitBounds();
		static_cast<Kit*>(instrument)->select_drum(nullptr);
	}

	RootUI* const root = getRootUI();
	if (instrumentClipIs(root) || automation_is(root)) {
		base::notify::raise(base::notify::Dirty::RowColours);
		uiNeedsRendering(root);
	}
	display->removeLoadingAnimation();
	return instrument;
}

} // namespace

void navigate_audio_outputs(int32_t offset, ::AudioClip& clip, bool do_blink) {
	AudioEngine::logAction("navigateThroughPresets");
	if (currentUIMode != UI_MODE_NONE && currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		return;
	}
	Availability availability = Availability::ANY;
	(void)currentSong->shouldOldOutputBeReplaced(&clip, &availability);
	if (availability == Availability::INSTRUMENT_UNUSED) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_CLIP_HAS_INSTANCES_IN_ARRANGER));
		return;
	}

	Output* output = currentSong->getNextAudioOutput(offset, clip.output, availability);
	if (output != clip.output && clip.getCurrentlyRecordingLinearly()) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_CLIP_IS_RECORDING));
		return; // its track's input feeds it
	}
	if (output != clip.output) {
		// One undo step per turn: the clips stage moves the clip and its params.
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetClipTrack move{project::ClipId{clip.id()}, project::TrackId{output->id().value_or(0)}};
		(void)edits::apply(ctx, move,
		                   edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                      .addition = ActionAddition::NOT_ALLOWED,
		                                      .break_history_without_step = true});
		output = clip.output; // a refused move leaves it on its track
	}

	show_output(output->type, clip, do_blink);
	focus_knobs_on(&clip);
}

void navigate_presets_for_clip(int32_t offset, ::InstrumentClip& clip, bool do_blink) {
	const project::DefaultWriteScope record_scope{project::LaneWrite::Load}; // a preset step: the records take what it
	                                                                         // reads
	AudioEngine::logAction("navigateThroughPresets");
	if (currentUIMode != UI_MODE_NONE && currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		return;
	}
	actionLogger.deleteAllLogs(); // the swap is not undoable
	const OutputType type = clip.output->type;
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E057", "H057");

	// MIDI and CV read no card, so they swap at once.
	if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		complete_navigate_presets_for_clip(offset, clip, do_blink);
		return;
	}
	storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ViewNavigateClipPreset,
	    .outputType = type,
	    .offset = offset,
	    .doBlink = do_blink,
	    .oldInstrument = static_cast<::Instrument*>(clip.output),
	    .clip = &clip,
	};
	// A dropped gesture leaves the clip on its preset; the next turn dispatches again.
	(void)presetAcquirer.dispatch(request);
}

void complete_navigate_presets_for_clip(int32_t offset, ::InstrumentClip& clip, bool do_blink,
                                        const storage::AcquireResult* acquired) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	const OutputType type = clip.output->type;
	::Instrument* instrument = nullptr;
	if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		instrument = navigate_non_audio(stack, clip, offset, do_blink);
	}
	else if (acquired != nullptr) {
		instrument = navigate_sound(stack, clip, *acquired);
	}
	if (instrument == nullptr) {
		return;
	}
	instrument_changed(stack, instrument);
	// Seen in limited-RAM testing, when a param manager or its backup could not be made.
	stack->song->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E058", "H058");
}

bool change_output_type(OutputType type, ::InstrumentClip& clip, bool do_blink, storage::PresetConsumer consumer) {
	const OutputType old_type = clip.output->type;
	if (old_type == type) {
		return false;
	}
	// Only an empty clip on an empty track changes to or from a kit.
	if ((old_type == OutputType::KIT || type == OutputType::KIT) && (!clip.isEmpty() || !clip.output->isEmpty())) {
		return false;
	}
	// MIDI and CV read no card, so they swap at once, through the same completion the acquisition runs.
	if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		return complete_change_output_type_for(consumer, type, clip, do_blink);
	}
	storage::PresetRequest request{
	    .consumer = consumer,
	    .outputType = type,
	    .availability = Availability::ANY,
	    .doBlink = do_blink,
	    .oldInstrument = static_cast<::Instrument*>(clip.output),
	    .clip = &clip,
	};
	return presetAcquirer.dispatch(request);
}

bool complete_change_output_type(OutputType type, ::InstrumentClip& clip, bool do_blink,
                                 const storage::AcquireResult* acquired) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	::Instrument* instrument =
	    acquired != nullptr ? clip.applyChangeOutputType(stack, type, *acquired) : clip.changeOutputType(stack, type);
	if (instrument == nullptr) {
		return false;
	}
	focus_knobs_on(&clip);
	show_output(instrument->type, clip, do_blink);
	return true;
}

bool complete_change_output_type_for(storage::PresetConsumer consumer, OutputType type, ::InstrumentClip& clip,
                                     bool do_blink, const storage::AcquireResult* acquired) {
	using storage::PresetConsumer;
	// No default: a consumer added later fails to build until it is routed here.
	switch (consumer) {
	case PresetConsumer::ViewChangeTypeMinder: {
		// The clip screen's minder reached directly: its LEDs only. They read only what is current.
		const bool success = complete_change_output_type(type, clip, do_blink, acquired);
		if (success) {
			instrumentClipMinder().InstrumentClipMinder::setLedStates();
		}
		return success;
	}
	case PresetConsumer::KeyboardChangeType: {
		// The keyboard's type buttons: the clip screen's tail and the keyboard's layout, which is the current clip's,
		// so only while the gesture's clip is still current.
		const bool success = instrumentClipCompleteChangeOutputType(type, &clip, do_blink, acquired);
		if (success && getCurrentInstrumentClip() == &clip) {
			keyboardLayoutRefresh();
		}
		return success;
	}
	case PresetConsumer::SessionRowsChangeType: {
		const bool success = complete_change_output_type(type, clip, do_blink, acquired);
		sessionRequestRendering(&sessionView); // the row with the clip, wherever it is now
		return success;
	}
	case PresetConsumer::ArrangerNewInstrument:
	case PresetConsumer::ArrangerChangeType:
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::SessionChangeType:
	case PresetConsumer::SessionNavigate:
	case PresetConsumer::SessionNewTrack:
	case PresetConsumer::SessionNewTrackGrid:
	case PresetConsumer::SessionNewTrackClone:
	case PresetConsumer::ViewNavigateClipPreset:
	case PresetConsumer::BlankSongPreset:
	case PresetConsumer::MinderNewInstrument:
	case PresetConsumer::ViewNewInstrument:
	case PresetConsumer::KeyboardNewInstrument:
		// Not a type change's consumer: the swap alone, with no tail.
		return complete_change_output_type(type, clip, do_blink, acquired);
	}
	FREEZE_WITH_ERROR("VCTC");
	return false;
}

project::Channel channel_of(const ::Output& output) {
	switch (output.type) {
	case OutputType::MIDI_OUT:
		return {.channel = static_cast<const MIDIInstrument&>(output).getChannel(),
		        .suffix = static_cast<const MIDIInstrument&>(output).channelSuffix};
	case OutputType::CV:
		return {.channel = static_cast<const NonAudioInstrument&>(output).getChannel(), .suffix = -1};
	case OutputType::SYNTH:
	case OutputType::KIT:
	case OutputType::AUDIO:
	case OutputType::NONE:
		return {};
	}
	return {};
}

void instrument_changed(::ModelStackWithTimelineCounter* stack, ::Instrument* instrument) {
	static_cast<::Clip*>(stack->getTimelineCounter())->outputChanged(stack, instrument);
	focus_knobs_on(stack->getTimelineCounter());
	if (instrument != nullptr) {
		keyboardInstrumentChanged(instrument);
	}
}

} // namespace deluge::gui::shell_host
