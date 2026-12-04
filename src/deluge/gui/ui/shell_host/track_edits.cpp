/// @file
/// @brief The host's `TrackEdits`: a held clip's track type, preset and colour, as legacy's session view changed them
///        (its type buttons, LOAD, SELECT and the grid's colour turn), and a track's by its id, as the arranger's held
///        row changes them (its type buttons, LOAD, SELECT turned and pressed, the vertical encoder, SAVE and the empty
///        row's pad). The views call these, so each has one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "base/notify/dirty_set.h"
#include "base/panic.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/audio_input_for.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include <algorithm>

namespace deluge::gui::shell_host {

namespace {

using ::deluge::ui::scenes::bind::EditRefusal;

/// @brief The grid's coarse colour step: an eighth of the hue wheel and a little.
constexpr float kColourStep = 22.5882352941f;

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

bool grid_layout() {
	return currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
}

/// @brief The arrangement's grid and sidebar marked changed, as a track joining, changing or stepping changes them: the
///        scene's next frame reads the tracks again.
void raise_tracks_changed() {
	base::notify::raise(base::notify::Dirty::GridMain);
	base::notify::raise(base::notify::Dirty::GridSidebar);
}

/// @brief Whether legacy's arranger takes a track's landing on its own rows, screen and LEDs: not while the arranger
///        scene is the root, which reads the landing from the song's tracks and draws its own.
bool legacy_arranger_lands() {
	RootUI* const root = getRootUI();
	return root == nullptr || root->getUIType() != UIType::ARRANGER || root == &arrangerView;
}

/// @brief @p old's track became @p now, a new type: the arranger's row and its held audition follow it.
void type_changed(const ::Instrument* old, ::Instrument* now) {
	if (now == nullptr) {
		return;
	}
	raise_tracks_changed();
	if (legacy_arranger_lands()) {
		arrangerView.track_type_changed(old, *now);
	}
}

/// @brief @p old's track stepped to @p now, its next preset: the arranger's row and its held audition follow it.
void preset_stepped(const ::Output* old, ::Output* now) {
	if (now == nullptr) {
		return;
	}
	raise_tracks_changed();
	if (legacy_arranger_lands()) {
		arrangerView.track_preset_stepped(old, *now);
	}
}

/// @brief Whether @p output may not become @p type, as the arranger's type buttons refuse it: an audio track never
///        (its popup shown), a kit to or from a track with notes not (the clip's own notice shown).
std::optional<EditRefusal> type_change_refused(::Output& output, OutputType type) {
	if (output.type == OutputType::AUDIO) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
		return EditRefusal::CantConvertType;
	}
	if ((output.type == OutputType::KIT || type == OutputType::KIT) && !output.isEmpty()) {
		return EditRefusal::NotEmpty;
	}
	return std::nullopt;
}

/// @brief The indicators of the four type buttons put out, as a held row's new type or track leaves them.
void type_leds_off() {
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
}

/// @brief A track that cannot become audio: the popup that says so shown, and why.
std::unexpected<EditRefusal> cant_become_audio(EditRefusal why) {
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
	return std::unexpected{why};
}

class HostTrackEdits final : public ::deluge::ui::scenes::bind::TrackEdits {
public:
	std::expected<void, EditRefusal> change_type(project::ClipAddress address, project::TrackKind kind) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return std::unexpected{EditRefusal::RecordingToArrangement};
		}
		// An audio clip does not become an instrument clip.
		if (clip->type == ClipType::AUDIO) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
			return std::unexpected{EditRefusal::CantConvertType};
		}
		const OutputType type = output_type_of(kind);
		auto* instrument_clip = static_cast<InstrumentClip*>(clip);
		auto* instrument = static_cast<Instrument*>(clip->output);
		// A kit's track changes, or a track becomes a kit, only while the clip and its track are empty.
		if ((instrument->type == OutputType::KIT || type == OutputType::KIT)
		    && (!clip->isEmpty() || !clip->output->isEmpty())) {
			return std::unexpected{EditRefusal::NotEmpty};
		}
		if (!grid_layout()) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack =
			    setupModelStackWithTimelineCounter(memory, currentSong, instrument_clip);
			// For a synth or kit the swap waits on the preset's acquisition; its completion redraws the row.
			view.changeOutputType(type, stack, true, storage::PresetConsumer::SessionRowsChangeType);
			return {};
		}
		if (instrument->type == type) {
			return {};
		}
		// MIDI and CV read no card, so they change at once; a synth or kit acquires its preset first.
		if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
			deluge::gui::session_model::complete_change_output_type(type, instrument, nullptr);
			return {};
		}
		storage::PresetRequest request{
		    .consumer = storage::PresetConsumer::SessionChangeType,
		    .outputType = type,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .oldInstrument = instrument,
		};
		// A dropped gesture leaves the clip on its instrument; the next press dispatches again.
		(void)presetAcquirer.dispatch(request);
		return std::unexpected{EditRefusal::Pending};
	}

	void open_preset_browser(project::ClipAddress address, project::TrackKind kind) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
			return;
		}
		actionLogger.deleteAllLogs();
		(void)ui::openPresetLoadBrowser(output_type_of(kind), *static_cast<Instrument*>(clip->output), nullptr);
	}

	void navigate_preset(project::ClipAddress address, int8_t offset) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return;
		}
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return;
		}
		if (clip->type != ClipType::INSTRUMENT) {
			edits::scrollAudioModeFor(*static_cast<AudioOutput*>(clip->output), offset);
			return;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
		if (!grid_layout()) {
			view.navigateThroughPresetsForInstrumentClip(offset, stack, true);
			return;
		}
		Output* old = clip->output;
		// A MIDI or CV track re-channels its instrument and reads no card; a synth or kit acquires the next preset.
		if (old->type == OutputType::MIDI_OUT || old->type == OutputType::CV) {
			deluge::gui::session_model::complete_navigate(offset, old, nullptr);
			return;
		}
		storage::PresetRequest request{
		    .consumer = storage::PresetConsumer::SessionNavigate,
		    .outputType = old->type,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .offset = offset,
		    .doBlink = true,
		    .oldInstrument = static_cast<Instrument*>(old),
		};
		(void)presetAcquirer.dispatch(request);
	}

	void shift_track_colour(uint32_t output_id, int8_t offset, bool fine) override {
		for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			if (output->id() != std::optional<uint32_t>{output_id}) {
				continue;
			}
			if (fine) {
				// A hue step at a time; 0 means "no colour yet", so the step passes over it.
				auto colour = static_cast<int16_t>(output->colour + offset);
				if (colour == 0) {
					colour = static_cast<int16_t>(colour + offset);
				}
				output->setColour(colour);
			}
			else {
				output->setColour(
				    static_cast<int16_t>(static_cast<int16_t>(output->colour + (kColourStep * offset) + 192) % 192));
			}
			return;
		}
	}

	std::expected<void, EditRefusal> create_track(int32_t place) override { return shell_host::create_track(place); }
	std::expected<void, EditRefusal> change_track_type(project::TrackId track, project::TrackKind kind) override {
		return shell_host::change_track_type(track, kind);
	}
	void open_track_preset_browser(project::TrackId track, project::TrackKind kind) override {
		shell_host::open_track_preset_browser(track, kind);
	}
	void step_track_preset(project::TrackId track, int8_t offset) override {
		shell_host::step_track_preset(track, offset);
	}
	std::expected<void, EditRefusal> convert_track_to_audio(project::TrackId track) override {
		return shell_host::convert_track_to_audio(track);
	}
	bool move_track(project::TrackId track, int8_t direction) override {
		return shell_host::move_track(track, direction);
	}
	std::expected<void, EditRefusal> delete_track(project::TrackId track) override {
		return shell_host::delete_track(track);
	}
};

} // namespace

std::expected<void, EditRefusal> create_track(int32_t place, std::optional<NewTrackPress> press) {
	if (currentSong == nullptr || place < 0 || place > currentSong->getNumOutputs()) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	// The row the track shows on: the first place is the row below the first track, the others their own.
	const int32_t y_scroll = currentSong->persistentView.arrangementYScroll;
	const int32_t row = place == 0 ? -y_scroll - 1 : place - y_scroll;
	storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerNewInstrument,
	    .outputType = OutputType::SYNTH,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .track_place = static_cast<int16_t>(place),
	    .yPressed = row,
	    .yPressedRaw = press ? press->pad_row : -1,
	    .renderUi = press ? press->ui : nullptr,
	};
	// A dropped gesture leaves the song as it was; the next press dispatches again.
	(void)presetAcquirer.dispatch(request);
	return std::unexpected{EditRefusal::Pending};
}

void complete_new_track(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		display->displayError(acquired.error);
		return;
	}
	Instrument* const instrument = acquired.instrument;
	if (acquired.wasHibernating) {
		currentSong->removeInstrumentFromHibernationList(instrument);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	instrument->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));

	// A place between two tracks moves every track from it on up one; first or last, only the new track joins. The
	// first place scrolls the arrangement a row, so the tracks already there stay still.
	const int32_t place = request.track_place;
	const int32_t count = currentSong->getNumOutputs();
	const bool between = place > 0 && place < count;
	if (!acquired.alreadyInSong) {
		currentSong->addOutput(instrument, place <= 0);
		for (int32_t at = count; between && at > place; --at) {
			currentSong->moveOutput(instrument, -1);
		}
	}
	raise_tracks_changed();
	if (legacy_arranger_lands()) {
		arrangerView.new_track_landed(*instrument, place, between, request.yPressed, request.yPressedRaw,
		                              request.renderUi);
	}
}

std::expected<void, EditRefusal> change_track_type(project::TrackId track, project::TrackKind kind) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	// An audio track is made by converting one (convert_track_to_audio), not by a type button, so the audio kind is
	// refused before anything about the track. The arranger's buttons never ask for it.
	const OutputType type = output_type_of(kind);
	if (type == OutputType::AUDIO) {
		return std::unexpected{EditRefusal::CantConvertType};
	}
	if (const std::optional<EditRefusal> refused = type_change_refused(*output, type)) {
		return std::unexpected{*refused};
	}
	if (output->type == type) {
		return {};
	}
	actionLogger.deleteAllLogs(); // a track's type change can't be undone
	end_track_audition(track);
	auto* const old = static_cast<Instrument*>(output);
	// MIDI and CV read no card, so they change at once; a synth or kit acquires its preset first.
	if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		type_changed(old, currentSong->changeOutputType(old, type));
		return {};
	}
	const storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerChangeType,
	    .outputType = type,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .oldInstrument = old,
	};
	// A dropped gesture leaves the track on its instrument, its audition ended as a release ends it.
	(void)presetAcquirer.dispatch(request);
	return std::unexpected{EditRefusal::Pending};
}

void complete_track_type(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	type_changed(request.oldInstrument, currentSong->applyChangeOutputType(request.oldInstrument, acquired));
}

void open_track_preset_browser(project::TrackId track, project::TrackKind kind) {
	::Output* const output = output_for(track);
	if (output == nullptr || (kind != project::TrackKind::SYNTH && kind != project::TrackKind::KIT)) {
		return;
	}
	const OutputType type = output_type_of(kind);
	if (type_change_refused(*output, type)) {
		return;
	}
	actionLogger.deleteAllLogs();
	currentUIMode = UI_MODE_NONE;
	end_track_audition(track);
	(void)ui::openPresetLoadBrowser(type, *static_cast<Instrument*>(output), nullptr);
}

void step_track_preset(project::TrackId track, int8_t offset) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return;
	}
	if (output->type == OutputType::AUDIO) {
		edits::scrollAudioModeFor(*static_cast<AudioOutput*>(output), offset);
		return;
	}
	end_track_audition(track);
	// A MIDI or CV track re-channels its instrument and reads no card; a synth or kit acquires the next preset.
	if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
		preset_stepped(output, currentSong->navigateThroughPresetsForInstrument(output, offset));
		return;
	}
	const storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerNavigate,
	    .outputType = output->type,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .offset = offset,
	    .doBlink = true,
	    .oldInstrument = static_cast<Instrument*>(output),
	};
	// A dropped gesture leaves the track on its preset; the next turn dispatches again.
	(void)presetAcquirer.dispatch(request);
}

void complete_track_preset(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	preset_stepped(request.oldInstrument, currentSong->applyNavigateThroughPresets(request.oldInstrument, acquired));
}

std::expected<void, EditRefusal> convert_track_to_audio(project::TrackId track) {
	::Output* const old_output = output_for(track);
	if (old_output == nullptr || old_output->type == OutputType::AUDIO) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (!model::instances_of(*currentSong, *old_output).empty()) {
		return cant_become_audio(EditRefusal::InstrumentHasClips);
	}

	auto* const instrument_clip = static_cast<InstrumentClip*>(currentSong->getClipWithOutput(old_output));
	int32_t clip_index = -1;
	if (instrument_clip != nullptr) {
		if (instrument_clip->containsAnyNotes()) {
			return cant_become_audio(EditRefusal::NotEmpty);
		}
		if (currentSong->getClipWithOutput(old_output, false, instrument_clip) != nullptr) {
			return cant_become_audio(EditRefusal::InstrumentHasClips); // more than its one clip
		}
		// replaceInstrumentClipWithAudioClip() swaps it in place in sessionClips, so it has to be in there. An
		// arrangement-only clip isn't, and would otherwise be written to index -1.
		clip_index = currentSong->live.clips.session_clips.getIndexForClip(instrument_clip);
		if (clip_index == -1) {
			if (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E266");
			}
			return cant_become_audio(EditRefusal::InstrumentHasClips);
		}
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!
	end_track_audition(track);
	old_output->cutAllSound();

	AudioOutput* new_output = nullptr;
	Clip* new_clip = nullptr;
	if (instrument_clip != nullptr) {
		// The track's one clip replaced too, by an audio clip on a new audio track.
		new_clip = currentSong->replaceInstrumentClipWithAudioClip(instrument_clip, clip_index);
		if (new_clip == nullptr) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return std::unexpected{EditRefusal::InsufficientRam};
		}
		new_output = static_cast<AudioOutput*>(new_clip->output);
		// The new audio track went in at the head of the song's order: one row down keeps the arrangement still.
		const auto& persistent = currentSong->persistentView;
		set_arrangement_navigation_keeping_rows(persistent.xScroll[NAVIGATION_ARRANGEMENT],
		                                        persistent.xZoom[NAVIGATION_ARRANGEMENT],
		                                        persistent.arrangementYScroll - 1);
	}
	else {
		new_output = currentSong->createNewAudioOutput(old_output);
		if (new_output == nullptr) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return std::unexpected{EditRefusal::InsufficientRam};
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		new_output->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));
	}

	raise_tracks_changed();
	if (legacy_arranger_lands()) {
		arrangerView.replace_row_output(old_output, *new_output);
	}
	type_leds_off();
	view.displayOutputName(new_output);
	view.setActiveModControllableTimelineCounter(new_clip);
	return {};
}

bool move_track(project::TrackId track, int8_t direction) {
	::Output* const output = output_for(track);
	if (output == nullptr || (direction != 1 && direction != -1)) {
		return false;
	}
	if (direction > 0 ? output->next == nullptr : currentSong->live.media.first_output == output) {
		return false;
	}
	actionLogger.deleteAllLogs();
	currentSong->moveOutput(output, direction);
	return true;
}

std::expected<void, EditRefusal> delete_track(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (currentSong->getNumOutputs() <= 1) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_DELETE_FINAL_CLIP));
		return std::unexpected{EditRefusal::FinalClip};
	}
	for (const model::InstanceView instance : model::instances_of(*currentSong, *output)) {
		if (instance.clip != nullptr) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_DELETE_ALL_TRACKS_CLIPS_FIRST));
			return std::unexpected{EditRefusal::InstrumentHasClips};
		}
	}
	if (currentSong->getSessionClipWithOutput(output) != nullptr) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_TRACK_STILL_HAS_CLIPS_IN_SESSION));
		return std::unexpected{EditRefusal::InstrumentHasClips};
	}

	// Undo records can still point at this output (the deletion of a clip instance, or of an arrangement-only clip,
	// that was on it), so they can't outlive it. As with the other track deletions, this isn't undoable.
	actionLogger.deleteAllLogs();
	{
		edits::Context ctx{*currentSong, currentSong->project};
		edits::writes::clear(ctx, *output); // none of its instances has a clip, so none is lost
	}
	output->cutAllSound();
	currentSong->deleteOrHibernateOutput(output);

	raise_tracks_changed();
	if (legacy_arranger_lands()) {
		arrangerView.auditionEnded();
		arrangerView.repopulateOutputsOnScreen(true);
	}
	return {};
}

::deluge::ui::scenes::bind::TrackEdits& track_edits() {
	static constinit HostTrackEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
