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

#include "io/midi/midi_bindings.h"

#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "midi/device.h"
#include "util/functions.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace project = deluge::project;

namespace {

template <GlobalMIDICommand Legacy, project::GlobalCommand Model>
constexpr bool kSameCommand = util::to_underlying(Legacy) == std::to_underlying(Model);

static_assert(kSameCommand<GlobalMIDICommand::PLAYBACK_RESTART, project::GlobalCommand::PLAYBACK_RESTART>);
static_assert(kSameCommand<GlobalMIDICommand::PLAY, project::GlobalCommand::PLAY>);
static_assert(kSameCommand<GlobalMIDICommand::RECORD, project::GlobalCommand::RECORD>);
static_assert(kSameCommand<GlobalMIDICommand::TAP, project::GlobalCommand::TAP>);
static_assert(kSameCommand<GlobalMIDICommand::LOOP, project::GlobalCommand::LOOP>);
static_assert(
    kSameCommand<GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING, project::GlobalCommand::LOOP_CONTINUOUS_LAYERING>);
static_assert(kSameCommand<GlobalMIDICommand::UNDO, project::GlobalCommand::UNDO>);
static_assert(kSameCommand<GlobalMIDICommand::REDO, project::GlobalCommand::REDO>);
static_assert(kSameCommand<GlobalMIDICommand::FILL, project::GlobalCommand::FILL>);
static_assert(kSameCommand<GlobalMIDICommand::TRANSPOSE, project::GlobalCommand::TRANSPOSE>);
static_assert(kSameCommand<GlobalMIDICommand::NEXT_SONG, project::GlobalCommand::NEXT_SONG>);
static_assert(kSameCommand<GlobalMIDICommand::SHIFT, project::GlobalCommand::SHIFT>);
static_assert(project::kGlobalCommandCount <= kNumGlobalMIDICommands);

constexpr int32_t kMaxLegacyNumber = 255;

/// Whether @p control answers @p channel and @p note, @p note being any int (all notes off is -32768).
bool controlAnswers(const project::MidiControl& control, int32_t channel, int32_t note) {
	if (channel < 0 || channel > kMaxLegacyNumber) {
		return false;
	}
	const auto legacy_channel = static_cast<uint8_t>(channel);
	if (note < 0 || note > kMaxLegacyNumber) {
		return !control.number && project::answers(control, legacy_channel, 0);
	}
	return project::answers(control, legacy_channel, static_cast<uint8_t>(note));
}

/// What the legacy channel encoding adds to a channel or zone for a control of @p kind.
int32_t kindOffset(deluge::control::ControlKind kind) {
	switch (kind) {
	case deluge::control::ControlKind::Cc:
		return IS_A_CC;
	case deluge::control::ControlKind::ProgramChange:
		return IS_A_PC;
	case deluge::control::ControlKind::Note:
	default:
		return 0;
	}
}

} // namespace

MidiBindings::MidiBindings() {
	for (size_t c = 0; c < commands_.size(); c++) {
		commands_[c].target = project::CommandBindingTarget{.command = static_cast<project::GlobalCommand>(c)};
	}
}

bool MidiBindings::upToDate() const {
	if (!resolved_) {
		return false;
	}
	for (size_t c = 0; c < sources_.slots.size(); c++) {
		const LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
		const Sources::Slot& seen = sources_.slots[c];
		if (seen.cable != slot.cable || seen.any_port != slot.any_port || seen.channel_or_zone != slot.channelOrZone
		    || seen.note_or_cc != slot.noteOrCC) {
			return false;
		}
	}
	return sources_.sound == midiFollow.ccToSoundTarget && sources_.global == midiFollow.ccToGlobalTarget;
}

void MidiBindings::capture() {
	for (size_t c = 0; c < sources_.slots.size(); c++) {
		const LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
		sources_.slots[c] = {.cable = slot.cable,
		                     .any_port = slot.any_port,
		                     .channel_or_zone = slot.channelOrZone,
		                     .note_or_cc = slot.noteOrCC};
	}
	sources_.sound = midiFollow.ccToSoundTarget;
	sources_.global = midiFollow.ccToGlobalTarget;
}

void MidiBindings::refresh() {
	if (upToDate()) {
		return;
	}
	// marked resolved only once the rebuild is done: a rebuild that throws (out of memory) is retried next lookup
	resolved_ = false;
	rebuild();
	capture();
	resolved_ = true;
}

void MidiBindings::rebuild() {
	const AdaptedSettings adapted = adaptEngineSettings(
	    std::span<const LearnedMIDI>{midiEngine.globalMIDICommands, kNumGlobalMIDICommands}, midiFollow);
	const std::vector<project::ResolvedTarget> resolved = project::resolve(project::ResolveInput{
	    .library = adapted.library,
	    .device_stacks = adapted.device_stacks,
	    .default_stack = adapted.default_stack,
	    .factory = &factoryFollowMappings(),
	});
	devices_ = adapted.devices;

	for (size_t c = 0; c < commands_.size(); c++) {
		commands_[c] = project::ResolvedTarget{
		    .target = project::CommandBindingTarget{.command = static_cast<project::GlobalCommand>(c)},
		    .devices = {},
		    .fallback = std::nullopt};
	}
	sound_.fill(std::nullopt);
	global_.fill(std::nullopt);
	for (const project::ResolvedTarget& target : resolved) {
		if (const auto* command = std::get_if<project::CommandBindingTarget>(&target.target)) {
			commands_[std::to_underlying(command->command)] = target;
			continue;
		}
		const auto& param = std::get<project::ParamBindingTarget>(target.target);
		const std::optional<project::MidiControl> control = project::control_in_force(target, {});
		if (!control || control->type != project::MidiControlType::Cc || control->channel != project::kFollowChannel
		    || !control->number || *control->number >= sound_.size()) {
			continue;
		}
		auto& table = param.scope == project::ParamScope::Sound ? sound_ : global_;
		if (!table[*control->number]) {
			table[*control->number] = param.param;
		}
	}
	for (const ExtraFollowCc& extra : adapted.extra_follow_ccs) {
		auto& table = extra.target.scope == project::ParamScope::Sound ? sound_ : global_;
		if (!table[extra.cc]) {
			table[extra.cc] = extra.target.param;
		}
	}
}

bool MidiBindings::commandAnswers(project::GlobalCommand command, const deluge::midi::Device& from,
                                  const deluge::control::Control& control) const {
	const project::ResolvedTarget& target = commands_[std::to_underlying(command)];
	// The first device, in device order, that binds the command and applies (every device when not differentiating,
	// else one whose cable hears `from`) gives the control: control_in_force() over the applying devices, without
	// listing them on the message path.
	const std::optional<project::MidiControl>* bound_control = &target.fallback;
	for (const project::DeviceControl& bound : target.devices) {
		const AdaptedDevice& device = devices_[bound.device];
		if (!MIDIDeviceManager::differentiatingInputsByDevice
		    || deluge::midi::matches_input(device.cable, device.any_port, from)) {
			bound_control = &bound.control;
			break;
		}
	}
	if (!bound_control->has_value()) {
		return false;
	}
	const int32_t offset = kindOffset(control.kind);
	return controlAnswers(**bound_control, control.channel + offset, control.number)
	       || (control.zone && controlAnswers(**bound_control, *control.zone + offset, control.number));
}

deluge::ui::controls::FollowTables MidiBindings::followTables() const {
	return {.sound = sound_, .global = global_};
}

MidiBindings& midiBindings() {
	static MidiBindings instance;
	instance.refresh();
	return instance;
}
