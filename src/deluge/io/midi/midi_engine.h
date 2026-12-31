/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "model/lane_owner.h"
import std.compat;
import deluge.midi.protocol;
import deluge.midi.device;
#ifdef __cplusplus

#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "playback/playback_handler.h"
#include <libdeluge/midi_io.h>
#include <libdeluge/timed_output.h>

class MIDIDrum;
class MIDIInstrument;
class MidiFollow;
class PlaybackHandler;

/// The source of a MIDI event. Can be one of a few different things, though we only keep track of the memory address of
/// the source and use that to distinguish between separate sources.
struct MIDISource {
	void const* source_{nullptr};

	MIDISource() = default;
	~MIDISource() = default;

	MIDISource(deluge::midi::Device const* cable) : source_(cable) {};
	MIDISource(MIDIInstrument const* instrument) : source_(instrument) {};
	MIDISource(PlaybackHandler const* handler) : source_(handler) {};
	MIDISource(MidiFollow const* follow) : source_(follow) {};
	MIDISource(MIDIDrum const* drum) : source_(drum) {};
	MIDISource(Sound const* sound) : source_(sound) {};

	MIDISource(deluge::midi::Device const& cable) : source_(&cable) {};
	MIDISource(MIDIInstrument const& instrument) : source_(&instrument) {};
	MIDISource(MIDIDrum const& drum) : source_(&drum) {};
	MIDISource(Sound const& sound) : source_(&sound) {};
	MIDISource(MidiFollow const& follow) : source_(&follow) {};
	MIDISource(PlaybackHandler const& handler) : source_(&handler) {};

	MIDISource(MIDISource const& other) = default;
	MIDISource(MIDISource&& other) = default;

	MIDISource& operator=(MIDISource const& other) = default;
	MIDISource& operator=(MIDISource&& other) = default;

	bool operator==(MIDISource const& other) const { return source_ == other.source_; }
};

/// @brief The one device an output goes to, as an input binding names it, or every device.
struct OutputDevice {
	/// The device: nullptr for every device.
	const deluge::midi::Device* device{nullptr};
	/// Every port of @p device's endpoint, as a binding saved without a port hears them.
	bool any_port{false};
};

class MidiEngine {
public:
	MidiEngine();

	void sendNote(MIDISource source, bool on, int32_t note, uint8_t velocity, uint8_t channel, int32_t filter);
	void sendCC(MIDISource source, int32_t channel, int32_t cc, int32_t value, int32_t filter, OutputDevice only = {});
	/// Reads the DIN port's received packets (at most 12 bytes' worth) and handles them.
	void checkIncomingDinMidi();
	static void check_incoming_usb();
	/// Reads every connected USB-MIDI device's received packets and handles them.
	void checkIncomingUsbMidi();
	/// Handles one received packet from @p from: a SysEx chunk goes to the group's reassembler, anything else is
	/// received as a message at the packet's stamp.
	void receivePacket(deluge::midi::GroupRef from, const DelugeMidiUmp& packet);

	void sendMidi(MIDISource source, deluge::midi::Message message, int32_t filter = kMIDIOutputFilterNoMPE,
	              bool sendUSB = true, OutputDevice only = {});
	void sendClock(MIDISource source, bool sendUSB = true, int32_t howMany = 1);
	void sendStart(MIDISource source);
	void sendStop(MIDISource source);
	void sendPositionPointer(MIDISource source, uint16_t positionPointer);
	void sendContinue(MIDISource source);

	void sendUsbMidi(deluge::midi::Message message, int32_t filter, OutputDevice only = {});
	void sendSerialMidi(deluge::midi::Message message);

	/// @brief Queues @p message on @p port at the output stamp, as one UMP packet on @p group (the USB cable; DIN
	///        ignores it). A message with no UMP form, or no room, is not sent.
	void writeMessage(DelugeMidiPort port, deluge::midi::Message message, uint8_t group);

	/// @brief Starts sending the SysEx @p head followed by @p tail (framed by `F0` and `F7` between them) on @p port's
	///        @p cable, and sends what fits now; the MIDI routine sends the rest as the port has room.
	/// @return False, sending nothing, when every sender is taken, while that cable's previous SysEx is still going, or
	///         for a message over `SysexSender::kCapacity` bytes or unframed.
	bool sendSysex(DelugeMidiPort port, uint8_t cable, std::span<const uint8_t> head, std::span<const uint8_t> tail);

	/// @brief Sends what fits of each SysEx in progress; while no computer is connected, abandons those on its port.
	void pumpOutgoingSysex();
	/// @brief The computer went: abandons and frees the SysEx senders on its port (the board forgets what it had
	///        half-sent there with the connection).
	void abandon_peripheral_sysex();

	/// @name Sending to a device: to its routes
	/// @{

	/// @brief @p message to each of @p device's routes that may send.
	void send(deluge::midi::Device& device, deluge::midi::Message message);
	/// @brief The SysEx @p data (framed by `F0` and `F7`) to @p device's first route, under the ID its requests use.
	///        Shorter than a port takes (DIN 3 bytes, USB 6), unframed, or with no route: not sent.
	void send_sysex(deluge::midi::Device& device, const uint8_t* data, int32_t len);
	/// @brief A reply to a SysEx received on @p from: to its device's first route, under the ID its group's requests
	/// use.
	void send_sysex(deluge::midi::GroupRef from, const uint8_t* data, int32_t len);
	/// @brief Room in @p device's first route's port, in bytes of serial MIDI; 0 with no route.
	[[nodiscard]] size_t send_buffer_space(const deluge::midi::Device& device) const;
	/// @brief Whether a SysEx sent to @p device now would be taken: its first route may send, a computer is there for
	///        the USB peripheral's port, and that route's sender is not still sending an earlier one. A sender drops a
	///        SysEx it cannot take, so a caller whose message cannot be made again asks first.
	[[nodiscard]] bool can_send_sysex(const deluge::midi::Device& device) const;
	/// @brief Registered parameter @p number on @p channel set to @p value, as its five control changes.
	void send_rpn(deluge::midi::Device& device, uint8_t channel, uint16_t number, uint8_t value);
	/// @brief The MPE configuration messages for each of @p device's output zones that is on.
	void announce_output_zones(deluge::midi::Device& device);
	/// @brief Abandons and frees the SysEx senders on @p port: it went away.
	void forget_port(DelugeMidiPort port);
	/// @brief A connection's protocol state, @p group, is about to be freed: nothing the engine queued (a SysEx request
	/// waiting on the card) refers to it after, and no reply goes to the connection.
	void connection_gone(const deluge::midi::GroupProtocol& group);
	/// @brief A group nothing feeds: where a queued SysEx request from a connection that went points, its reply route
	/// one that may not send.
	[[nodiscard]] static deluge::midi::GroupProtocol& gone_group();
	/// @}

	void sendPGMChange(MIDISource source, int32_t channel, int32_t pgm, int32_t filter);
	void sendAllNotesOff(MIDISource source, int32_t channel, int32_t filter);
	void sendBank(MIDISource source, int32_t channel, int32_t num, int32_t filter);
	void sendSubBank(MIDISource source, int32_t channel, int32_t num, int32_t filter);
	/// Send pitch bend
	///
	/// @param bend Bend amount. Only the lower 14 bits are used
	void sendPitchBend(MIDISource source, int32_t channel, uint16_t bend, int32_t filter);
	/// @param value Pressure amount. Saturated into 0-127
	void sendChannelAftertouch(MIDISource source, int32_t channel, int32_t value, int32_t filter);
	/// @param value Pressure amount. Saturated into 0-127
	void sendPolyphonicAftertouch(MIDISource source, int32_t channel, int32_t value, uint8_t noteCode, int32_t filter);

	/// The play-timeline stamp MIDI sent from now on goes out at (see libdeluge/timed_output.h). The render sets it to
	/// where it is in its window; between renders it is the end of the last window. CV and gates have their own,
	/// AudioEngine::cvGateStamp().
	void setOutputStamp(uint32_t stamp) { outputStamp_.store(stamp, std::memory_order_relaxed); }
	[[nodiscard]] uint32_t outputStamp() const { return outputStamp_.load(std::memory_order_relaxed); }

	// If bit "16" (actually bit 4) is 1, this is a program change. (Wait, still?)
	LearnedMIDI globalMIDICommands[kNumGlobalMIDICommands]{};

	bool midiThru;
	LearnedMIDI midiFollowChannelType[kNumMIDIFollowChannelTypesIncludingTracks]{}; // A, B, C, Track 1-16
	MIDIFollowFeedbackChannelType midiFollowFeedbackChannelType; // NONE, A, B, C, Track, Track + A/B/C
	uint8_t midiFollowKitRootNote;
	bool midiFollowDisplayParam;
	MIDIFollowFeedbackAutomationMode midiFollowFeedbackAutomation;
	bool midiFollowFeedbackFilter;
	MIDITakeoverMode midiTakeover;
	bool midiSelectKitRow;

	// shared buffer for formatting sysex messages.
	// Not safe for use in interrupts.
	uint8_t sysex_fmt_buffer[1024]{};

	/// Inject a MIDI message for processing into the event stream
	///
	/// @param from The device and group the message arrived on
	/// @param message The message, as it arrived (MIDI thru forwards it unchanged)
	/// @param timer Timestamp corresponding to this byte reception. Null if the source device doesn't provide timing
	/// data.
	void midiMessageReceived(deluge::midi::GroupRef from, const deluge::midi::Message& message,
	                         uint32_t* timer = nullptr);

	/// Acts on a SysEx message the group of @p from completed and its protocol routed.
	///
	/// @param from The device and group the SysEx arrived on
	/// @param received The message, framed by `F0` and `F7`, in the group's reassembly buffer, and its request
	void midiSysexReceived(deluge::midi::GroupRef from, const deluge::midi::ReceivedSysex& received);

	/// @brief What takes a HID SysEx command: its device and group, and its payload from the first byte.
	using HidHandler = void (*)(deluge::midi::GroupRef from, const uint8_t* data, int32_t len);
	/// @brief Install @p handler for HID commands, or none (null), which drops them.
	void set_hid_handler(HidHandler handler) { hid_handler_ = handler; }

private:
	HidHandler hid_handler_ = nullptr;
	using EventStackStorage = std::array<MIDISource, 16>;
	/// Storage for the stack of currently being processed MIDI events. When a new event is received, this is searched
	/// to make sure it wasn't generated in a loop.
	EventStackStorage eventStack_{};
	/// Top of the event stack. If this is equal to eventStack_.begin(), the stack is empty.
	EventStackStorage::iterator eventStackTop_{};

	/// See setOutputStamp(). The render sets it at each window while the interaction tier's sends read it: one word
	/// whose newest value is its meaning, so relaxed.
	std::atomic<uint32_t> outputStamp_{DELUGE_STAMP_NOW};
};

/// @brief Whether the USB stack is open; `MidiEngine::checkIncomingUsbMidi` reads USB-MIDI only while it is.
extern uint8_t usbCurrentlyInitialized;

extern MidiEngine midiEngine;

extern "C" {
#endif
extern uint16_t g_usb_usbmode;
/// App-owned re-entrancy guard against `MidiEngine::check_incoming_usb` re-entering
/// `deluge_midi_service`; see midi_engine.cpp's definition for the full rationale.
/// Declared once here; every user includes this header rather than re-declaring it.
extern volatile uint32_t usbLock;
#ifdef __cplusplus
}
#endif
