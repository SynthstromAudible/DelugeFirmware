#include "ui/scenes/bind/ports/learn_sink.h"
#include "gui/ui/shell_host/learn_sink.h"
#include "gui/ui/shell_host/ports.h"
#include "model/action/action_logger.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "io/midi/device_registry.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_settings_app.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/instrument.h"
#include "model/lane_owner.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/midi_devices.h"

#include "plugin/types/param.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/midi_devices.h"
import std.compat;
import deluge.midi.device_id;

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::LearnedBinding;

/// @brief Make @p binding what @p learned holds, or clear it for nullopt, as the menu's learn items wrote the engine's
///        slot: the cable the device names, the channel or zone, and the number. A binding naming a device with no
///        cable stores nothing.
void store(::LearnedMIDI& learned, const std::optional<LearnedBinding>& binding) {
	if (!binding) {
		learned.clear();
		return;
	}
	deluge::midi::Device* cable = nullptr;
	if (binding->device) {
		cable = midi::cable_of(*binding->device);
		if (cable == nullptr) {
			return;
		}
	}
	learned.cable = cable;
	learned.any_port = false; // learned from this cable
	learned.channelOrZone = binding->channel_or_zone.value_or(MIDI_CHANNEL_NONE);
	learned.noteOrCC = binding->note_or_cc.value_or(project::MidiCommand::kNone);
}

/// @brief A mapping learned or unlearned: the sidebars that flash a track's learned input read the tracks again.
void learns_changed() {
	base::notify::raise(base::notify::Dirty::GridSidebar);
}

/// A learn's or unlearn's undo step: its own, never part of a run, wherever it was made (a pad's learn is the root
/// view's).
constexpr edits::StepOpening kLearnStep{
    .type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED, .from_menu = true};

/// The learns, applied to the current song.
class HostLearnSink final : public deluge::ui::scenes::bind::LearnSink {
public:
	bool learn(project::MappingTarget target, std::optional<project::MidiCommand> command,
	           std::optional<deluge::ui::scenes::bind::LearnInput> input) override {
		if (currentSong == nullptr) {
			return false;
		}
		if (!command) {
			// `MenuItemWithCCLearning::unlearnAction`: the menu unlearns only a param's knob, which marks the current
			// instrument edited (`SoundEditor::markInstrumentAsEdited`), as `learn_knob` does for the learn.
			edits::UnlearnMapping edit{std::move(target)};
			if (!applied(edit, kLearnStep)) {
				return false;
			}
			if (Instrument* instrument = getCurrentInstrument()) {
				instrument->beenEdited();
			}
			learns_changed();
			return true;
		}
		std::optional<edits::InputLearn> learned_input;
		if (input) {
			learned_input =
			    edits::InputLearn{.cable = midi::cable_of(input->device), .channel_or_zone = input->channel_or_zone};
		}
		edits::LearnMapping edit{project::Mapping{.source = std::move(*command), .target = std::move(target)},
		                         std::nullopt, learned_input};
		if (!applied(edit, kLearnStep)) {
			return false;
		}
		learns_changed();
		return true;
	}

	bool learn_knob(const project::OwnerParamTarget& target, midi::DeviceId device, int32_t which_knob,
	                int32_t midi_channel) override {
		if (currentSong == nullptr) {
			return false;
		}
		const std::optional<model::EffectsOwner> effects = bridge::effectsOwnerAt(*currentSong, target.owner);
		const model::LaneOwner owner = bridge::controlsSlotAt(*currentSong, target.owner);
		if (!effects || model::is_none(owner)) {
			return false;
		}
		namespace params = modulation::params;
		const modulation::KnobTarget knob = bridge::knobOfControl(
		    target.param, effects->sound != nullptr ? params::Kind::UnpatchedSound : params::Kind::UnpatchedGlobal);
		if (!knob) {
			return false;
		}
		// `SoundEditor::modEncoderAction` learns a mod knob in the current output's knob mode.
		::Output* output = getCurrentOutput();
		const int32_t mode = midi_channel >= 16 && output != nullptr ? output->modKnobMode : 0;
		// A mod knob names no device, whose cable is null.
		if (!edits::learnKnobOn(owner, knob, midi::cable_of(device), which_knob, mode, midi_channel)) {
			return false;
		}
		// `SoundEditor::markInstrumentAsEdited`.
		if (Instrument* instrument = getCurrentInstrument()) {
			instrument->beenEdited();
		}
		return true;
	}

	void learn_global(project::GlobalCommand command, std::optional<LearnedBinding> binding) override {
		// `midi::Command`'s learns and unlearn (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`) write the
		// slot; the MIDI settings learn or unlearn it from there, saved when the settings menu closes.
		store(midiEngine.globalMIDICommands[std::to_underlying(command)], binding);
		deluge::midi::settings::slot_changed(command);
	}

	void learn_follow(project::FollowInput input, std::optional<LearnedBinding> binding) override {
		// `midi::FollowChannel`'s learns, unlearn and value write
		// (`origin/main:src/deluge/gui/menu_item/midi/follow/follow_channel.h`).
		store(midiEngine.midiFollowChannelType[std::to_underlying(input)], binding);
	}

	void end_press_session() override { iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_MIDI_LEARN); }

	void clear_mono_expression(uint32_t output_id) override {
		if (currentSong == nullptr) {
			return;
		}
		Output* const output = currentSong->outputForId(output_id);
		if (output == nullptr || output->type == OutputType::AUDIO) {
			return;
		}
		// The expression lanes the instrument plays from: its active clip's, or its own with no clip
		const ::Clip* const clip = static_cast<Instrument*>(output)->getActiveClip();
		const project::OwnerId owner =
		    clip != nullptr ? project::OwnerId::clip(clip->id()) : project::OwnerId::instrument(output_id);
		for (uint32_t dimension = 0; dimension < kNumExpressionDimensions; dimension++) {
			const project::ParamAddress address = project::ParamAddress::of(
			    owner, {.space = project::ParamSpace::EXPRESSION, .id = plugin::ParamId{dimension}});
			if (const std::optional<bridge::LaneTarget> lane = bridge::lane_at(*currentSong, address)) {
				automation::set_current_value_no_reversion(*lane, 0);
			}
		}
	}
};

} // namespace

deluge::ui::scenes::bind::LearnSink& learn_sink() {
	static HostLearnSink sink;
	return sink;
}

} // namespace deluge::gui::shell_host
