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
/// @brief The MIDI resolver: which control each target answers to, from a device's stack, the default stack and the
///        factory map.
///
/// A stack names mappings files bottom first, the last on top. Within a stack each target takes its binding from the
/// topmost map that binds it, and within a map from its first binding of it; a binding with no control unbinds the
/// target there, hiding every map below. A device's stack goes over the default stack, which goes over the factory
/// map, target by target. The song's own bindings are not resolved here.

#include "project/midi_settings.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deluge::project {

/// @brief A mappings file and the name stacks know it by.
struct NamedMappings {
	std::string name;
	MidiMappings mappings;
	bool operator==(const NamedMappings&) const = default;
};

/// @brief What the resolver resolves.
struct ResolveInput {
	std::span<const NamedMappings> library;                  ///< every mappings file a stack may name
	std::span<const std::vector<std::string>> device_stacks; ///< each device's stack, bottom first, by device index
	std::span<const std::string> default_stack;              ///< the default stack, bottom first
	const MidiMappings* factory{nullptr};                    ///< the factory map, under everything; none for none
};

/// @brief A device stack's binding of a target.
struct DeviceControl {
	std::size_t device{0};              ///< the device's index in ResolveInput::device_stacks
	std::optional<MidiControl> control; ///< none: the stack unbinds the target
	bool operator==(const DeviceControl&) const = default;
};

/// @brief One target's control in each layer.
struct ResolvedTarget {
	BindingTarget target;
	std::vector<DeviceControl> devices;  ///< each device stack that binds the target, in device order
	std::optional<MidiControl> fallback; ///< the default stack's binding, else the factory's; none when unbound
	bool operator==(const ResolvedTarget&) const = default;
};

/// @brief A number that identifies @p target: equal for equal targets, different for different ones.
/// @param target The target.
/// @return Its key: a command's kind and number, or a param's scope, space and id.
[[nodiscard]] uint64_t target_key(const BindingTarget& target);

/// @brief Resolves every target any layer names.
/// @param input The library and the stacks.
/// @return One entry per target, in the order first seen scanning the factory map, then the default stack's maps
///         bottom first, then each device's stack's maps bottom first. A stack name the library lacks is skipped.
[[nodiscard]] std::vector<ResolvedTarget> resolve(const ResolveInput& input);

/// @brief The control @p target answers to for a message the devices @p applying apply to.
/// @param target   The resolved target.
/// @param applying Device indices, in the order they take precedence.
/// @return The first applying device's binding that has one (an unbinding included), else the fallback.
[[nodiscard]] std::optional<MidiControl> control_in_force(const ResolvedTarget& target,
                                                          std::span<const std::size_t> applying);

/// @brief The control a legacy learned slot (LearnedMIDI, MidiCommand) holds.
/// @param channel_or_zone 0–15 a channel, 16/17 the lower/upper zone; plus 18 for a CC, plus 36 for a program change;
///                        255 for none.
/// @param note_or_cc      The note, CC or program; 255 for any.
/// @return The control; none for an unlearned slot or a channel past a program change's.
[[nodiscard]] std::optional<MidiControl> control_of_legacy(uint8_t channel_or_zone, uint8_t note_or_cc);

/// @brief Whether @p control answers a message offered as a legacy slot would be offered it.
/// @param control         The control.
/// @param channel_or_zone The offered channel in the legacy encoding (control_of_legacy()).
/// @param note_or_cc      The offered note, CC or program.
/// @return Whether the channels are the same and the control's number is any or the same. A control on the follow
///         channel answers nothing: MIDI follow matches its own channels.
[[nodiscard]] bool answers(const MidiControl& control, uint8_t channel_or_zone, uint8_t note_or_cc);

} // namespace deluge::project
