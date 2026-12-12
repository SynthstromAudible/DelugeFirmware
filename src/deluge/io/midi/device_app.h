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
///        reference in flash and in files, its entry in `MIDIDevices.XML`, and the readings of its input bend ranges.

#include "midi/device.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"
#include <cstdint>

class Serializer;
class Deserializer;

/// @brief The device as the display names it: DIN's and each upstream port's string, or a hosted device's name.
[[nodiscard]] char const* displayName(const deluge::midi::Device& device);

/// @brief The device's reference in the flash settings: an id for DIN and upstream, the USB ids for a hosted device.
void writeDeviceToFlash(const deluge::midi::Device& device, uint8_t* memory);

/// @brief The attributes a reference to the device carries, in `MIDIDevices.XML` and in song and preset files.
void writeReferenceAttributes(const deluge::midi::Device& device, Serializer& writer, bool any_port = false);
/// @brief A reference to the device, as a tag of its own.
void writeReferenceToFile(const deluge::midi::Device& device, Serializer& writer, char const* tagName = "device",
                          bool any_port = false);

/// @name The device's entry in `MIDIDevices.XML`
/// @{
void writeDeviceToFile(const deluge::midi::Device& device, Serializer& writer, char const* tagName);
/// @brief Reads a DIN or upstream device's entry. A hosted device's is read by `readAHostedDeviceFromFile`, which needs
///        its name and ids first.
void readDeviceFromFile(deluge::midi::Device& device, Deserializer& reader);
/// @brief Reads one of a device entry's settings or ports, @p tagName, into @p device.
/// @return Whether @p tagName is one; the caller exits the tag either way.
bool readDeviceTag(deluge::midi::Device& device, char const* tagName, Deserializer& reader);
/// @brief Whether the entry has anything a fresh device lacks.
[[nodiscard]] bool deviceWorthWriting(const deluge::midi::Device& device);
void writePorts(const deluge::midi::Device& device, Serializer& writer);
/// @brief One direction's MPE zones, as `MIDIDevices.XML` keeps them under @p tagName.
void writePort(const deluge::midi::Device& device, Serializer& writer, deluge::midi::Direction direction,
               char const* tagName);
/// @brief One direction's MPE zones from `MIDIDevices.XML`: each zone not already set (by the user or an MCM since)
///        takes the file's, yielding to the other; the output's are announced to the device as they are taken.
void readPort(deluge::midi::Device& device, Deserializer& reader, deluge::midi::Direction direction);
/// @brief Whether either of a direction's zones is on.
[[nodiscard]] bool portWorthWriting(const deluge::midi::Device& device, deluge::midi::Direction direction);
/// @}

/// @brief An input zone's bend range, @p whichBendRange as `BEND_RANGE_...`.
[[nodiscard]] uint8_t zoneBendRange(const deluge::midi::GroupProtocol& group, deluge::midi::Zone zone,
                                    int32_t whichBendRange);
/// @brief An input channel's own (main) bend range, 0 while none has been received. There is none for finger level: a
///        channel outside any zone is not MPE.
[[nodiscard]] uint8_t channelBendRange(const deluge::midi::GroupProtocol& group, int32_t channel);
