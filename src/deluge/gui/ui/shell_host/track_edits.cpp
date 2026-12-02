/// @file
/// @brief The host's `TrackEdits`: a held clip's track type, preset and colour, as legacy's session view changed them
///        (its type buttons, LOAD, SELECT and the grid's colour turn), moved here so the view and the session scene
///        run one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/audio_input_for.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "ui/scenes/bind/ports/track_edits.h"

namespace deluge::gui::shell_host {

namespace {

using ::deluge::ui::scenes::bind::EditRefusal;

/// @brief The grid's coarse colour step: an eighth of the hue wheel and a little.
constexpr float kColourStep = 22.5882352941f;

::Clip* clip_for(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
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

bool grid_layout() {
	return currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
}

class HostTrackEdits final : public ::deluge::ui::scenes::bind::TrackEdits {
public:
	std::expected<void, EditRefusal> change_type(project::ClipAddress address, project::TrackKind kind) override {
		::Clip* clip = clip_for(address);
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
		::Clip* clip = clip_for(address);
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
			return;
		}
		actionLogger.deleteAllLogs();
		(void)ui::openPresetLoadBrowser(output_type_of(kind), *static_cast<Instrument*>(clip->output), nullptr);
	}

	void navigate_preset(project::ClipAddress address, int8_t offset) override {
		::Clip* clip = clip_for(address);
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
};

} // namespace

::deluge::ui::scenes::bind::TrackEdits& track_edits() {
	static constinit HostTrackEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
