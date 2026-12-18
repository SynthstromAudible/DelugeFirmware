/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "io/midi/midi_device_manager.h"
#include "midi/device.h"
#include "storage/storage_manager.h"
import std.compat;

#define MIDI_MESSAGE_NONE 0
#define MIDI_MESSAGE_NOTE 1
#define MIDI_MESSAGE_CC 2

namespace deluge::midi {
class Device;
} // namespace deluge::midi
namespace deluge::serialization {
class Value;
}
namespace deluge::storage {
using deluge::serialization::Value;
}
enum class MIDIMatchType { NO_MATCH, CHANNEL, MPE_MEMBER, MPE_MASTER };
class LearnedMIDI {
public:
	LearnedMIDI();
	void clear();

	constexpr bool equalsCable(deluge::midi::Device* newCable) const {
		if (!MIDIDeviceManager::differentiatingInputsByDevice) {
			return true;
		}
		return newCable != nullptr ? deluge::midi::matches_input(cable, any_port, *newCable) : cable == nullptr;
	}

	constexpr bool equalsChannelOrZone(deluge::midi::Device* newCable, int32_t newChannelOrZone) const {
		return (newChannelOrZone == channelOrZone && equalsCable(newCable));
	}

	constexpr bool equalsNoteOrCC(deluge::midi::Device* newCable, int32_t newChannel, int32_t newNoteOrCC) const {
		return (newNoteOrCC == noteOrCC && equalsChannelOrZone(newCable, newChannel));
	}

	// The MPE matches read the zones of the group the message arrived on
	bool equalsChannelAllowMPE(deluge::midi::GroupRef from, int32_t newChannel);
	bool equalsChannelAllowMPEMasterChannels(deluge::midi::GroupRef from, int32_t newChannel);

	// Check that note or CC and channel match, does not check if channel in MPE zone
	inline bool equalsNoteOrCCAllowMPE(deluge::midi::GroupRef from, int32_t newChannel, int32_t newNoteOrCC) {
		return (newNoteOrCC == noteOrCC && equalsChannelAllowMPE(from, newChannel));
	}

	inline bool equalsNoteOrCCAllowMPEMasterChannels(deluge::midi::GroupRef from, int32_t newChannel,
	                                                 int32_t newNoteOrCC) {
		return (newNoteOrCC == noteOrCC && equalsChannelAllowMPEMasterChannels(from, newChannel));
	}
	MIDIMatchType checkMatch(deluge::midi::GroupRef from, int32_t channel);
	[[nodiscard]] inline bool containsSomething() const { return (channelOrZone != MIDI_CHANNEL_NONE); }

	// You must have determined that containsSomething() == true before calling this.
	inline bool isForMPEZone() { return (channelOrZone >= 16); }

	// You must have determined that isForMPEZone() == true before calling this.
	inline int32_t getMasterChannel() { return (channelOrZone - MIDI_CHANNEL_MPE_LOWER_ZONE) * 15; }

	void writeAttributesToFile(Serializer& writer, int32_t midiMessageType);
	void writeToFile(Serializer& writer, char const* commandName,
	                 int32_t midiMessageType); // Writes the actual tag in addition to the attributes

	inline void writeNoteToFile(Serializer& writer, char const* commandName) {
		writeToFile(writer, commandName, MIDI_MESSAGE_NOTE);
	}
	inline void writeCCToFile(Serializer& writer, char const* commandName) {
		writeToFile(writer, commandName, MIDI_MESSAGE_CC);
	}
	inline void writeChannelToFile(Serializer& writer, char const* commandName) {
		writeToFile(writer, commandName, MIDI_MESSAGE_NONE);
	}

	/// @brief Read channel/mpeZone/note from @p node, and the nested <device> via the reader's readChildObject bridge.
	///
	/// @pre @p reader is a ValueTreeDeserializer: songs and presets are opened as deluge::storage::TreeDocument.
	/// @param node            The tree node holding this command's fields.
	/// @param reader          The deserializer the nested <device> object is read through.
	/// @param midiMessageType MIDI_MESSAGE_* kind of the learned message.
	void readFromTree(const deluge::storage::Value& node, Deserializer& reader, int32_t midiMessageType);
	inline void readNoteFromTree(const deluge::storage::Value& node, Deserializer& reader) {
		readFromTree(node, reader, MIDI_MESSAGE_NOTE);
	}
	inline void readCCFromTree(const deluge::storage::Value& node, Deserializer& reader) {
		readFromTree(node, reader, MIDI_MESSAGE_CC);
	}
	inline void readChannelFromTree(const deluge::storage::Value& node, Deserializer& reader) {
		readFromTree(node, reader, MIDI_MESSAGE_NONE);
	}

	void readMPEZone(Deserializer& reader);

	deluge::midi::Device* cable{};
	/// With a hosted `cable`: any port of its endpoint is heard, not `cable`'s only (a reference saved without a port).
	bool any_port{false};
	// In addition to being set to channel 0 to 15, can also be MIDI_CHANNEL_MPE_LOWER_ZONE or
	// MIDI_CHANNEL_MPE_UPPER_ZONE. Channels 18-36 signify CCs on channels 1-16+MPE respectively. Check with the
	// constant IS_A_CC
	uint8_t channelOrZone{};
	uint8_t noteOrCC{};
};
