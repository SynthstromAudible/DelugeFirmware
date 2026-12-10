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

#include "definitions_cxx.hpp"
#include "midi/message.h"
#include "midi/protocol/expression_input.h"
#include "midi/protocol/held_notes.h"
#include "midi/protocol/rpn.h"
#include "midi/protocol/sysex_router.h"

#include "midi/sysex_reassembler.h"
#include "model/model_stack.h"
#include "util/c_string.h"
#include <array>
#include <optional>

// These numbers are what get stored just in the internal Deluge flash memory to represent things.
#define VENDOR_ID_NONE 0
#define VENDOR_ID_UPSTREAM_USB 1
#define VENDOR_ID_DIN 2
#define VENDOR_ID_UPSTREAM_USB2 3
#define VENDOR_ID_UPSTREAM_USB3 4

#define MIDI_DIRECTION_INPUT_TO_DELUGE 0
#define MIDI_DIRECTION_OUTPUT_FROM_DELUGE 1

#define MPE_ZONE_LOWER_NUMBERED_FROM_0 0
#define MPE_ZONE_UPPER_NUMBERED_FROM_0 1

class MIDICable;
class Serializer;
class Deserializer;

class MIDIPort {
public:
	void writeToFile(Serializer& writer, char const* tagName);
	bool worthWritingToFile();
	void readFromFile(Deserializer& reader, MIDICable* deviceToSendMCMsOn);

	/// The port's MPE zones (both directions) and, on the input port, its pitch bend ranges, with their rules
	/// (`src/midi/protocol`).
	deluge::midi::ExpressionInput expression;

	[[nodiscard]] const deluge::midi::MpeZones& zones() const { return expression.zones(); }
	[[nodiscard]] uint8_t lowerZoneLastMemberChannel() const { return zones().lower_last_member(); } // 0 means off
	[[nodiscard]] uint8_t upperZoneLastMemberChannel() const { return zones().upper_last_member(); } // 15 means off
	/// Both zones as given, neither moved out of the other's way (the menu's settings, a test's fixture).
	void setZoneLastMemberChannels(uint8_t lower, uint8_t upper) {
		(void)expression.set_zones(deluge::midi::MpeZones::with_last_members(lower, upper));
	}
};

/// `channel`'s MPE zone as the app numbers it (`MIDI_CHANNEL_MPE_LOWER_ZONE`/`UPPER_ZONE`), or the channel itself.
[[nodiscard]] inline int32_t channelOrZone(const deluge::midi::MpeZones& zones, int32_t channel) {
	const auto zone = zones.zone_of(static_cast<uint8_t>(channel));
	if (!zone) {
		return channel;
	}
	return *zone == deluge::midi::Zone::Lower ? MIDI_CHANNEL_MPE_LOWER_ZONE : MIDI_CHANNEL_MPE_UPPER_ZONE;
}

/// The zone a learned `channelOrZone` names: only `MIDI_CHANNEL_MPE_LOWER_ZONE`/`UPPER_ZONE` do; a channel, a CC
/// (`channel + IS_A_CC`) or a program change names none.
[[nodiscard]] inline std::optional<deluge::midi::Zone> mpeZoneOf(int32_t channelOrZone) {
	switch (channelOrZone) {
	case MIDI_CHANNEL_MPE_LOWER_ZONE:
		return deluge::midi::Zone::Lower;
	case MIDI_CHANNEL_MPE_UPPER_ZONE:
		return deluge::midi::Zone::Upper;
	default:
		return std::nullopt;
	}
}
/// The app's zone index (`MPE_ZONE_LOWER_NUMBERED_FROM_0`/`UPPER_`) for a protocol zone.
[[nodiscard]] inline int32_t mpeZoneIndexOf(deluge::midi::Zone zone) {
	return zone == deluge::midi::Zone::Lower ? MPE_ZONE_LOWER_NUMBERED_FROM_0 : MPE_ZONE_UPPER_NUMBERED_FROM_0;
}
/// The protocol bend range kind for the app's `BEND_RANGE_MAIN`/`BEND_RANGE_FINGER_LEVEL`, and back.
[[nodiscard]] inline deluge::midi::BendRangeKind bendRangeKindOf(int32_t whichBendRange) {
	return whichBendRange == BEND_RANGE_MAIN ? deluge::midi::BendRangeKind::Main : deluge::midi::BendRangeKind::Member;
}
[[nodiscard]] inline int32_t whichBendRangeOf(deluge::midi::BendRangeKind kind) {
	return kind == deluge::midi::BendRangeKind::Main ? BEND_RANGE_MAIN : BEND_RANGE_FINGER_LEVEL;
}

class MIDIInputChannel {
public:
	/* These are stored as full-range 16-bit values (scaled up from 7 or 14-bit MIDI depending on which), and you'll
	 * want to scale this up again to 32-bit to use them. X and Y may be both positive and negative, and Z may only be
	 * positive (so has been scaled up less from incoming bits). These default to 0. These are just for
	 * MelodicInstruments. For Drums, the values get stored in the Drum itself.
	 */
	std::array<int16_t, kNumExpressionDimensions> defaultInputMPEValues{0};
};

/*
 * MidiDevice primarily holds configuration settings and associated data - the sendMessage function
 * is used only during setup, and data is r/w directly from the super device (connectedUSBMIDIDevice)
 * or the serial ports as applicable
 * See MIDIDeviceManager or midiengine.cpp for details
 */

enum class clock_setting { NONE, RECEIVE, SEND, BOTH };

/// A MIDI cable connection. Stores all state specific to a given cable and its contained ports and channels.
class MIDICable {
public:
	MIDICable();
	virtual void writeToFlash(uint8_t* memory) = 0;
	virtual char const* getDisplayName() = 0;
	/// @brief This cable as a hosted USB device, or null for any other kind (the firmware has no RTTI).
	[[nodiscard]] virtual class MIDICableUSBHosted* asHosted() { return nullptr; }

	/// The input port's zones and bend ranges.
	[[nodiscard]] deluge::midi::ExpressionInput& expressionInput() {
		return ports[MIDI_DIRECTION_INPUT_TO_DELUGE].expression;
	}
	[[nodiscard]] const deluge::midi::ExpressionInput& expressionInput() const {
		return ports[MIDI_DIRECTION_INPUT_TO_DELUGE].expression;
	}
	/// An input zone's bend range, `whichBendRange` as `BEND_RANGE_...`.
	[[nodiscard]] uint8_t zoneBendRange(deluge::midi::Zone zone, int32_t whichBendRange) const {
		return expressionInput().zone_bend_range(zone, bendRangeKindOf(whichBendRange));
	}
	/// An input channel's own (main) bend range, 0 while none has been received. There is none for finger level:
	/// a channel outside any zone is not MPE.
	[[nodiscard]] uint8_t channelBendRange(int32_t channel) const {
		return expressionInput().channel_bend_range(static_cast<uint8_t>(channel));
	}

	/// Used to decide if the given message should be output on a channel
	[[nodiscard]] virtual bool wantsToOutputMIDIOnChannel(deluge::midi::Message message, int32_t filter) const;

	/// @name File IO functions
	/// @{
	void writeReferenceToFile(Serializer& writer, char const* tagName = "device");
	void writeToFile(Serializer& writer, char const* tagName);
	void readFromFile(Deserializer& reader);
	bool worthWritingToFile();
	void writePorts(Serializer& writer);
	/// @}

	/// @name Low-level Device I/O
	/// @{

	/// Send a MIDI message
	virtual void sendMessage(deluge::midi::Message message) = 0;

	/// Send a chunk of SYSEX data.
	///
	/// @param data Data to send. Should include the 0xf0 and 0xf7 start/stop bytes.
	/// @param len Number of bytes in data, including the start/stop bytes.
	virtual void sendSysex(const uint8_t* data, int32_t len) = 0;

	/// Get the number of bytes available in the send buffer.
	[[nodiscard]] virtual size_t sendBufferSpace() const = 0;

	/// @}
	/// @name High-level IO functions
	/// @{

	/// Send MPE control messages
	void sendAllMCMs();

	inline void sendCC(int32_t channel, int32_t cc, int32_t value) {
		sendMessage(deluge::midi::Message::control_change(channel, cc, value));
	}
	void sendRPN(int32_t channel, int32_t rpnMSB, int32_t rpnLSB, int32_t valueMSB);
	// @}

	inline bool hasDefaultVelocityToLevelSet() { return defaultVelocityToLevel; }

	// Only 2 ports per device, but this is functionally set in stone due to existing code
	// Originally done to ease integration to the midi device setting menu
	MIDIPort ports[2];

	/// Each input channel's registered-parameter selection (CC 101/100) and data entry.
	deluge::midi::RpnTracker rpn;
	/// The notes received on this cable and not yet released: an MPE zone change releases those on the channels it
	/// moves.
	deluge::midi::HeldNotes held;

	MIDIInputChannel inputChannels[16];

	int32_t defaultVelocityToLevel;

	// 0 if not connected. For USB devices, the bits signal a connection of the corresponding connectedUSBMIDIDevices[].
	// Of course there'll usually just be one bit set, unless two of the same device are connected.
	uint8_t connectionFlags;
	bool sendClock;    // whether to send clocks to this device
	bool receiveClock; // whether to receive clocks from this device
	bool is_relative;  // whether this device receive's relative cc's (used with midi takeover)
	bool midi_thru;    // whether this device should have its input sent to the output (used with midi thru)
	deluge::midi::SysexReassembler incomingSysex; // rebuilds the SysEx messages arriving on this cable
	/// The ID this cable's last Deluge command came under; the cable sends its replies under it, so a tool still on the
	/// deprecated developer ID is answered in kind while one on the Deluge ID, on another cable, is not.
	deluge::midi::SysexId sysexReplyId = deluge::midi::SysexId::Deluge;

protected:
	// These go both into SETTINGS/MIDIDevices.XML and also any song/preset
	// files where there's a reference to this Device.
	virtual void writeReferenceAttributesToFile(Serializer& writer) = 0;

	// These only go into SETTINGS/MIDIDevices.XML
	void writeDefinitionAttributesToFile(Serializer& writer);
};
