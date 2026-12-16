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

#include "control/midi_dispatch.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "midi/device.h"
#include "model/project_bridge/midi_command.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/midi_settings_projection.h"
#include "project/midi_settings_store.h"
#include "ui/controls/follow.h"
#include "util/functions.h"
#include "util/misc.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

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

} // namespace

MidiBindings::MidiBindings() {
	for (size_t c = 0; c < commands_.size(); c++) {
		commands_[c].target = project::CommandBindingTarget{.command = static_cast<project::GlobalCommand>(c)};
	}
}

void MidiBindings::refresh() {
	if (resolved_ && built_ == deluge::midi::settings::generation()) {
		return;
	}
	// marked resolved only once the rebuild is done: a rebuild that throws (out of memory) is retried next lookup
	resolved_ = false;
	rebuild();
	built_ = deluge::midi::settings::generation();
	resolved_ = true;
}

void MidiBindings::rebuild() {
	const project::MidiSettings& store = deluge::midi::settings::store();
	const project::ResolverSource source = project::resolver_source(store);
	devices_.clear();
	devices_.reserve(source.devices.size());
	for (const project::MidiDeviceRef& device : source.devices) {
		devices_.push_back(
		    BoundDevice{.cable = deluge::bridge::cable_for(device), .any_port = project::any_port_of(device)});
	}
	for (size_t c = 0; c < commands_.size(); c++) {
		commands_[c] = project::ResolvedTarget{
		    .target = project::CommandBindingTarget{.command = static_cast<project::GlobalCommand>(c)},
		    .devices = {},
		    .fallback = std::nullopt};
	}
	for (const project::ResolvedTarget& target : project::resolve(source.input(nullptr))) {
		if (const auto* command = std::get_if<project::CommandBindingTarget>(&target.target);
		    command != nullptr && std::to_underlying(command->command) < commands_.size()) {
			commands_[std::to_underlying(command->command)] = target;
		}
	}
	const project::FollowCcs ccs = project::follow_ccs(store, factoryFollowMappings());
	sound_ = ccs.sound;
	global_ = ccs.global;
}

bool MidiBindings::commandAnswers(project::GlobalCommand command, const deluge::midi::Device& from,
                                  const deluge::control::Control& control) const {
	const project::ResolvedTarget& target = commands_[std::to_underlying(command)];
	// The first device, in device order, that binds the command and applies (every device when not differentiating,
	// else one whose cable hears `from`) gives the control: control_in_force() over the applying devices, without
	// listing them on the message path.
	const std::optional<project::MidiControl>* bound_control = &target.fallback;
	for (const project::DeviceControl& bound : target.devices) {
		const BoundDevice& device = devices_[bound.device];
		if (!MIDIDeviceManager::differentiatingInputsByDevice
		    || deluge::midi::matches_input(device.cable, device.any_port, from)) {
			bound_control = &bound.control;
			break;
		}
	}
	if (!bound_control->has_value()) {
		return false;
	}
	// Transpose takes every note or CC on its channel: the number learned with it is kept, and not matched
	// (`LearnedMIDI::equalsChannelOrZone`, as main matches it).
	project::MidiControl answering = **bound_control;
	if (command == project::GlobalCommand::TRANSPOSE) {
		answering.number.reset();
	}
	const int32_t offset = deluge::midi::legacyKindOffset(control.kind);
	return controlAnswers(answering, control.channel + offset, control.number)
	       || (control.zone && controlAnswers(answering, *control.zone + offset, control.number));
}

deluge::ui::controls::FollowTables MidiBindings::followTables() const {
	return {.sound = sound_, .global = global_};
}

MidiBindings& midiBindings() {
	static MidiBindings instance;
	instance.refresh();
	return instance;
}
