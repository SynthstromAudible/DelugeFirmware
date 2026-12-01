/// @file
/// @brief The host's `ClipEdits`: the clip-screen edits a scene asks for, each through the one legacy function that
///        makes it (the instrument clip view's scale-mode and root-note setup, the scale edits, the instrument buttons'
///        acquisition, the drum creator), so the scene and the legacy clip screens share it.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/edits/change_scale.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/clip_edits.h"

namespace deluge::gui::shell_host {

namespace {

InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(found) : nullptr;
}

class HostClipEdits final : public deluge::ui::scenes::bind::ClipEdits {
public:
	bool enter_scale_mode(project::ClipAddress clip, std::optional<int8_t> root) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return false;
		}
		ic->yScroll = instrumentClipView.setupForEnteringScaleMode(root ? *root : kDefaultCalculateRootNote);
		return true;
	}

	bool exit_scale_mode(project::ClipAddress clip) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return false;
		}
		ic->yScroll += instrumentClipView.setupForExitingScaleMode();
		return true;
	}

	bool change_root_note(project::ClipAddress clip, int8_t root) override {
		if (instrument_clip_at(clip) == nullptr) {
			return false;
		}
		instrumentClipView.setupChangingOfRootNote(root);
		return true;
	}

	bool cycle_scale() override {
		return currentSong != nullptr
		       && deluge::edits::change_scale(*currentSong, deluge::edits::scale::CycleScale{}) == Error::NONE;
	}

	bool set_scale(deluge::music::Scale scale) override {
		return static_cast<InstrumentClipMinder&>(instrumentClipView).setScale(scale);
	}

	bool change_device(project::ClipAddress clip, project::TrackKind kind) override {
		if (instrument_clip_at(clip) == nullptr) {
			return false;
		}
		switch (kind) {
		case project::TrackKind::KIT:
			return instrumentClipView.handleInstrumentChange(OutputType::KIT,
			                                                 deluge::storage::PresetConsumer::KeyboardNewInstrument,
			                                                 deluge::storage::PresetConsumer::KeyboardChangeType);
		case project::TrackKind::SYNTH:
			return instrumentClipView.handleInstrumentChange(OutputType::SYNTH,
			                                                 deluge::storage::PresetConsumer::KeyboardNewInstrument,
			                                                 deluge::storage::PresetConsumer::KeyboardChangeType);
		case project::TrackKind::MIDI_OUT:
			return static_cast<InstrumentClipMinder&>(instrumentClipView).changeOutputType(OutputType::MIDI_OUT);
		case project::TrackKind::CV:
			return static_cast<InstrumentClipMinder&>(instrumentClipView).changeOutputType(OutputType::CV);
		case project::TrackKind::AUDIO:
			return false;
		}
		return false;
	}

	bool add_kit_row(project::ClipAddress clip) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr || ic->output == nullptr || ic->output->type != OutputType::KIT) {
			return false;
		}
		auto* kit = static_cast<Kit*>(ic->output);
		if (kit->selected_drum() == nullptr) {
			return false;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, ic);
		ModelStackWithNoteRow* row =
		    kit->selected_drum()->lane()
		        ? deluge::bridge::drum_stack_on(*stack, *kit, ic, *kit->selected_drum()->lane())
		        : nullptr;
		if (row == nullptr) {
			return false;
		}
		instrumentClipView.enterDrumCreator(row, false);
		return true;
	}

	void set_affect_entire(project::ClipAddress clip, bool on) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return;
		}
		ic->affectEntire = on;
		view.setActiveModControllableTimelineCounter(ic);
	}

	void set_on_automation(project::ClipAddress clip, bool on) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->onAutomationClipView = on;
		}
	}

	void set_on_keyboard(project::ClipAddress clip, bool on) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->onKeyboardScreen = on;
		}
	}

	void shift_colour(project::ClipAddress clip, int32_t offset) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->setColourOffset(ic->colourOffset() + offset);
		}
	}

	void set_keyboard_state(project::ClipAddress clip, const project::KeyboardState& state) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->keyboardState = state;
		}
	}
};

} // namespace

deluge::ui::scenes::bind::ClipEdits& clip_edits() {
	static constinit HostClipEdits host;
	return host;
}

} // namespace deluge::gui::shell_host
