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

#include "io/midi/midi_engine.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "hid/hid_sysex.h"
#include "hid/led/indicator_leds.h"
#include "io/debug/log.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_follow.h"
#include "io/midi/sysex.h"
#include "libdeluge/midi_io.h"
#include "libdeluge/system.h"
#include "mem_functions.h"
#include "midi/protocol/clock.h"
#include "midi/sysex_sender.h"
#include "midi/ump.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "processing/engines/audio_engine.h"
#include "serialization/release_version.h"
#include "storage/smsysex.h"
#include "util/notify.h"
#include "util/output_trace.h"
#include "util/sound_menu_open.h"
#include <algorithm>
#include <array>
#include <span>
#include <utility>

using deluge::midi::Kind;
using deluge::midi::Message;

extern "C" {

// App-owned re-entrancy guard against `MidiEngine::check_incoming_usb` servicing
// re-entering `deluge_midi_service` while a call is already in flight (see its
// definition below). All MIDI transport — DIN and USB alike — is driven through
// the <libdeluge/midi_io.h> port + byte-stream boundary: the app reads/writes
// 4-byte USB-MIDI event packets on a device's port and packs/decodes them with
// the deluge_midi protocol library; the BSP owns the transfer mechanics
// (buffers, descriptors, send/receive state machine, re-arming), but does not
// read or write this guard.
volatile uint32_t usbLock = 0;
}

PLACE_SDRAM_DATA MidiEngine midiEngine{};

MidiEngine::MidiEngine() {
	midiThru = false;
	for (auto& midiChannelType : midiFollowChannelType) {
		midiChannelType.clear();
	}
	midiFollowKitRootNote = 36;
	midiFollowDisplayParam = false;
	midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::NONE;
	midiFollowFeedbackAutomation = MIDIFollowFeedbackAutomationMode::DISABLED;
	midiFollowFeedbackFilter = false;
	midiTakeover = MIDITakeoverMode::JUMP;
	midiSelectKitRow = false;

	// The USB-MIDI transport is initialised by deluge_midi_init(), called from
	// MIDIDeviceManager::init() before the USB stack is opened.

	eventStackTop_ = eventStack_.begin();
}

int32_t MidiEngine::getPotentialNumConnectedUSBMIDIDevices(int32_t ip) {
	bool potentiallyAHost = deluge_midi_usb_is_host();
	return potentiallyAHost ? MAX_NUM_USB_MIDI_DEVICES : 1;
}

void MidiEngine::sendNote(MIDISource source, bool on, int32_t note, uint8_t velocity, uint8_t channel, int32_t filter) {
	if (note < 0 || note >= 128) {
		return;
	}

	// This is the only place where velocity is limited like this. In the internal engine, it's allowed to go right
	// between 0 and 128
	velocity = std::max((uint8_t)1, velocity);
	velocity = std::min((uint8_t)127, velocity);

	if (on) {
		sendMidi(source, Message::note_on(channel, note, velocity), filter);
	}
	else {
		sendMidi(source, Message::note_off(channel, note, velocity), filter);
	}
}

void MidiEngine::sendAllNotesOff(MIDISource source, int32_t channel, int32_t filter) {
	sendMidi(source, Message::control_change(channel, 123, 0), filter);
}

/// Saturate a value into the 7 bits a MIDI data byte gets. Callers derive these from internal 32-bit parameter values,
/// which can land outside 0-127; letting one through sets bit 7 and the receiver reads it as a status byte instead - if
/// it falls in 0xF8-0xFF that's a spurious System Real-Time message (see #4821).
static uint8_t toDataByte(int32_t value) {
	return static_cast<uint8_t>(std::clamp<int32_t>(value, 0, 127));
}

void MidiEngine::sendCC(MIDISource source, int32_t channel, int32_t cc, int32_t value, int32_t filter) {
	sendMidi(source, Message::control_change(channel, cc, toDataByte(value)), filter);
}

void MidiEngine::sendClock(MIDISource source, bool sendUSB, int32_t howMany) {
	while (howMany--) {
		sendMidi(source, Message::clock(), kMIDIOutputFilterNoMPE, sendUSB);
	}
}

void MidiEngine::sendStart(MIDISource source) {
	playbackHandler.timeLastMIDIStartOrContinueMessageSent = AudioEngine::audioSampleTimer;
	sendMidi(source, Message::start());
}

void MidiEngine::sendContinue(MIDISource source) {
	playbackHandler.timeLastMIDIStartOrContinueMessageSent = AudioEngine::audioSampleTimer;
	sendMidi(source, Message::continue_playback());
}

void MidiEngine::sendStop(MIDISource source) {
	sendMidi(source, Message::stop());
}

void MidiEngine::sendPositionPointer(MIDISource source, uint16_t positionPointer) {
	sendMidi(source, Message::song_position(positionPointer));
}

void MidiEngine::sendBank(MIDISource source, int32_t channel, int32_t num, int32_t filter) {
	sendCC(source, channel, 0, num, filter);
}

void MidiEngine::sendSubBank(MIDISource source, int32_t channel, int32_t num, int32_t filter) {
	sendCC(source, channel, 32, num, filter);
}

void MidiEngine::sendPGMChange(MIDISource source, int32_t channel, int32_t pgm, int32_t filter) {
	sendMidi(source, Message::program_change(channel, pgm), filter);
}

void MidiEngine::sendPitchBend(MIDISource source, int32_t channel, uint16_t bend, int32_t filter) {
	sendMidi(source, Message::pitch_bend(channel, bend), filter);
}

void MidiEngine::sendChannelAftertouch(MIDISource source, int32_t channel, int32_t value, int32_t filter) {
	sendMidi(source, Message::channel_aftertouch(channel, toDataByte(value)), filter);
}

void MidiEngine::sendPolyphonicAftertouch(MIDISource source, int32_t channel, int32_t value, uint8_t noteCode,
                                          int32_t filter) {
	sendMidi(source, Message::poly_aftertouch(channel, noteCode, toDataByte(value)), filter);
}

void MidiEngine::sendMidi(MIDISource source, Message message, int32_t filter, bool sendUSB) {
	if (eventStackTop_ == eventStack_.end()) {
		// We're somehow 16 messages deep, reject this message.
		return;
	}

	EventStackStorage::const_iterator stackSearchIt{eventStackTop_};
	while (stackSearchIt != eventStack_.begin()) {
		stackSearchIt--;
		if ((*stackSearchIt) == source) {
			// We've already processed an event from this source, avoid infinite recursion and reject it
			return;
		}
	}
	*eventStackTop_ = source;
	++eventStackTop_;
	// The trace keeps its words: the status nibble, and the channel or (for a system message) the function nibble
	const uint8_t kind = std::to_underlying(message.kind);
	deluge::output_trace::noteMidi(kind >> 4, message.is_system() ? kind & 0x0F : message.channel, message.data1,
	                               message.data2);

	bool sendDIN = MIDIDeviceManager::dinMIDIPorts.wantsToOutputMIDIOnChannel(message, filter);
	if (sendUSB || sendDIN) {
		if (sendUSB) {
			sendUsbMidi(message, filter);
		}
		if (sendDIN) {
			sendSerialMidi(message);
		}
	}

	--eventStackTop_;
}

void MidiEngine::sendUsbMidi(Message message, int32_t filter) {
	// TODO: Differentiate between ports on usb midi
	for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {
		int32_t potentialNumDevices = getPotentialNumConnectedUSBMIDIDevices(ip);

		for (int32_t d = 0; d < potentialNumDevices; d++) {
			ConnectedUSBMIDIDevice* connectedDevice = &connectedUSBMIDIDevices[ip][d];
			if (!connectedDevice->canHaveMIDISent) {
				continue;
			}
			int32_t maxPort = connectedDevice->maxPortConnected;
			for (int32_t p = 0; p <= maxPort; p++) {
				// if device exists, it's not port 3 (for sysex)
				if (connectedDevice->cable[p]
				    && connectedDevice->cable[p] != &MIDIDeviceManager::upstreamUSBMIDICable3) {
					// if it's a clock (or sysex technically but we don't send that to this function)
					// or if it's a message that this channel wants
					if (connectedDevice->cable[p]->wantsToOutputMIDIOnChannel(message, filter)) {

						// On this port's virtual cable, the group
						writeMessage(connectedDevice->port, message, static_cast<uint8_t>(p));
					}
				}
			}
		}
	}
}

void MidiEngine::sendSerialMidi(Message message) {
	writeMessage(DELUGE_MIDI_DIN, message, 0);
}

namespace {
/// One SysEx sender per port and cable: DIN, then the USB peripheral's cables 0 to 2. At file scope, in SDRAM: each
/// holds a whole message.
PLACE_SDRAM_BSS std::array<deluge::midi::SysexSender, 4> outgoingSysex;
/// A batch on its way across the boundary.
PLACE_SDRAM_BSS std::array<DelugeUmpPacket, deluge::midi::SysexSender::kMaxBatch> outgoingBatch;
constexpr size_t kDinSender = 0;
constexpr size_t kFirstUsbSender = 1;
constexpr uint8_t kUsbSenderCables = 3;

/// The USB peripheral's port: the connection to a computer.
DelugeMidiPort usbPeripheralPort() {
	return deluge_midi_usb_port(0, 0);
}

/// The sender for @p port's @p cable, or none.
deluge::midi::SysexSender* senderFor(DelugeMidiPort port, uint8_t cable) {
	if (port == DELUGE_MIDI_DIN) {
		return &outgoingSysex[kDinSender];
	}
	if (port == usbPeripheralPort() && cable < kUsbSenderCables) {
		return &outgoingSysex[kFirstUsbSender + cable];
	}
	return nullptr;
}

DelugeUmpPacket packetOf(const deluge::midi::Ump& ump) {
	return DelugeUmpPacket{.words = {ump.words[0], ump.words[1], ump.words[2], ump.words[3]}};
}

/// Sends what fits of @p sender's SysEx on @p port at @p stamp.
void pump(deluge::midi::SysexSender& sender, DelugeMidiPort port, uint32_t stamp) {
	auto write = [port, stamp](std::span<const deluge::midi::Ump> batch) {
		std::ranges::transform(batch, outgoingBatch.begin(), packetOf);
		return deluge_midi_write_ump(port, outgoingBatch.data(), static_cast<uint32_t>(batch.size()), stamp);
	};
	sender.pump(write);
}
} // namespace

void MidiEngine::writeMessage(DelugeMidiPort port, Message message, uint8_t group) {
	// Queued whole or not at all: a partial message leaves receivers parsing half-messages (#5107)
	if (const auto ump = deluge::midi::to_ump(message, group)) {
		const DelugeUmpPacket packet = packetOf(*ump);
		(void)deluge_midi_write_ump(port, &packet, 1, outputStamp_);
	}
}

bool MidiEngine::sendSysex(DelugeMidiPort port, uint8_t cable, std::span<const uint8_t> head,
                           std::span<const uint8_t> tail) {
	deluge::midi::SysexSender* sender = senderFor(port, cable);
	if (sender == nullptr || !sender->start(head, tail, cable)) {
		return false;
	}
	pump(*sender, port, outputStamp_);
	return true;
}

void MidiEngine::pumpOutgoingSysex() {
	if (!deluge_midi_usb_peripheral_connected()) {
		const bool abandoned = std::ranges::any_of(std::span{outgoingSysex}.subspan(kFirstUsbSender),
		                                           [](const auto& sender) { return sender.busy(); });
		if (abandoned) {
			for (auto& sender : std::span{outgoingSysex}.subspan(kFirstUsbSender)) {
				sender.abandon();
			}
			// A write while no computer is connected forgets the board's half-sent SysEx too, so the next one starts
			// clean.
			(void)deluge_midi_write_ump(usbPeripheralPort(), nullptr, 0, outputStamp_);
		}
	}
	for (size_t i = 0; i < outgoingSysex.size(); i++) {
		if (outgoingSysex[i].busy()) {
			pump(outgoingSysex[i], i == kDinSender ? DelugeMidiPort{DELUGE_MIDI_DIN} : usbPeripheralPort(),
			     outputStamp_);
		}
	}
}

namespace {
/// Packets read per port per routine: four full USB transfers, above the one transfer per routine the app once read.
constexpr uint32_t kPacketsPerRead = 64;
/// One read's packets, at file scope so the MIDI routine's stack stays as it was.
PLACE_SDRAM_BSS std::array<DelugeMidiUmp, kPacketsPerRead> receivedPackets;
} // namespace

void MidiEngine::receivePacket(MIDICable& cable, const DelugeMidiUmp& packet) {
	const deluge::midi::Ump ump{.words = {packet.words[0], packet.words[1], packet.words[2], packet.words[3]}};
	if (ump.type() == deluge::midi::UmpType::Data64) {
		if (const auto sysex = cable.incomingSysex.push(ump)) {
			midiSysexReceived(cable, sysex->data(), static_cast<int32_t>(sysex->size()));
		}
		return;
	}
	if (const auto message = deluge::midi::from_ump(ump)) {
		uint32_t stamp = packet.stamp;
		midiMessageReceived(cable, *message, &stamp);
	}
}

void MidiEngine::checkIncomingDinMidi() {
	const uint32_t count = deluge_midi_read_ump(DELUGE_MIDI_DIN, receivedPackets.data(), receivedPackets.size());
	for (uint32_t i = 0; i < count; i++) {
		receivePacket(MIDIDeviceManager::dinMIDIPorts, receivedPackets[i]);
	}
}

uint8_t usbCurrentlyInitialized = false;

bool developerSysexCodeReceived = false;

void MidiEngine::midiSysexReceived(MIDICable& cable, uint8_t* data, int32_t len) {
	if (len < 4) {
		return;
	}
	unsigned payloadOffset = 2;
	// Non-real time universal SysEx broadcast
	if (data[1] == SysEx::SYSEX_UNIVERSAL_NONRT && data[2] == 0x7f) {
		// Identity request
		if (data[3] == SysEx::SYSEX_UNIVERSAL_IDENTITY && data[4] == 0x01) {
			const uint8_t reply[] = {
			    SysEx::SYSEX_START, SysEx::SYSEX_UNIVERSAL_NONRT,
			    0x7f, // Device channel, we don't have one yet
			    SysEx::SYSEX_UNIVERSAL_IDENTITY, 0x02,
			    // Manufacturer ID
			    SysEx::DELUGE_SYSEX_ID_BYTE0, SysEx::DELUGE_SYSEX_ID_BYTE1, SysEx::DELUGE_SYSEX_ID_BYTE2,
			    // 14bit device family LSB, MSB
			    SysEx::DELUGE_SYSEX_ID_BYTE3, 0,
			    // 14bit device family member LSB, MSB
			    0, 0,
			    // Four byte firmware version in human readable order
			    deluge::serialization::kReleaseVersion.major, deluge::serialization::kReleaseVersion.minor,
			    deluge::serialization::kReleaseVersion.patch, 0, SysEx::SYSEX_END};
			cable.sendSysex(reply, sizeof(reply));
		}
		return;
	}

	if (data[1] == SysEx::DELUGE_SYSEX_ID_BYTE0 && data[2] == SysEx::DELUGE_SYSEX_ID_BYTE1
	    && data[3] == SysEx::DELUGE_SYSEX_ID_BYTE2 && data[4] == SysEx::DELUGE_SYSEX_ID_BYTE3) {
		payloadOffset = 5;
		developerSysexCodeReceived = false;
	}
	else {
		if (data[1] != 0x7D)
			return;
		developerSysexCodeReceived = true;
	}
	// The payload includes the msgID and the ending 0F0
	int payloadLength = len - payloadOffset;
	if (payloadLength < 1) {
		// in this case it's garbage so just ignore it
		return;
	}
	uint8_t* payloadStart = data + payloadOffset;
	switch (data[payloadOffset]) {
	case SysEx::SysexCommands::Ping: // PING test message, reply
	{
		uint8_t longPong[] = {0xf0, 0x00, 0x21, 0x7B, 0x01, 0x7f, 0x00, 0xf7};
		if (len >= 8) {
			longPong[6] = data[6];
		}
		cable.sendSysex(longPong, sizeof longPong);
	} break;

	case SysEx::SysexCommands::Popup:
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_HELLO_SYSEX);
		break;

	case SysEx::SysexCommands::HID:
		HIDSysex::sysexReceived(cable, payloadStart, payloadLength);
		break;

	case SysEx::SysexCommands::Debug:
		// debug namespace: for sysex calls useful for debugging purposes
		// and/or might require a debug build to function.
		Debug::sysexReceived(cable, payloadStart, payloadLength);
		break;

	case SysEx::SysexCommands::Json:
		smSysex::sysexReceived(cable, payloadStart, payloadLength);
		break;

	case SysEx::SysexCommands::Pong: // PONG, reserved
		D_PRINTLN("Pong");
	default:
		break;
	}
}

void MidiEngine::check_incoming_usb() {
	bool usbLockNow = usbLock;

	if (!usbLockNow) {
		// Service the MIDI transport regularly: this pumps the HAL USB-stack task and
		// drains the pipe completions it records (received bytes, chained sends). The
		// usbLock guard stays app-side as the gate against re-entrant servicing.
		usbLock = 1;
		deluge_midi_service();
		usbLock = 0;
	}
}

void MidiEngine::checkIncomingUsbMidi() {
	// Input flows while the card is busy: the file-access SysEx handler waits for the card itself
	// (smSysex::handleNextSysEx).
	if (!usbCurrentlyInitialized) {
		return;
	}
	check_incoming_usb();

	for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {

		bool aPeripheral = !deluge_midi_usb_is_host();
		if (aPeripheral) {
			// The USB stack's `usb_peri_configured` / `usb_peri_detach`: the BSP owns the stack, so the configured
			// state is read here and the upstream cables follow it.
			const bool configured = deluge_midi_usb_peripheral_connected();
			MIDIDeviceManager::notePeripheralConnected(ip, configured);
			if (!configured) {
				continue;
			}
		}
		// assumes only single device in peripheral mode
		int32_t numDevicesNow = aPeripheral ? 1 : MAX_NUM_USB_MIDI_DEVICES;

		for (int32_t d = 0; d < numDevicesNow; d++) {
			ConnectedUSBMIDIDevice& device = connectedUSBMIDIDevices[ip][d];
			if (!device.cable[0]) {
				continue;
			}
			const uint32_t count = deluge_midi_read_ump(device.port, receivedPackets.data(), receivedPackets.size());
			for (uint32_t i = 0; i < count; i++) {
				const uint8_t group = (receivedPackets[i].words[0] >> 24) & 0x0F;
				// A cable this connection lacks is dropped, not moved to another cable.
				if (group > device.maxPortConnected || group >= std::size(device.cable)
				    || device.cable[group] == nullptr) {
					continue;
				}
				receivePacket(*device.cable[group], receivedPackets[i]);
			}
		}
	}
}

namespace {

/// Releases the notes @p cable holds on the channels in @p moved, while the zones still route them to the instrument
/// that took their note-on. The note-offs are this cable's own and go out through no MIDI thru.
void releaseHeldNotes(MIDICable& cable, uint16_t moved) {
	for (uint8_t channel = 0; channel < deluge::midi::HeldNotes::kChannels; channel++) {
		if ((moved >> channel & 1u) == 0) {
			continue;
		}
		cable.held.for_each(channel, [&](uint8_t note) {
			bool noThru = false;
			playbackHandler.noteMessageReceived(cable, false, channel, note, kDefaultLiftValue, &noThru);
		});
		cable.held.clear(channel);
	}
}

/// A registered parameter received on @p cable's input: the protocol state applies it, the app acts on its effects
/// (the song learns each bend range; an MPE configuration releases the notes on the channels it moves, recounts the
/// zones, marks the devices to save and refreshes the menus).
void registeredParameterReceived(MIDICable& cable, const deluge::midi::Rpn& rpn) {
	deluge::midi::ExpressionInput& input = cable.expressionInput();
	if (const uint16_t moved = input.preview(rpn).moved; moved != 0) {
		releaseHeldNotes(cable, moved);
	}
	const deluge::midi::Effects effects = input.apply(rpn);
	if (effects.bend_ranges.size() == 0 && !effects.configured) {
		return;
	}
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	for (const deluge::midi::BendRangeChange& change : effects.bend_ranges) {
		const int32_t channelOrZone =
		    change.zone ? MIDI_CHANNEL_MPE_LOWER_ZONE + mpeZoneIndexOf(*change.zone) : change.channel;
		modelStack->song->midiCableBendRangeUpdatedViaMessage(modelStack, cable, channelOrZone,
		                                                      whichBendRangeOf(change.kind), change.semitones);
	}
	if (effects.configured) {
		MIDIDeviceManager::recountSmallestMPEZones();
		MIDIDeviceManager::anyChangesToSave = true;
		deluge::gui::ui::mpeZonesPotentiallyUpdated();
	}
}

} // namespace

#define MISSING_MESSAGE_CHECK 0

#if MISSING_MESSAGE_CHECK
bool lastWasNoteOn = false;
#endif

void MidiEngine::midiMessageReceived(MIDICable& cable, const Message& message, uint32_t* timer) {

	bool shouldDoMidiThruNow = cable.midi_thru;

	const uint8_t channel = message.channel;
	const uint8_t data1 = message.data1;
	const uint8_t data2 = message.data2;

	if (message.is_system() && cable.receiveClock) {
		// The protocol decodes the timing message; what it does to playback is PlaybackHandler's policy
		if (const auto event = deluge::midi::decode_clock(message, timer != nullptr ? *timer : 0)) {
			switch (event->kind) {
			case deluge::midi::ClockEventKind::SongPosition:
				if (currentSong) {
					playbackHandler.positionPointerReceived(event->song_position);
				}
				break;
			case deluge::midi::ClockEventKind::Start:
				playbackHandler.startMessageReceived();
				break;
			case deluge::midi::ClockEventKind::Continue:
				playbackHandler.continueMessageReceived();
				break;
			case deluge::midi::ClockEventKind::Stop:
				playbackHandler.stopMessageReceived();
				break;
			case deluge::midi::ClockEventKind::Tick:
				playbackHandler.clockMessageReceived(event->stamp);
				break;
			}
		}
	}
	else {

		// All these messages, we should only interpret if there's definitely a song loaded
		if (currentSong) {
			cable.held.feed(message);
			// Learned bindings are matched through the mapping index: bring it up to date with what changed since.
			deluge::midi::refreshMappingIndex();

			switch (message.kind) {

			case Kind::NoteOn:
			case Kind::NoteOff: {
				// A note-on of velocity 0 is a note-off, at the default lift velocity
				const bool on = message.kind == Kind::NoteOn && data2 != 0;
				const uint8_t velocity = (message.kind == Kind::NoteOn && data2 == 0) ? kDefaultLiftValue : data2;
				playbackHandler.noteMessageReceived(cable, on, channel, data1, velocity, &shouldDoMidiThruNow);
#if MISSING_MESSAGE_CHECK
				if (lastWasNoteOn == on)
					FREEZE_WITH_ERROR("MISSED!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!");
				lastWasNoteOn = on;
#endif
				break;
			}

			case Kind::PolyAftertouch:
				playbackHandler.aftertouchReceived(cable, channel, data2, data1, &shouldDoMidiThruNow);
				break;

			case Kind::ControlChange: // CC or channel mode message
				// CC
				if (data1 < 120) {

					// Interpret RPN stuff, before we additionally try to process the CC within the song, in case it
					// means something different to the user.
					if (const auto rpn = cable.rpn.feed(message)) {
						registeredParameterReceived(cable, *rpn);
					}

					playbackHandler.midiCCReceived(cable, channel, data1, data2, &shouldDoMidiThruNow);
				}

				// Channel mode
				else {

					// All notes off
					if (data1 == 123) {
						if (data2 == 0) {
							playbackHandler.noteMessageReceived(cable, false, channel, -32768, kDefaultLiftValue,
							                                    nullptr);
						}
					}
				}
				break;

			case Kind::ProgramChange:
				playbackHandler.programChangeReceived(cable, channel, data1);
				break;

			case Kind::ChannelAftertouch:
				playbackHandler.aftertouchReceived(cable, channel, data1, -1, &shouldDoMidiThruNow);
				break;

			case Kind::PitchBend:
				playbackHandler.pitchBendReceived(cable, channel, data1, data2, &shouldDoMidiThruNow);
				break;

			default: // system messages, when this cable does not receive clock
				break;
			}
		}
	}

	// Do MIDI-thru if that's on and we didn't decide not to, above. This will let clock messages through along with all
	// other messages, rather than using our special clock-specific system
	if (shouldDoMidiThruNow) {
		// Only send out on USB if it didn't originate from USB
		bool shouldSendUSB = (&cable == &MIDIDeviceManager::dinMIDIPorts);
		// TODO: reconsider interaction with MPE?
		sendMidi(cable, message, kMIDIOutputFilterNoMPE, shouldSendUSB);
	}
}
