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
#include "io/midi/usb_endpoints.h"
#include "libdeluge/midi_io.h"
#include "libdeluge/system.h"
#include "mem_functions.h"
#include "midi/protocol/clock.h"
#include "midi/protocol/sysex_router.h"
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
#include <optional>
#include <span>
#include <utility>
#include <variant>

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

	bool sendDIN = wants_output(MIDIDeviceManager::dinMIDIPorts, message, mpeZoneOf(filter));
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

namespace {
/// Whether the Deluge sends @p device everything (broadcasts and sends addressed to it), not just its replies.
bool sendsEverything(const deluge::midi::Device& device) {
	return device.policy().sends == deluge::midi::Sends::Everything;
}

} // namespace

void MidiEngine::sendUsbMidi(Message message, int32_t filter) {
	// Every USB device the Deluge sends music to that wants it, on each of its routes that can carry it: the computer's
	// ports (not its SysEx port, which is for tools), then each hosted port, which a connected unit routes to its cable
	const std::optional<deluge::midi::Zone> zone = mpeZoneOf(filter);
	const auto send_to = [&](const deluge::midi::Device& device) {
		if (!sendsEverything(device) || !wants_output(device, message, zone)) {
			return;
		}
		for (const deluge::midi::Route& route : device.routes().entries()) {
			if (route.may_send) {
				writeMessage(route.port, message, route.group);
			}
		}
	};
	MIDIDeviceManager::forEachComputerPort(send_to);
	MIDIDeviceManager::forEachHostedDevice(send_to);
}

void MidiEngine::sendSerialMidi(Message message) {
	writeMessage(DELUGE_MIDI_DIN, message, 0);
}

namespace {
/// A SysEx sender and the port and cable it is sending on. DIN's is the first, always; the others are taken by the
/// first SysEx to a port and cable and given back when that port goes: enough for the upstream cables and a hosted
/// device on each slot.
struct PooledSender {
	deluge::midi::SysexSender sender;
	DelugeMidiPort port;
	uint8_t cable;
	bool claimed;
};
constexpr size_t kDinSender = 0;
constexpr size_t kSysexSenders = 1 + 3 + MAX_NUM_USB_MIDI_DEVICES;
/// At file scope, in SDRAM: each holds a whole message.
PLACE_SDRAM_BSS std::array<PooledSender, kSysexSenders> outgoingSysex;
/// A batch on its way across the boundary.
PLACE_SDRAM_BSS std::array<DelugeUmpPacket, deluge::midi::SysexSender::kMaxBatch> outgoingBatch;

/// The USB peripheral's port: the connection to a computer.
DelugeMidiPort usbPeripheralPort() {
	return deluge_midi_usb_peripheral_port();
}

/// The sender for @p port's @p cable: the one already sending there, else a free one; none when all are taken.
deluge::midi::SysexSender* senderFor(DelugeMidiPort port, uint8_t cable) {
	if (port == DELUGE_MIDI_DIN) {
		return &outgoingSysex[kDinSender].sender;
	}
	const auto pooled = std::span{outgoingSysex}.subspan(kDinSender + 1);
	const auto here = [port, cable](const PooledSender& p) { return p.claimed && p.port == port && p.cable == cable; };
	if (const auto it = std::ranges::find_if(pooled, here); it != pooled.end()) {
		return &it->sender;
	}
	const auto free = std::ranges::find_if(pooled, [](const PooledSender& p) { return !p.claimed; });
	if (free == pooled.end()) {
		return nullptr;
	}
	free->port = port;
	free->cable = cable;
	free->claimed = true;
	return &free->sender;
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

void MidiEngine::abandon_peripheral_sysex() {
	const DelugeMidiPort peripheral = usbPeripheralPort();
	const bool abandoned = std::ranges::any_of(outgoingSysex, [peripheral](const PooledSender& p) {
		return p.claimed && p.port == peripheral && p.sender.busy();
	});
	forget_port(peripheral);
	if (abandoned) {
		// A write while no computer is connected forgets the board's half-sent SysEx too, so the next one starts clean.
		(void)deluge_midi_write_ump(peripheral, nullptr, 0, outputStamp_);
	}
}

void MidiEngine::pumpOutgoingSysex() {
	// No computer connected (in host mode never): a SysEx begun to it since is abandoned too
	if (!deluge::midi::usb_endpoints().computer_connected()) {
		abandon_peripheral_sysex();
	}
	if (outgoingSysex[kDinSender].sender.busy()) {
		pump(outgoingSysex[kDinSender].sender, DELUGE_MIDI_DIN, outputStamp_);
	}
	// By port and cable, not by when each was taken: two cables' SysEx sharing a port interleave as they always have
	std::array<PooledSender*, kSysexSenders> busy{};
	size_t count = 0;
	for (PooledSender& pooled : std::span{outgoingSysex}.subspan(kDinSender + 1)) {
		if (pooled.claimed && pooled.sender.busy()) {
			busy[count++] = &pooled;
		}
	}
	std::ranges::sort(std::span{busy.data(), count}, [](const PooledSender* a, const PooledSender* b) {
		return std::pair{a->port, a->cable} < std::pair{b->port, b->cable};
	});
	for (PooledSender* pooled : std::span{busy.data(), count}) {
		pump(pooled->sender, pooled->port, outputStamp_);
	}
}

void MidiEngine::forget_port(DelugeMidiPort port) {
	for (PooledSender& pooled : std::span{outgoingSysex}.subspan(kDinSender + 1)) {
		if (pooled.claimed && pooled.port == port) {
			pooled.sender.abandon();
			pooled.claimed = false;
		}
	}
}

void MidiEngine::send(deluge::midi::Device& device, Message message) {
	if (!sendsEverything(device)) {
		return; // a port the Deluge sends nothing, or only its replies, to
	}
	for (const deluge::midi::Route& route : device.routes().entries()) {
		if (route.may_send) {
			writeMessage(route.port, message, route.group);
		}
	}
}

void MidiEngine::connection_gone(const deluge::midi::GroupProtocol& group) {
	smSysex::connectionGone(group);
}

void MidiEngine::send_sysex(deluge::midi::Device& device, const uint8_t* data, int32_t len) {
	send_sysex(deluge::midi::group_of(device), data, len);
}

void MidiEngine::send_sysex(deluge::midi::GroupRef from, const uint8_t* data, int32_t len) {
	// Back on the connection the request came on (one of two identical units), else on the device's first route. A
	// reply route that may not send (a connection gone, or one the Deluge sends nothing to) drops the reply.
	// A device the Deluge sends nothing to gets no replies; what is addressed to it unasked (its own configuration, as
	// a LUMI's) still goes.
	const auto routes = from.device().routes().entries();
	const std::optional<deluge::midi::Route> reply = from.reply_route();
	const bool unanswered = reply && from.device().policy().sends == deluge::midi::Sends::Nothing;
	if (unanswered || (reply ? !reply->may_send : routes.empty())) {
		return;
	}
	const deluge::midi::Route route = reply.value_or(routes.front());
	const int32_t shortest = route.port == DELUGE_MIDI_DIN ? 3 : 6;
	if (len < shortest || data[0] != 0xf0 || data[len - 1] != 0xf7) {
		return;
	}
	// Under the ID the group's requests use: a tool still on the deprecated developer ID is answered in kind
	const auto [head, tail] = from.group().reply_header(std::span<const uint8_t>{data, static_cast<size_t>(len)});
	(void)sendSysex(route.port, route.group, head, tail);
}

size_t MidiEngine::send_buffer_space(const deluge::midi::Device& device) const {
	const auto routes = device.routes().entries();
	return routes.empty() ? 0 : deluge_midi_write_room(routes.front().port);
}

void MidiEngine::send_rpn(deluge::midi::Device& device, uint8_t channel, uint16_t number, uint8_t value) {
	for (const Message& message : deluge::midi::rpn_messages(channel, number, value)) {
		send(device, message);
	}
}

void MidiEngine::announce_output_zones(deluge::midi::Device& device) {
	device.group().announce_output_zones([this, &device](const Message& message) { send(device, message); });
}

namespace {
/// Packets read per port per routine: four full USB transfers, above the one transfer per routine the app once read.
constexpr uint32_t kPacketsPerRead = 64;
/// One read's packets, at file scope so the MIDI routine's stack stays as it was.
PLACE_SDRAM_BSS std::array<DelugeMidiUmp, kPacketsPerRead> receivedPackets;
} // namespace

namespace {
/// Where a reply to what @p connection's @p cable sent goes: that cable, if the Deluge may send on it; else the
/// connection's first cable (a unit with fewer cables towards it than from it); else nowhere (a route that may not
/// send).
deluge::midi::Route replyRouteOf(const ConnectedUSBMIDIDevice& connection, uint8_t cable) {
	const auto port = static_cast<uint8_t>(connection.port);
	const auto may_send_on = [&](uint8_t c) {
		const deluge::midi::Device* device = connection.cable[c];
		if (device == nullptr) {
			return false;
		}
		const auto routes = device->routes().entries();
		return std::ranges::any_of(
		    routes, [&](const deluge::midi::Route& r) { return r.port == port && r.group == c && r.may_send; });
	};
	if (may_send_on(cable)) {
		return {.port = port, .group = cable, .may_send = true};
	}
	if (may_send_on(0)) {
		return {.port = port, .group = 0, .may_send = true};
	}
	return {.port = port, .group = cable, .may_send = false};
}
} // namespace

void MidiEngine::receivePacket(deluge::midi::GroupRef from, const DelugeMidiUmp& packet) {
	const deluge::midi::Ump ump{.words = {packet.words[0], packet.words[1], packet.words[2], packet.words[3]}};
	if (ump.type() != deluge::midi::UmpType::Data64 && from.device().policy().hears == deluge::midi::Hears::SysexOnly) {
		return; // a port for tools: its SysEx alone is taken
	}
	if (ump.type() == deluge::midi::UmpType::Data64) {
		if (const auto sysex = from.group().receive_sysex(ump)) {
			midiSysexReceived(from, *sysex);
		}
		return;
	}
	if (const auto message = deluge::midi::from_ump(ump)) {
		uint32_t stamp = packet.stamp;
		midiMessageReceived(from, *message, &stamp);
	}
}

void MidiEngine::checkIncomingDinMidi() {
	const uint32_t count = deluge_midi_read_ump(DELUGE_MIDI_DIN, receivedPackets.data(), receivedPackets.size());
	for (uint32_t i = 0; i < count; i++) {
		receivePacket(deluge::midi::group_of(MIDIDeviceManager::dinMIDIPorts), receivedPackets[i]);
	}
}

uint8_t usbCurrentlyInitialized = false;

void MidiEngine::midiSysexReceived(deluge::midi::GroupRef from, const deluge::midi::ReceivedSysex& received) {
	using namespace deluge::midi;
	const SysexRequest& request = received.request;
	if (std::holds_alternative<IdentityRequest>(request)) {
		const auto& version = deluge::serialization::kReleaseVersion;
		const auto reply = identity_reply(version.major, version.minor, version.patch);
		midiEngine.send_sysex(from, reply.data(), static_cast<int32_t>(reply.size()));
		return;
	}
	const auto& command = std::get<DelugeCommand>(request);
	// The handlers take the group's own reassembly buffer, writable, from the command byte through the F7: the
	// command's payload is a read-only view of the same bytes, so its offset into the message picks them out
	const auto payloadOffset = static_cast<size_t>(command.payload.data() - received.message.data());
	uint8_t* const payloadStart = received.message.subspan(payloadOffset).data();
	const auto payloadLength = static_cast<int32_t>(command.payload.size());
	switch (command.command) {
	case SysEx::SysexCommands::Ping: { // PING test message, reply
		const auto reply = ping_reply(command);
		midiEngine.send_sysex(from, reply.data(), static_cast<int32_t>(reply.size()));
	} break;

	case SysEx::SysexCommands::Popup:
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_HELLO_SYSEX);
		break;

	case SysEx::SysexCommands::HID:
		HIDSysex::sysexReceived(from, payloadStart, payloadLength);
		break;

	case SysEx::SysexCommands::Debug:
		// debug namespace: for sysex calls useful for debugging purposes
		// and/or might require a debug build to function.
		Debug::sysexReceived(from, payloadStart, payloadLength);
		break;

	case SysEx::SysexCommands::Json:
		smSysex::sysexReceived(from, payloadStart, payloadLength);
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
	// The computer and the hosted devices connect and disconnect as the board reports them, before their reads
	deluge::midi::usb_endpoints().poll();

	for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {
		// The computer's connection, then each hosted slot's: one with no cables reads nothing
		for (int32_t d = -1; d < MAX_NUM_USB_MIDI_DEVICES; d++) {
			ConnectedUSBMIDIDevice& device = d < 0 ? peripheralConnections[ip] : connectedUSBMIDIDevices[ip][d];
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
				// The cable's device and its group: a hosted connection's own, else the device's
				if (deluge::midi::GroupProtocol* own = device.group[group]) {
					receivePacket(deluge::midi::GroupRef{*device.cable[group], *own, replyRouteOf(device, group)},
					              receivedPackets[i]);
				}
				else {
					receivePacket(deluge::midi::group_of(*device.cable[group]), receivedPackets[i]);
				}
			}
		}
	}
}

namespace {

/// A control change received on @p cable's input, for its registered parameters: the protocol applies one it completes,
/// first releasing the notes held on the channels an MPE configuration moves (this cable's own note-offs, through no
/// MIDI thru); the app acts on its effects (the song learns each bend range; an MPE configuration recounts the zones,
/// marks the devices to save and refreshes the menus).
void registeredParameterReceived(deluge::midi::GroupRef from, const Message& message) {
	const auto release = [&from](uint8_t channel, uint8_t note) {
		bool noThru = false;
		playbackHandler.noteMessageReceived(from, false, channel, note, kDefaultLiftValue, &noThru);
	};
	const std::optional<deluge::midi::Effects> received = from.group().control_change(message, release);
	if (!received) {
		return;
	}
	const deluge::midi::Effects& effects = *received;
	if (effects.bend_ranges.size() == 0 && !effects.configured) {
		return;
	}
	// A hosted connection's input state is its own; the port's saved state (zones and bend ranges, which a track
	// learned from the port reads) follows what it received, the last connection's winning
	if (&from.group() != &from.device().group()) {
		from.device().group().expression(deluge::midi::Direction::In) =
		    from.group().expression(deluge::midi::Direction::In);
	}
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	for (const deluge::midi::BendRangeChange& change : effects.bend_ranges) {
		const int32_t channelOrZone =
		    change.zone ? MIDI_CHANNEL_MPE_LOWER_ZONE + mpeZoneIndexOf(*change.zone) : change.channel;
		modelStack->song->midiCableBendRangeUpdatedViaMessage(modelStack, from, channelOrZone,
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

void MidiEngine::midiMessageReceived(deluge::midi::GroupRef from, const Message& message, uint32_t* timer) {

	bool shouldDoMidiThruNow = from.device().settings().thru;

	const uint8_t channel = message.channel;
	const uint8_t data1 = message.data1;
	const uint8_t data2 = message.data2;

	if (message.is_system() && from.device().settings().receive_clock) {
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
			from.group().note(message);
			// Learned bindings are matched through the mapping index: bring it up to date with what changed since.
			deluge::midi::refreshMappingIndex();

			switch (message.kind) {

			case Kind::NoteOn:
			case Kind::NoteOff: {
				// A note-on of velocity 0 is a note-off, at the default lift velocity
				const bool on = message.kind == Kind::NoteOn && data2 != 0;
				const uint8_t velocity = (message.kind == Kind::NoteOn && data2 == 0) ? kDefaultLiftValue : data2;
				playbackHandler.noteMessageReceived(from, on, channel, data1, velocity, &shouldDoMidiThruNow);
#if MISSING_MESSAGE_CHECK
				if (lastWasNoteOn == on)
					FREEZE_WITH_ERROR("MISSED!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!");
				lastWasNoteOn = on;
#endif
				break;
			}

			case Kind::PolyAftertouch:
				playbackHandler.aftertouchReceived(from, channel, data2, data1, &shouldDoMidiThruNow);
				break;

			case Kind::ControlChange: // CC or channel mode message
				// CC
				if (data1 < 120) {

					// Interpret RPN stuff, before we additionally try to process the CC within the song, in case it
					// means something different to the user.
					registeredParameterReceived(from, message);

					playbackHandler.midiCCReceived(from, channel, data1, data2, &shouldDoMidiThruNow);
				}

				// Channel mode
				else {

					// All notes off
					if (data1 == 123) {
						if (data2 == 0) {
							playbackHandler.noteMessageReceived(from, false, channel, -32768, kDefaultLiftValue,
							                                    nullptr);
						}
					}
				}
				break;

			case Kind::ProgramChange:
				playbackHandler.programChangeReceived(from, channel, data1);
				break;

			case Kind::ChannelAftertouch:
				playbackHandler.aftertouchReceived(from, channel, data1, -1, &shouldDoMidiThruNow);
				break;

			case Kind::PitchBend:
				playbackHandler.pitchBendReceived(from, channel, data1, data2, &shouldDoMidiThruNow);
				break;

			default: // system messages, when this device does not receive clock
				break;
			}
		}
	}

	// Do MIDI-thru if that's on and we didn't decide not to, above. This will let clock messages through along with all
	// other messages, rather than using our special clock-specific system
	if (shouldDoMidiThruNow) {
		// Only send out on USB if it didn't originate from USB
		bool shouldSendUSB = (&from.device() == &MIDIDeviceManager::dinMIDIPorts);
		// TODO: reconsider interaction with MPE?
		sendMidi(from.device(), message, kMIDIOutputFilterNoMPE, shouldSendUSB);
	}
}
