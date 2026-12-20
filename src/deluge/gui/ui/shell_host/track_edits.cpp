/// @file
/// @brief The host's `TrackEdits`: a held clip's track type, preset and colour, as legacy's session view changed them
///        (its type buttons, LOAD, SELECT and the grid's colour turn), and a track's by its id, as the arranger's held
///        row changes them (its type buttons, LOAD, SELECT turned and pressed, the vertical encoder, SAVE and the empty
///        row's pad). The views call these, so each has one copy.

#include "gui/ui/shell_host/track_edits.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "definitions.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/arrangement_scroll.h"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/track_audition.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/topology/topology_snapshot.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "util/outcome.h"

#include "base/notify/dirty_set.h"
#include "base/panic.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/session_root.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/audio_input_for.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/session/output_swaps.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/next_free_channel.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/load/preset_acquirer.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include "base/error.h"
#include "definitions.h"
#include "project/clip_address.h"
import std.compat;

using deluge::model::output_swaps::change_output_type;

using deluge::storage::load::presetAcquirer;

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

/// @brief The arrangement's grid and sidebar marked changed, as a track joining, changing, stepping or going changes
///        them: the scene's next frame reads the tracks again.
void raise_tracks_changed() {
	base::notify::raise(base::notify::Dirty::GridMain);
	base::notify::raise(base::notify::Dirty::GridSidebar);
	arrangerTracksChanged();
}

/// @brief A track became @p now, a new type or its next preset: the arranger's row and its held audition follow it,
///        and while the arranger is on screen the knobs go to its clip, or to nothing when it has none, as the
///        arranger's type and preset keys point them. A completion landing after the arranger was left leaves the
///        knobs to the view now showing.
void track_replaced(::Output* now) {
	if (now == nullptr) {
		return;
	}
	raise_tracks_changed();
	if (arrangerOnScreen()) {
		deluge::gui::shell_host::focus_knobs_on(now->getActiveClip());
	}
}

/// @brief Whether @p output may not become @p type, as the arranger's type buttons refuse it: an audio track never, a
///        kit to or from a track with notes not.
std::optional<EditRefusal> type_change_refused(::Output& output, OutputType type) {
	if (output.type == OutputType::AUDIO) {
		return EditRefusal::CantConvertType;
	}
	if ((output.type == OutputType::KIT || type == OutputType::KIT) && !output.isEmpty()) {
		return EditRefusal::NotEmpty;
	}
	return std::nullopt;
}

class HostTrackEdits final : public ::deluge::ui::scenes::bind::TrackEdits {
public:
	std::expected<void, EditRefusal> change_type(project::ClipAddress address, project::TrackKind kind) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			return std::unexpected{EditRefusal::RecordingToArrangement};
		}
		// An audio clip does not become an instrument clip.
		if (clip->type == ClipType::AUDIO) {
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
			if (instrument->type == type) {
				return {};
			}
			const bool taken =
			    change_output_type(type, *instrument_clip, true, storage::PresetConsumer::SessionRowsChangeType);
			// MIDI and CV change at once, and fail only when no channel is free; a synth or kit waits on the
			// preset's acquisition, whose completion redraws the row.
			if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
				return taken ? std::expected<void, EditRefusal>{} : std::unexpected{EditRefusal::NoUnusedChannels};
			}
			return std::unexpected{EditRefusal::Pending};
		}
		if (instrument->type == type) {
			return {};
		}
		// MIDI and CV read no card, so they change at once; a synth or kit acquires its preset first.
		if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
			deluge::model::session_model::complete_change_output_type(type, instrument, nullptr, edits::kTrackStep);
			return {};
		}
		storage::PresetRequest request{
		    .consumer = storage::PresetConsumer::SessionChangeType,
		    .outputType = type,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .oldInstrument = instrument,
		    .opening = edits::kTrackStep,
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

	std::expected<void, EditRefusal> navigate_preset(project::ClipAddress address, int8_t offset) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			return std::unexpected{EditRefusal::RecordingToArrangement};
		}
		if (clip->type != ClipType::INSTRUMENT) {
			edits::scrollAudioModeFor(*static_cast<AudioOutput*>(clip->output), offset);
			return {};
		}
		if (!grid_layout()) {
			deluge::model::output_swaps::navigate_presets_for_clip(offset, *static_cast<InstrumentClip*>(clip),
			                                                       swap_context(), true);
			return {};
		}
		Output* old = clip->output;
		const edits::StepOpening opening = edits::preset_step_on(project::TrackId{old->id().value_or(0)});
		// A MIDI or CV track re-channels its instrument and reads no card; a synth or kit acquires the next preset.
		if (old->type == OutputType::MIDI_OUT || old->type == OutputType::CV) {
			deluge::model::session_model::complete_navigate(offset, old, nullptr, opening, sessionClipForLayout());
			return {};
		}
		storage::PresetRequest request{
		    .consumer = storage::PresetConsumer::SessionNavigate,
		    .outputType = old->type,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .offset = offset,
		    .doBlink = true,
		    .oldInstrument = static_cast<Instrument*>(old),
		    .opening = opening,
		};
		// A dropped gesture leaves the track on its preset; the next turn dispatches again.
		(void)presetAcquirer.dispatch(request);
		return {};
	}

	void shift_track_colour(uint32_t output_id, int8_t offset, bool fine) override {
		for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			if (output->id() != std::optional<uint32_t>{output_id}) {
				continue;
			}
			// No Edit records a hue yet: no step holds it, and the history stays
			const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime};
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
	std::expected<void, EditRefusal> open_track_preset_browser(project::TrackId track,
	                                                           project::TrackKind kind) override {
		return shell_host::open_track_preset_browser(track, kind);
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
	void track_moves_scrolled(project::TrackId track) override { shell_host::track_moves_scrolled(track); }
	void end_track_moves(project::TrackId track) override { shell_host::end_track_moves(track); }
	std::expected<void, EditRefusal> delete_track(project::TrackId track) override {
		return shell_host::delete_track(track);
	}
};

} // namespace

std::expected<void, EditRefusal> create_track(int32_t place) {
	if (currentSong == nullptr || place < 0 || place > currentSong->getNumOutputs()) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerNewInstrument,
	    .outputType = OutputType::SYNTH,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .track_place = static_cast<int16_t>(place),
	};
	// A dropped gesture leaves the song as it was; the next press dispatches again.
	(void)presetAcquirer.dispatch(request);
	return std::unexpected{EditRefusal::Pending};
}

void complete_new_track(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		// No scene called this completion: the error is an outcome, which the load and save presenter shows.
		deluge::outcome::failed(acquired.error, deluge::base::notify::Where::SessionEdit);
		return;
	}
	Instrument* const instrument = acquired.instrument;
	if (acquired.wasHibernating) {
		currentSong->removeInstrumentFromHibernationList(instrument);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	instrument->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));

	// The new track goes at its place, one undo step; the first place scrolls the arrangement a row, so the tracks
	// already there stay still.
	if (!acquired.alreadyInSong) {
		const int32_t place = request.track_place;
		edits::Context ctx{*currentSong, currentSong->project};
		edits::CreateTrack create{edits::park_new_output(*currentSong, *instrument), place};
		Action* step = nullptr;
		if (edits::apply(ctx, create, edits::kTrackStep, &step) == Error::NONE && place <= 0) {
			currentSong->persistentView.arrangementYScroll++;
			if (step != nullptr) {
				actionLogger.updateAction(step); // a redo scrolls as the gesture did
			}
		}
	}
	raise_tracks_changed();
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
	end_track_audition(track);
	auto* const old = static_cast<Instrument*>(output);
	// MIDI and CV read no card, so they change at once; a synth or kit acquires its preset first. Either is one step.
	if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		track_replaced(currentSong->changeOutputType(old, type, edits::kTrackStep));
		return {};
	}
	const storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerChangeType,
	    .outputType = type,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .oldInstrument = old,
	    .opening = edits::kTrackStep,
	};
	// A dropped gesture leaves the track on its instrument, its audition ended as a release ends it.
	(void)presetAcquirer.dispatch(request);
	return std::unexpected{EditRefusal::Pending};
}

void complete_track_type(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	track_replaced(currentSong->applyChangeOutputType(request.oldInstrument, acquired,
	                                                  request.opening.value_or(edits::kTrackStep)));
}

std::expected<void, EditRefusal> open_track_preset_browser(project::TrackId track, project::TrackKind kind) {
	::Output* const output = output_for(track);
	if (output == nullptr || (kind != project::TrackKind::SYNTH && kind != project::TrackKind::KIT)) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	const OutputType type = output_type_of(kind);
	if (const std::optional<EditRefusal> refused = type_change_refused(*output, type)) {
		return std::unexpected{*refused};
	}
	actionLogger.deleteAllLogs();
	deluge::gui::ui::set_ui_mode(UI_MODE_NONE);
	end_track_audition(track);
	(void)ui::openPresetLoadBrowser(type, *static_cast<Instrument*>(output), nullptr);
	return {};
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
	// One step for a run of turns on the track, the replaces' new tracks included
	const edits::StepOpening opening = edits::preset_step_on(track);
	// A MIDI or CV track re-channels its instrument and reads no card; a synth or kit acquires the next preset.
	if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
		const project::Channel before = deluge::model::output_swaps::channel_of(*output);
		::Output* const now = currentSong->navigateThroughPresetsForInstrument(output, offset, opening);
		if (now == output && deluge::model::output_swaps::channel_of(*output) != before) {
			deluge::outcome::raise(
			    deluge::outcome::OutcomeKind::OutputTypeBlink,
			    deluge::base::notify::BlinkOutcome{static_cast<uint8_t>(output->type), deluge::base::notify::kNoId});
		}
		track_replaced(now);
		return;
	}
	const storage::PresetRequest request{
	    .consumer = storage::PresetConsumer::ArrangerNavigate,
	    .outputType = output->type,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .offset = offset,
	    .doBlink = true,
	    .oldInstrument = static_cast<Instrument*>(output),
	    .opening = opening,
	};
	// A dropped gesture leaves the track on its preset; the next turn dispatches again.
	(void)presetAcquirer.dispatch(request);
}

void complete_track_preset(const storage::PresetRequest& request, const storage::AcquireResult& acquired) {
	track_replaced(currentSong->applyNavigateThroughPresets(
	    request.oldInstrument, acquired,
	    request.opening.value_or(edits::preset_step_on(project::TrackId{request.oldInstrument->id().value_or(0)}))));
}

std::expected<void, EditRefusal> convert_track_to_audio(project::TrackId track) {
	::Output* const old_output = output_for(track);
	if (old_output == nullptr || old_output->type == OutputType::AUDIO) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (!model::instances_of(*currentSong, *old_output).empty()) {
		return std::unexpected{EditRefusal::InstrumentHasClips};
	}

	auto* const instrument_clip = static_cast<InstrumentClip*>(currentSong->getClipWithOutput(old_output));
	int32_t clip_index = -1;
	if (instrument_clip != nullptr) {
		if (instrument_clip->containsAnyNotes()) {
			return std::unexpected{EditRefusal::NotEmpty};
		}
		if (currentSong->getClipWithOutput(old_output, false, instrument_clip) != nullptr) {
			return std::unexpected{EditRefusal::InstrumentHasClips}; // more than its one clip
		}
		// replaceInstrumentClipWithAudioClip() swaps it in place in sessionClips, so it has to be in there. An
		// arrangement-only clip isn't, and would otherwise be written to index -1.
		clip_index = currentSong->live.clips.session_clips.getIndexForClip(instrument_clip);
		if (clip_index == -1) {
			if (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E266");
			}
			return std::unexpected{EditRefusal::InstrumentHasClips};
		}
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!
	end_track_audition(track);
	old_output->cutAllSound();

	AudioOutput* new_output = nullptr;
	Clip* new_clip = nullptr;
	if (instrument_clip != nullptr) {
		// The track's one clip replaced too, by an audio clip on a new audio track.
		const int32_t place = currentSong->getOutputIndex(old_output);
		const int32_t y_scroll = currentSong->persistentView.arrangementYScroll;
		new_clip = currentSong->replaceInstrumentClipWithAudioClip(instrument_clip, clip_index);
		if (new_clip == nullptr) {
			return std::unexpected{EditRefusal::InsufficientRam};
		}
		new_output = static_cast<AudioOutput*>(new_clip->output);
		// The new audio track went in at the head of the song's order, and the old track's removal may have scrolled
		// the rows too: the audio track goes back to the converted track's place and the scroll back to what it was,
		// so every track keeps its row.
		for (int32_t at = 0; at < place; ++at) {
			currentSong->moveOutput(new_output, 1);
		}
		const auto& persistent = currentSong->persistentView;
		set_arrangement_navigation(persistent.xScroll[NAVIGATION_ARRANGEMENT], persistent.xZoom[NAVIGATION_ARRANGEMENT],
		                           y_scroll);
	}
	else {
		new_output = currentSong->createNewAudioOutput(old_output);
		if (new_output == nullptr) {
			return std::unexpected{EditRefusal::InsufficientRam};
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		new_output->setupWithoutActiveClip(setupModelStackWithSong(memory, currentSong));
	}

	raise_tracks_changed();
	deluge::outcome::raise(
	    deluge::outcome::OutcomeKind::OutputTypeBlink,
	    deluge::base::notify::BlinkOutcome{static_cast<uint8_t>(OutputType::AUDIO), deluge::base::notify::kNoId});
	deluge::gui::shell_host::focus_knobs_on(new_clip);
	return {};
}

bool move_track(project::TrackId track, int8_t direction) {
	::Output* const output = output_for(track);
	if (output == nullptr || (direction != 1 && direction != -1)) {
		return false;
	}
	// The bounds are the records' order, which the list follows
	const auto tracks = currentSong->project.topology.tracks();
	if (tracks.empty() || (direction > 0 ? tracks.back().id == track : tracks.front().id == track)) {
		return false;
	}
	// One undo step for the held track's moves, which its release closes
	edits::Context ctx{*currentSong, currentSong->project};
	edits::MoveTrack move{track, direction};
	return edits::apply(ctx, move, edits::track_order_step(track)) == Error::NONE;
}

namespace {

/// @return The newest step, while it holds @p track's moves and takes more; else null.
Action* open_moves_of(project::TrackId track) {
	Action* const newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr && newest->type == edits::kTrackStep.type && newest->openForAdditions
	               && edits::holds_run(*newest, edits::track_order_run(track))
	           ? newest
			   : nullptr;
}

} // namespace

void track_moves_scrolled(project::TrackId track) {
	if (Action* const step = open_moves_of(track)) {
		actionLogger.updateAction(step); // a redo scrolls as the turns did
	}
}

void end_track_moves(project::TrackId track) {
	if (open_moves_of(track) != nullptr) {
		actionLogger.closeAction(edits::kTrackStep.type);
	}
}

std::expected<void, EditRefusal> delete_track(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	if (currentSong->getNumOutputs() <= 1) {
		return std::unexpected{EditRefusal::FinalClip};
	}
	for (const model::InstanceView instance : model::instances_of(*currentSong, *output)) {
		if (instance.clip != nullptr) {
			return std::unexpected{EditRefusal::InstrumentHasClips};
		}
	}
	if (currentSong->getSessionClipWithOutput(output) != nullptr) {
		return std::unexpected{EditRefusal::TrackHasSessionClips};
	}

	// One undo step: the track's output waits in the song's pool while the step holds it
	output->cutAllSound();
	const int32_t place = currentSong->getOutputIndex(output);
	edits::Context ctx{*currentSong, currentSong->project};
	edits::DeleteTrack remove{track};
	Action* step = nullptr;
	if (edits::apply(ctx, remove, edits::kTrackStep, &step) != Error::NONE) {
		return std::unexpected{EditRefusal::NothingThere};
	}
	currentSong->scrollArrangementAfterTrackLeft(place);
	if (step != nullptr) {
		actionLogger.updateAction(step); // a redo scrolls as the gesture did
	}

	raise_tracks_changed();
	return {};
}

::deluge::ui::scenes::bind::TrackEdits& track_edits() {
	static constinit HostTrackEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
