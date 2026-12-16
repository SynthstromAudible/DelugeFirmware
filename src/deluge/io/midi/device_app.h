/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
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
/// @brief What the app does with a MIDI device that the device's own data does not: its name on the display, its
///        reference in flash and in files, and the readings of its input bend ranges.

#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"
#include <cstdint>

class Serializer;
class Deserializer;

/// @brief The device as the display names it: DIN's and each upstream port's string, or a hosted device's name.
[[nodiscard]] char const* displayName(const deluge::midi::Device& device);

/// @brief The device's reference in the flash settings: an id for DIN and upstream, the USB ids for a hosted device.
void writeDeviceToFlash(const deluge::midi::Device& device, uint8_t* memory);

/// @brief The attributes a reference to the device carries, in song and preset files.
void writeReferenceAttributes(const deluge::midi::Device& device, Serializer& writer, bool any_port = false);
/// @brief A reference to the device, as a tag of its own.
void writeReferenceToFile(const deluge::midi::Device& device, Serializer& writer, char const* tagName = "device",
                          bool any_port = false);

/// @brief An input zone's bend range, @p whichBendRange as `BEND_RANGE_...`.
[[nodiscard]] uint8_t zoneBendRange(const deluge::midi::ExpressionConfig& config, deluge::midi::Zone zone,
                                    int32_t whichBendRange);
/// @brief An input channel's own (main) bend range, 0 while none has been received. There is none for finger level: a
///        channel outside any zone is not MPE.
[[nodiscard]] uint8_t channelBendRange(const deluge::midi::ExpressionConfig& config, int32_t channel);
