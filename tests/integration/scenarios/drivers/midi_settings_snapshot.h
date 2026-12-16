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

#pragma once

/// @file
/// @brief What the app does with its MIDI settings, as JSON: which controls fire each global command from each device
///        (input differentiation off and on), which param each CC follows, each device's connection and zones, and
///        MIDI follow's settings. Written from the running app, so two ways of loading the same settings — next's XML
///        readers and the SETTINGS/MIDI store — can be compared by what they make the app do, not by how they hold it.

#include "control/midi_dispatch.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_bindings.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "midi/device_settings.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/mpe_zones.h"
#include "model/project_bridge/midi_command.h"
#include "project/device_settings.h"
#include "project/midi_command_codec.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/param_address.h"
#include "serialization/value.h"
#include "ui/controls/follow.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace deluge::scenarios::midi_settings {

using serialization::Value;

/// @brief A device's reference as JSON; `null` for a device the model cannot name.
inline Value device_json(midi::Device& device, bool any_port = false) {
	const std::optional<project::MidiDeviceRef> ref = bridge::reference_of(device, any_port);
	return ref ? project::encode_device(*ref) : Value::makeScalar("null", serialization::ScalarKind::LITERAL);
}

/// @brief A param target as the follow table's binding writes it, through the stage-1 codec.
inline Value param_json(const project::ParamTarget& param, project::ParamScope scope) {
	project::MidiMappings one;
	one.bindings.push_back({.control = project::MidiControl{.type = project::MidiControlType::Cc,
	                                                        .channel = project::kFollowChannel,
	                                                        .number = 0},
	                        .target = project::ParamBindingTarget{.param = param, .scope = scope}});
	const Value document = project::encode_midi_mappings(one, "snapshot");
	const Value* body = document.find("midiMappings");
	const Value* bindings = body != nullptr ? body->find("bindings") : nullptr;
	const Value* target =
	    bindings != nullptr && !bindings->items().empty() ? bindings->items().front().find("target") : nullptr;
	return target != nullptr ? *target : Value::makeMap();
}

/// @brief Every device a message can come from: DIN, the computer's three ports, then each hosted port.
inline std::vector<midi::Device*> devices() {
	std::vector<midi::Device*> all{&MIDIDeviceManager::dinMIDIPorts, &MIDIDeviceManager::upstreamUSBMIDICable1,
	                               &MIDIDeviceManager::upstreamUSBMIDICable2,
	                               &MIDIDeviceManager::upstreamUSBMIDICable3};
	MIDIDeviceManager::forEachHostedDevice([&all](midi::Device& device) { all.push_back(&device); });
	return all;
}

/// @brief The controls that fire each command from each device, with input differentiation set to @p differentiating.
inline Value commands_json(bool differentiating) {
	const bool was = MIDIDeviceManager::differentiatingInputsByDevice;
	MIDIDeviceManager::differentiatingInputsByDevice = differentiating;
	Value all = Value::makeArray();
	for (size_t c = 0; c < project::kGlobalCommandCount; c++) {
		Value per_device = Value::makeArray();
		for (midi::Device* device : devices()) {
			Value answering = Value::makeArray();
			for (const control::ControlKind kind :
			     {control::ControlKind::Note, control::ControlKind::Cc, control::ControlKind::ProgramChange}) {
				for (uint8_t channel = 0; channel < 16; channel++) {
					const int32_t corz = channelOrZone(device->expression_config().zones(midi::Direction::In), channel);
					const std::optional<uint8_t> zone =
					    corz >= 16 ? std::optional<uint8_t>{static_cast<uint8_t>(corz)} : std::nullopt;
					for (int32_t number = 0; number < 128; number++) {
						const control::Control probe{.kind = kind, .channel = channel, .zone = zone, .number = number};
						if (midiBindings().commandAnswers(static_cast<project::GlobalCommand>(c), *device, probe)) {
							answering.append(Value::makeScalar(std::to_string(static_cast<int>(kind)) + " "
							                                   + std::to_string(channel) + " "
							                                   + std::to_string(number)));
						}
					}
				}
			}
			Value entry = Value::makeMap();
			entry.set("device", device_json(*device));
			entry.set("answers", std::move(answering));
			per_device.append(std::move(entry));
		}
		all.append(std::move(per_device));
	}
	MIDIDeviceManager::differentiatingInputsByDevice = was;
	return all;
}

/// @brief The param each CC follows, sound then global, `null` for none.
inline Value follow_json() {
	const ui::controls::FollowTables tables = midiBindings().followTables();
	Value both = Value::makeMap();
	for (const auto& [name, table, scope] : {std::tuple{"sound", tables.sound, project::ParamScope::Sound},
	                                         std::tuple{"global", tables.global, project::ParamScope::Global}}) {
		Value ccs = Value::makeArray();
		for (const std::optional<project::ParamTarget>& param : table) {
			ccs.append(param ? param_json(*param, scope)
			                 : Value::makeScalar("null", serialization::ScalarKind::LITERAL));
		}
		both.set(name, std::move(ccs));
	}
	return both;
}

/// @brief Each device's connection settings and member-channel counts, in and out.
inline Value devices_json() {
	Value all = Value::makeArray();
	for (midi::Device* device : devices()) {
		const midi::DeviceSettings& s = device->settings();
		Value entry = Value::makeMap();
		entry.set("device", device_json(*device));
		entry.set("sendClock", Value::makeNumber(s.send_clock));
		entry.set("receiveClock", Value::makeNumber(s.receive_clock));
		entry.set("thru", Value::makeNumber(s.thru));
		entry.set("relative", Value::makeNumber(s.relative));
		entry.set("velocityToLevel", Value::makeNumber(s.velocity_to_level));
		for (const auto& [name, direction] :
		     {std::pair{"in", midi::Direction::In}, std::pair{"out", midi::Direction::Out}}) {
			const midi::MpeZones& zones = device->expression_config().zones(direction);
			Value counts = Value::makeMap();
			counts.set("lowerLastMember", Value::makeNumber(zones.lower_last_member()));
			counts.set("upperLastMember", Value::makeNumber(zones.upper_last_member()));
			entry.set(name, std::move(counts));
		}
		all.append(std::move(entry));
	}
	return all;
}

/// @brief MIDI follow's channels and settings as the engine holds them.
inline Value follow_settings_json() {
	Value settings = Value::makeMap();
	Value channels = Value::makeArray();
	for (LearnedMIDI& channel : midiEngine.midiFollowChannelType) {
		Value entry = Value::makeMap();
		entry.set("channelOrZone", Value::makeNumber(channel.channelOrZone));
		entry.set("device", channel.cable != nullptr ? device_json(*channel.cable, channel.any_port)
		                                             : Value::makeScalar("null", serialization::ScalarKind::LITERAL));
		channels.append(std::move(entry));
	}
	settings.set("channels", std::move(channels));
	settings.set("kitRootNote", Value::makeNumber(midiEngine.midiFollowKitRootNote));
	settings.set("feedbackChannel", Value::makeNumber(static_cast<int64_t>(midiEngine.midiFollowFeedbackChannelType)));
	settings.set("feedbackAutomation",
	             Value::makeNumber(static_cast<int64_t>(midiEngine.midiFollowFeedbackAutomation)));
	settings.set("feedbackFilter", Value::makeNumber(midiEngine.midiFollowFeedbackFilter));
	settings.set("displayParamPopup", Value::makeNumber(midiEngine.midiFollowDisplayParam));
	return settings;
}

/// @brief The whole snapshot.
inline Value snapshot() {
	Value all = Value::makeMap();
	all.set("commandsUndifferentiated", commands_json(false));
	all.set("commandsDifferentiated", commands_json(true));
	all.set("follow", follow_json());
	all.set("devices", devices_json());
	all.set("followSettings", follow_settings_json());
	return all;
}

} // namespace deluge::scenarios::midi_settings
