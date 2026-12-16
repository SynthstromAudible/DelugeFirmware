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

/// @file
/// @brief MIDI input reaches the app as the MIDI 1.0 and USB-MIDI 1.0 specs say, on DIN and on USB: each leg feeds
/// input, runs the MIDI routine once (DIN legs: until the input is read), and compares what MIDI thru or a SysEx reply
/// sent (MI-). Legs are named after the MIDI library architecture's bug list.
///
/// Gate midi-input:
///     MIDI input on DIN and USB must reach the app as the MIDI 1.0 and USB-MIDI 1.0 specs say: USB input flows while
///     the card is busy and every waiting transfer is read in one routine; a message on a cable the connection lacks
///     is dropped, not moved to cable 0; an overflowing SysEx is dropped on both transports and the next one answered;
///     one corrupt USB packet costs only itself; undefined statuses and malformed packets are dropped; a SysEx ends
///     DIN running status; a USB tune request arrives; a short message carries no stale data bytes; SysEx interleaved
///     on two cables, or with a clock byte inside, still arrives whole; a USB detach abandons the SysEx being rebuilt.
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_settings_app.h"
#include "io/midi/sysex.h"
#include "libdeluge/midi_io.h"
#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/mpe_zones.h"
#include "midi/protocol/sysex_router.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "scenarios/support/usb_midi_capture.h"
#include "serialization/release_version.h"
#include "storage/smsysex.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include "util/misc.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// See staging_release_scenario.cpp: the app's printf alias has no provider in this harness.
#ifdef printf
#undef printf
#endif

extern "C" void host_script_push_midi(const uint8_t* bytes, uint32_t len);
extern "C" uint32_t deluge_host_midi_out_take(uint8_t* dst, uint32_t cap);
extern "C" void deluge_host_out_flush();
extern "C" bool deluge_host_storage_hold_fs(bool hold);

DELUGE_SCENARIO_DECLARE(midi_input);

namespace {

using deluge::scenarios::usb_midi::endpoint;
using deluge::scenarios::usb_midi::endpoint_in;
using deluge::scenarios::usb_midi::take_endpoint;

using Bytes = std::vector<uint8_t>;
using Packet = std::array<uint8_t, 4>;

/// Ticks after attaching USB-MIDI before the first leg, so the scheduled MIDI routine has seen the connection and
/// attached its cables. Part of the stimulus, not a condition to wait for.
constexpr int32_t kAttachTicks = 10;
/// MIDI routines a DIN leg runs: each reads at most 12 bytes, so this reads the longest leg's 1,108 bytes.
constexpr int32_t kDinRoutines = 120;

/// MIDI routines the USB overflow leg runs: enough for its 373 packets at the legacy 16 per routine.
constexpr int32_t kUsbRoutines = 40;

enum class Stage : uint8_t { Attach, Settle, Legs, Done };

Stage g_stage = Stage::Attach;
bool g_step_done = false;
bool g_summary_printed = false;
deluge::scenarios::ScenarioReport g_report{"MI"};
int32_t g_ticks = 0;
size_t g_leg = 0;

std::string hex(const Bytes& bytes) {
	std::string out;
	for (const uint8_t b : bytes) {
		char text[4];
		std::snprintf(text, sizeof text, out.empty() ? "%02x" : " %02x", b);
		out += text;
	}
	return out.empty() ? "-" : out;
}

/// Every DIN byte sent since the last take, MIDI not yet due included.
Bytes take_din() {
	deluge_host_out_flush();
	Bytes out;
	std::array<uint8_t, 256> chunk{};
	while (const uint32_t n = deluge_host_midi_out_take(chunk.data(), chunk.size())) {
		out.insert(out.end(), chunk.begin(), chunk.begin() + n);
	}
	return out;
}

/// Every packet sent on the attached USB-MIDI connection since the last take, all cables.
std::vector<Packet> take_usb() {
	deluge_host_out_flush();
	std::vector<Packet> out;
	std::array<uint8_t, 256> chunk{};
	while (const uint32_t n = deluge_host_usb_midi_out_take(chunk.data(), chunk.size())) {
		for (uint32_t i = 0; i + 4 <= n; i += 4) {
			out.push_back({chunk[i], chunk[i + 1], chunk[i + 2], chunk[i + 3]});
		}
	}
	return out;
}

/// The packets among @p packets on @p cable.
std::vector<Packet> on_cable(const std::vector<Packet>& packets, uint8_t cable) {
	std::vector<Packet> out;
	for (const Packet& p : packets) {
		if ((p[0] >> 4) == cable) {
			out.push_back(p);
		}
	}
	return out;
}

/// The packets on cable 0 among those sent on the attached USB-MIDI connection since the last take.
std::vector<Packet> take_usb_cable0() {
	return on_cable(take_usb(), 0);
}

Bytes flatten(const std::vector<Packet>& packets) {
	Bytes out;
	for (const Packet& p : packets) {
		out.insert(out.end(), p.begin(), p.end());
	}
	return out;
}

/// The SysEx bytes a run of USB-MIDI 1.0 packets carries (code indexes 0x4 to 0x7), in order.
Bytes sysex_bytes(const std::vector<Packet>& packets) {
	Bytes out;
	for (const Packet& p : packets) {
		const uint8_t cin = p[0] & 0x0F;
		const size_t n = cin == 0x4 ? 3 : (cin >= 0x5 && cin <= 0x7) ? cin - 0x4 : 0;
		out.insert(out.end(), p.begin() + 1, p.begin() + 1 + n);
	}
	return out;
}

/// The identity reply, as MidiEngine::midiSysexReceived builds it.
Bytes identity_reply() {
	using namespace SysEx;
	const auto& v = deluge::serialization::kReleaseVersion;
	return {SYSEX_START,
	        SYSEX_UNIVERSAL_NONRT,
	        0x7F,
	        SYSEX_UNIVERSAL_IDENTITY,
	        0x02,
	        DELUGE_SYSEX_ID_BYTE0,
	        DELUGE_SYSEX_ID_BYTE1,
	        DELUGE_SYSEX_ID_BYTE2,
	        DELUGE_SYSEX_ID_BYTE3,
	        0,
	        0,
	        0,
	        v.major,
	        v.minor,
	        v.patch,
	        0,
	        SYSEX_END};
}

const Bytes kIdentityRequest{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};

/// Clears MIDI thru everywhere, then turns it on for @p source alone (none when null).
void thru_only(deluge::midi::Device* source) {
	deluge::midi::Device* cables[] = {&MIDIDeviceManager::dinMIDIPorts, &MIDIDeviceManager::upstreamUSBMIDICable1,
	                                  &MIDIDeviceManager::upstreamUSBMIDICable2,
	                                  &MIDIDeviceManager::upstreamUSBMIDICable3};
	for (deluge::midi::Device* c : cables) {
		c->settings().thru = c == source;
	}
}

/// Starts a leg from silence, with nothing queued in or out.
void fresh(deluge::midi::Device* thru_source) {
	deluge_host_usb_midi_attach(true);
	(void)take_din();
	(void)take_usb();
	thru_only(thru_source);
}

/// Queues @p packets as one USB transfer.
void usb_in(const std::vector<Packet>& packets) {
	deluge_host_usb_midi_in(packets.front().data(), static_cast<uint32_t>(packets.size()));
}

/// Feeds @p bytes to DIN input and runs the MIDI routine until they are read.
void din_in(const Bytes& bytes) {
	host_script_push_midi(bytes.data(), static_cast<uint32_t>(bytes.size()));
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
}

void check(const char* leg, const Bytes& got, const Bytes& want) {
	printf("MI-%s got=%s want=%s\n", leg, hex(got).c_str(), hex(want).c_str());
	if (got != want) {
		g_report.fail("%s: got %s, want %s", leg, hex(got).c_str(), hex(want).c_str());
	}
}

std::vector<Packet> sysex_packets(const Bytes& sysex, uint8_t cable) {
	std::vector<Packet> out;
	const auto header = [cable](uint8_t cin) { return static_cast<uint8_t>((cable << 4) | cin); };
	size_t i = 0;
	while (sysex.size() - i > 3) {
		out.push_back({header(0x4), sysex[i], sysex[i + 1], sysex[i + 2]});
		i += 3;
	}
	const size_t rest = sysex.size() - i;
	Packet last{header(static_cast<uint8_t>(0x4 + rest)), 0, 0, 0};
	for (size_t k = 0; k < rest; k++) {
		last[1 + k] = sysex[i + k];
	}
	out.push_back(last);
	return out;
}

/// An identity request padded past the reassembler's 1,024 bytes: delivered cut short, it would be answered.
Bytes overflowing_sysex() {
	Bytes sysex{0xF0, 0x7E, 0x7F, 0x06, 0x01};
	sysex.insert(sysex.end(), 1100, 0x00);
	sysex.push_back(0xF7);
	return sysex;
}

void leg_usb_note() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x09, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("USB-NOTE", take_din(), {0x90, 0x3C, 0x40});
}

// Bug 1: USB input stopped while the card was busy.
// A note the computer sends as it connects is read in the routine that connects it.
void leg_computer_first() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_usb_midi_attach(true);
	usb_in({{0x09, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("COMPUTER-FIRST", take_din(), {0x90, 0x3C, 0x40});
}

// Input the old connection left unread is dropped at a replug, not read as the new one's.
void leg_computer_replug_input() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x09, 0x90, 0x3C, 0x40}});
	deluge_host_usb_midi_attach(false);
	deluge_host_usb_midi_attach(true);
	usb_in({{0x09, 0x90, 0x3D, 0x40}});
	playbackHandler.midiRoutine();
	check("COMPUTER-REPLUG-INPUT", take_din(), {0x90, 0x3D, 0x40});
}

void leg_sd_busy() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	const bool held = deluge_host_storage_hold_fs(true);
	usb_in({{0x09, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	const Bytes got = take_din();
	if (held) {
		(void)deluge_host_storage_hold_fs(false);
	}
	else {
		g_report.fail("SD-BUSY: could not hold the card");
	}
	check("SD-BUSY", got, {0x90, 0x3C, 0x40});
}

// Bug 2: one transfer per routine.
void leg_transfers() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x09, 0x90, 0x3C, 0x40}});
	usb_in({{0x09, 0x90, 0x3D, 0x40}});
	usb_in({{0x09, 0x90, 0x3E, 0x40}});
	playbackHandler.midiRoutine();
	check("TRANSFERS", take_din(), {0x90, 0x3C, 0x40, 0x90, 0x3D, 0x40, 0x90, 0x3E, 0x40});
}

// Bug 3: a cable the connection lacks was moved to cable 0.
void leg_cable() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x39, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("CABLE", take_din(), {});
}

// Bug 4 (no visible change: one rule for both transports).
void leg_overflow_usb() {
	fresh(nullptr);
	usb_in(sysex_packets(overflowing_sysex(), 0));
	usb_in(sysex_packets(kIdentityRequest, 0));
	for (int32_t i = 0; i < kUsbRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	check("OVERFLOW-USB", sysex_bytes(take_usb_cable0()), identity_reply());
}

void leg_overflow_din() {
	fresh(nullptr);
	Bytes input = overflowing_sysex();
	input.insert(input.end(), kIdentityRequest.begin(), kIdentityRequest.end());
	din_in(input);
	check("OVERFLOW-DIN", take_din(), identity_reply());
}

// Bug 5: one corrupt packet discarded the rest of its transfer.
void leg_usb_corrupt() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x09, 0x90, 0xFF, 0x40}, {0x09, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("USB-CORRUPT", take_din(), {0x90, 0x3C, 0x40});
}

// Bug 7: a code index 0x2/0x3 packet was decoded whatever its status.
void leg_cin_mismatch() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x03, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("CIN-MISMATCH", take_din(), {});
}

// Bug 9: DIN running status survived a SysEx.
void leg_sysex_running_status() {
	fresh(&MIDIDeviceManager::dinMIDIPorts);
	din_in({0x90, 0x3C, 0x40, 0xF0, 0x01, 0x02, 0x03, 0xF7, 0x3D, 0x40});
	check("SYSEX-RS", take_din(), {0x90, 0x3C, 0x40});
}

// Bug 10: a USB tune request was lost.
void leg_tune() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x05, 0xF6, 0x00, 0x00}});
	playbackHandler.midiRoutine();
	check("TUNE", take_din(), {0xF6});
}

// Bug 11: a short DIN message carried the last message's data bytes, which thru sent on.
void leg_stale() {
	fresh(&MIDIDeviceManager::dinMIDIPorts);
	din_in({0x90, 0x3C, 0x40, 0xC0, 0x05});
	(void)take_din();
	check("STALE", flatten(take_usb_cable0()), {0x09, 0x90, 0x3C, 0x40, 0x0C, 0xC0, 0x05, 0x00});
}

// Bug 12: malformed input was accepted or misdecoded; here padding with the high bit set abandoned the transfer.
void leg_malformed() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable1);
	usb_in({{0x0C, 0xC1, 0x05, 0xFF}, {0x09, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	check("MALFORMED", take_din(), {0xC1, 0x05, 0x90, 0x3C, 0x40});
}

// Each cable rebuilds its own SysEx: identity requests interleaved packet by packet on cables 0 and 1 are each
// answered, on the cable they came on. Padded past one UMP packet (six bytes), so each arrives as a Start and an End.
void leg_interleave() {
	fresh(nullptr);
	const Bytes padded{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7};
	const std::vector<Packet> request = sysex_packets(padded, 0);
	const std::vector<Packet> other = sysex_packets(padded, 1);
	std::vector<Packet> mixed;
	for (size_t i = 0; i < std::max(request.size(), other.size()); i++) {
		if (i < request.size()) {
			mixed.push_back(request[i]);
		}
		if (i < other.size()) {
			mixed.push_back(other[i]);
		}
	}
	usb_in(mixed);
	playbackHandler.midiRoutine();
	const std::vector<Packet> sent = take_usb();
	Bytes got = sysex_bytes(on_cable(sent, 0));
	const Bytes cable1 = sysex_bytes(on_cable(sent, 1));
	got.insert(got.end(), cable1.begin(), cable1.end());
	Bytes want = identity_reply();
	want.insert(want.end(), want.begin(), want.end());
	check("INTERLEAVE", got, want);
}

// A clock byte inside a DIN SysEx is a message of its own, delivered at once: DIN thru sends it on to USB and to DIN
// ahead of the reply. The SysEx around it still arrives whole and is answered.
void leg_din_realtime() {
	fresh(&MIDIDeviceManager::dinMIDIPorts);
	din_in({0xF0, 0x7E, 0xF8, 0x7F, 0x06, 0x01, 0xF7});
	Bytes got = flatten(take_usb_cable0());
	const Bytes reply = take_din();
	got.insert(got.end(), reply.begin(), reply.end());
	Bytes want{0x0F, 0xF8, 0x00, 0x00, 0xF8};
	const Bytes identity = identity_reply();
	want.insert(want.end(), identity.begin(), identity.end());
	check("DIN-REALTIME", got, want);
}

/// A SysEx7 packet (UMP type 0x3) on group 0 carrying @p bytes (at most six).
DelugeMidiUmp sysex7(uint8_t status, const Bytes& bytes) {
	std::array<uint8_t, 6> b{};
	std::copy(bytes.begin(), bytes.end(), b.begin());
	const auto word = [](uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) {
		return (uint32_t{b0} << 24) | (uint32_t{b1} << 16) | (uint32_t{b2} << 8) | b3;
	};
	return {.words = {word(0x30, static_cast<uint8_t>((status << 4) | bytes.size()), b[0], b[1]),
	                  word(b[2], b[3], b[4], b[5]), 0, 0},
	        .stamp = 0};
}

// DIN's and the computer's live groups start from their ports' configurations, before any message: the MPE port's
// zones are the lower zone to channel 7 and the upper from 8; DIN's are off.
void leg_conn_boot_zones() {
	using deluge::midi::Direction;
	const deluge::midi::MpeZones& mpe =
	    MIDIDeviceManager::computerGroup(0, deluge::midi::UpstreamPort::Mpe).zones(Direction::In);
	const deluge::midi::MpeZones& din = MIDIDeviceManager::dinGroup().zones(Direction::In);
	check("CONN-BOOT-ZONES",
	      {mpe.lower_last_member(), mpe.upper_last_member(), din.lower_last_member(), din.upper_last_member()},
	      {7, 8, 0, 15});
}

// An MPE configuration received on DIN sets DIN's live group and its port's configuration (what is saved).
void leg_conn_din_mcm() {
	using deluge::midi::Direction;
	fresh(nullptr);
	// RPN 6 (MPE configuration) on channel 1, the lower zone's master: 5 member channels
	din_in({0xB0, 0x65, 0x00, 0xB0, 0x64, 0x06, 0xB0, 0x06, 0x05});
	deluge::midi::Device& din = MIDIDeviceManager::dinMIDIPorts;
	deluge::midi::GroupProtocol& live = MIDIDeviceManager::dinGroup();
	check("CONN-DIN-MCM",
	      {live.zones(Direction::In).lower_last_member(),
	       din.expression_config().zones(Direction::In).lower_last_member()},
	      {5, 5});
	(void)din.expression_config().set_zones(Direction::In, 0, 15); // as it was, for the legs after
	(void)live.set_zones(Direction::In, 0, 15);
	(void)take_din();
}

// The computer going and coming back: its MIDI port's live group forgets the notes held and the SysEx begun when it
// went, and keeps its RPN selection and its SysEx reply ID.
void leg_conn_replug() {
	using deluge::midi::Direction;
	fresh(nullptr);
	deluge::midi::GroupProtocol& live = MIDIDeviceManager::computerGroup(0, deluge::midi::UpstreamPort::Midi);
	const uint8_t bend_was = live.expression(Direction::In).channel_bend_range(0);
	live.set_reply_id(deluge::midi::SysexId::Developer);
	// A note held, RPN 0 (pitch bend sensitivity) selected on channel 1, then an identity request begun
	usb_in({{0x09, 0x90, 0x3C, 0x40}, {0x0B, 0xB0, 0x65, 0x00}, {0x0B, 0xB0, 0x64, 0x00}, {0x04, 0xF0, 0x7E, 0x7F}});
	playbackHandler.midiRoutine();
	const uint8_t held_before = live.held(0, 0x3C) ? 1 : 0;
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	const uint8_t held_after = live.held(0, 0x3C) ? 1 : 0;
	// The identity request's tail (a reply would follow if it were glued on), then a data entry for the RPN selected
	usb_in({{0x07, 0x06, 0x01, 0xF7}, {0x0B, 0xB0, 0x06, 0x0C}});
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	const auto replies = static_cast<uint8_t>(take_usb().size());
	const uint8_t bend = live.expression(Direction::In).channel_bend_range(0);
	const auto reply_id = static_cast<uint8_t>(live.reply_id() == deluge::midi::SysexId::Developer);
	check("CONN-REPLUG", {held_before, held_after, replies, bend, reply_id}, {1, 0, 0, 12, 1});
	live.set_reply_id(deluge::midi::SysexId::Deluge);
	live.expression(Direction::In).set_channel_bend_range(0, bend_was);
	(void)take_din();
}

// A USB detach abandons the SysEx each cable was rebuilding: the end of a message begun before a replug is not glued
// onto it. Fed to the engine as packets, as a decoder that missed the replug would deliver them.
void leg_detach() {
	fresh(nullptr);
	constexpr uint8_t kStart = 0x1;
	constexpr uint8_t kEnd = 0x3;
	midiEngine.receivePacket(deluge::test::group_of(MIDIDeviceManager::upstreamUSBMIDICable1),
	                         sysex7(kStart, {0x7E, 0x7F, 0x06, 0x01, 0, 0}));
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	midiEngine.receivePacket(deluge::test::group_of(MIDIDeviceManager::upstreamUSBMIDICable1), sysex7(kEnd, {0}));
	check("DETACH", flatten(take_usb()), {});
}

// Start, clock and stop move playback only from a cable set to receive clock: with DIN's `receiveClock` off the
// messages change nothing; with it on, start follows the external clock and stop ends it.
void leg_clock_receive() {
	fresh(nullptr);
	deluge::midi::Device& din = MIDIDeviceManager::dinMIDIPorts;
	const bool saved = din.settings().receive_clock;
	const Bytes start_and_ticks{0xFA, 0xF8, 0xF8};
	din.settings().receive_clock = false;
	din_in(start_and_ticks);
	const bool ignored = playbackHandler.isExternalClockActive();
	din.settings().receive_clock = true;
	din_in(start_and_ticks);
	const bool following = playbackHandler.isExternalClockActive();
	din_in({0xFC});
	const bool stopped = playbackHandler.isExternalClockActive();
	din.settings().receive_clock = saved;
	if (playbackHandler.playbackState != 0) {
		playbackHandler.endPlayback();
	}
	check("CLOCK-RECEIVE",
	      {static_cast<uint8_t>(ignored), static_cast<uint8_t>(following), static_cast<uint8_t>(stopped)}, {0, 1, 0});
}

/// @p value's four bytes, least significant first.
Bytes le32(int32_t value) {
	const auto bits = static_cast<uint32_t>(value);
	return {static_cast<uint8_t>(bits), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits >> 16),
	        static_cast<uint8_t>(bits >> 24)};
}

// A song position moves playback only from a cable set to receive clock; stopped, it is kept for the next continue.
// `F2 10 01` is MIDI beat 0x10 | 0x01 << 7 = 144, its LSB first: six ticks a beat, scaled by the song's magnitude.
void leg_clock_song_position() {
	fresh(nullptr);
	deluge::midi::Device& din = MIDIDeviceManager::dinMIDIPorts;
	const bool saved = din.settings().receive_clock;
	constexpr int32_t kUnset = -1;
	const Bytes song_position{0xF2, 0x10, 0x01};
	din.settings().receive_clock = false;
	playbackHandler.posToNextContinuePlaybackFrom = kUnset;
	din_in(song_position);
	const int32_t ignored = playbackHandler.posToNextContinuePlaybackFrom;
	din.settings().receive_clock = true;
	din_in(song_position);
	const int32_t kept = playbackHandler.posToNextContinuePlaybackFrom;
	din.settings().receive_clock = saved;
	const int32_t magnitude = currentSong->project.transport.inside_world_tick_magnitude;
	const uint32_t ticks = 144 * 6;
	const auto want = static_cast<int32_t>(magnitude >= 0 ? ticks << magnitude : ticks >> -magnitude);
	Bytes got = le32(ignored);
	std::ranges::copy(le32(kept), std::back_inserter(got));
	Bytes expected = le32(kUnset);
	std::ranges::copy(le32(want), std::back_inserter(expected));
	check("CLOCK-SONG-POSITION", got, expected);
}

/// Feeds @p sysex to USB cable 0 and runs the MIDI routine to read it.
void usb_sysex_in(const Bytes& sysex) {
	usb_in(sysex_packets(sysex, 0));
	playbackHandler.midiRoutine();
}

const Bytes kDisplayFrame{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x02, 0x40, 0x00, 0xF7};

/// Every cable back to replying under the Deluge ID: a Deluge ping on USB cable 0 and on DIN, answers dropped.
void reply_under_deluge_id() {
	usb_sysex_in({0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0xF7});
	din_in({0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0xF7});
	(void)take_din();
	(void)take_usb();
}

// A reply goes out under the ID its own cable's requests use, also one sent later (as the HID display stream's
// frames are), whatever another cable asked in since; a 7D request on DIN is answered in 7D; an identity reply is
// never rewritten.
void leg_sysex_id() {
	fresh(nullptr);
	usb_sysex_in({0xF0, 0x7D, 0x00, 0x2A, 0xF7});
	din_in({0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0x2B, 0xF7});
	(void)take_din();
	(void)take_usb();
	midiEngine.send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, kDisplayFrame.data(),
	                      static_cast<int32_t>(kDisplayFrame.size()));
	check("SYSEX-ID-LATER-7D", sysex_bytes(take_usb_cable0()), {0xF0, 0x7D, 0x02, 0x40, 0x00, 0xF7});

	usb_sysex_in({0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0x2A, 0xF7});
	din_in({0xF0, 0x7D, 0x00, 0x2B, 0xF7});
	(void)take_din();
	(void)take_usb();
	midiEngine.send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, kDisplayFrame.data(),
	                      static_cast<int32_t>(kDisplayFrame.size()));
	check("SYSEX-ID-LATER-DELUGE", sysex_bytes(take_usb_cable0()), kDisplayFrame);

	din_in({0xF0, 0x7D, 0x00, 0x2C, 0xF7});
	check("SYSEX-ID-DIN-7D", take_din(), {0xF0, 0x7D, 0x7F, 0x2C, 0xF7});

	usb_sysex_in({0xF0, 0x7D, 0x00, 0x2D, 0xF7});
	(void)take_usb();
	usb_sysex_in(kIdentityRequest);
	check("SYSEX-ID-IDENTITY", sysex_bytes(take_usb_cable0()), identity_reply());

	reply_under_deluge_id();
}

// A hosted slot's device is reported with its details, its packets arrive on its slot's port with their cable as the
// group, and once it goes the slot reports nothing.
void leg_endpoint_read() {
	DelugeMidiEndpoint device = endpoint("MI-EP", 2, 2, 0x1234, 0x5678);
	deluge_host_usb_endpoint_attach(1, &device);
	DelugeMidiEndpoint seen{};
	const bool present = deluge_midi_endpoint(deluge_midi_usb_host_port(1), &seen);
	deluge_midi_endpoint_accept(deluge_midi_usb_host_port(1), seen.generation); // as the app does once it connects
	endpoint_in(1, {{0x19, 0x90, 0x3C, 0x40}});
	std::array<DelugeMidiUmp, 4> read{};
	const uint32_t n = deluge_midi_read_ump(deluge_midi_usb_host_port(1), read.data(), read.size());
	const uint32_t word = n == 1 ? read[0].words[0] : 0;
	deluge_host_usb_endpoint_detach(1);
	DelugeMidiEndpoint gone{};
	const bool after = deluge_midi_endpoint(deluge_midi_usb_host_port(1), &gone);
	check("ENDPOINT-READ",
	      {static_cast<uint8_t>(present), static_cast<uint8_t>(std::string_view{seen.name} == "MI-EP"),
	       static_cast<uint8_t>(seen.generation != 0), seen.cables_from_device,
	       static_cast<uint8_t>(seen.vendor_id >> 8), static_cast<uint8_t>(n), static_cast<uint8_t>(word >> 24),
	       static_cast<uint8_t>(word >> 16), static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word),
	       static_cast<uint8_t>(after)},
	      {1, 1, 1, 2, 0x12, 1, 0x21, 0x90, 0x3C, 0x40, 0});
}

/// The device on @p cable of hosted slot @p slot, if the app connected one.
deluge::midi::Device* hosted_device(uint8_t slot, uint8_t cable) {
	return deluge::test::cable_device(connectedUSBMIDIDevices[0][slot].connection, cable);
}

/// @p e with jack @p names, one per cable.
DelugeMidiEndpoint with_jacks(DelugeMidiEndpoint e, std::initializer_list<const char*> names) {
	uint8_t cable = 0;
	for (const char* name : names) {
		const std::string_view text{name};
		std::copy_n(text.data(), std::min(text.size(), sizeof(e.cable_names[0]) - 1), e.cable_names[cable++]);
	}
	return e;
}

/// Whether a note on @p cable of hosted @p slot goes thru to DIN while only @p listener has thru on.
uint8_t thru_hears(deluge::midi::Device* listener, uint8_t slot, uint8_t cable) {
	fresh(nullptr);
	if (listener == nullptr) {
		return 0;
	}
	listener->settings().thru = true;
	endpoint_in(slot, {{static_cast<uint8_t>(cable << 4 | 0x09), 0x90, 0x3C, 0x40}});
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	listener->settings().thru = false;
	return static_cast<uint8_t>(take_din() == Bytes{0x90, 0x3C, 0x40});
}

// A two-port endpoint's ports are two devices, named by the endpoint and their number, one endpoint's siblings; a
// note on each cable comes from its own port's device.
void leg_ports_split() {
	fresh(nullptr);
	const DelugeMidiEndpoint sq = endpoint("MI-SQ", 2, 2, 0x1234, 0x0002);
	deluge_host_usb_endpoint_attach(0, &sq);
	playbackHandler.midiRoutine();
	deluge::midi::Device* first = hosted_device(0, 0);
	deluge::midi::Device* second = hosted_device(0, 1);
	const bool both = first != nullptr && second != nullptr;
	check("PORTS-SPLIT",
	      {static_cast<uint8_t>(both && first != second),
	       static_cast<uint8_t>(both && first->name() == "MI-SQ 1" && second->name() == "MI-SQ 2"),
	       static_cast<uint8_t>(both && deluge::midi::same_endpoint(*first, *second)), thru_hears(second, 0, 1),
	       thru_hears(second, 0, 0)},
	      {1, 1, 1, 1, 0});
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
}

// Every cable of an endpoint connects, past the fourth.
void leg_ports_past_4() {
	fresh(nullptr);
	const DelugeMidiEndpoint octo = endpoint("MI-OCTO", 8, 8, 0x1234, 0x0008);
	deluge_host_usb_endpoint_attach(0, &octo);
	playbackHandler.midiRoutine();
	deluge::midi::Device* seventh = hosted_device(0, 6);
	check("PORTS-PAST-4",
	      {static_cast<uint8_t>(seventh != nullptr && seventh->name() == "MI-OCTO 7"), thru_hears(seventh, 0, 6)},
	      {1, 1});
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
}

// Plugged in again with other jack names, an endpoint's ports are the same devices: references keep matching.
void leg_ports_replug_same() {
	fresh(nullptr);
	const DelugeMidiEndpoint sq = endpoint("MI-SQ", 2, 2, 0x1234, 0x0002);
	deluge_host_usb_endpoint_attach(0, &sq);
	playbackHandler.midiRoutine();
	deluge::midi::Device* first = hosted_device(0, 0);
	deluge::midi::Device* second = hosted_device(0, 1);
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
	const DelugeMidiEndpoint renamed = with_jacks(sq, {"MIDI Out", "Sync Out"});
	deluge_host_usb_endpoint_attach(0, &renamed);
	playbackHandler.midiRoutine();
	check("PORTS-REPLUG-SAME",
	      {static_cast<uint8_t>(first != nullptr && hosted_device(0, 0) == first),
	       static_cast<uint8_t>(second != nullptr && hosted_device(0, 1) == second),
	       static_cast<uint8_t>(second != nullptr && second->name() == "MI-SQ Sync Out")},
	      {1, 1, 1});
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
}

/// An identity request with ten data bytes after it (still answered), on cable 0: long enough to reach the app as
/// several UMP packets, so the app reassembles it. Sent in two halves.
const std::vector<Packet> kLongIdentityHead{
    {0x04, 0xF0, 0x7E, 0x7F}, {0x04, 0x06, 0x01, 0x00}, {0x04, 0x00, 0x00, 0x00}};
const std::vector<Packet> kLongIdentityTail{
    {0x04, 0x00, 0x00, 0x00}, {0x04, 0x00, 0x00, 0x00}, {0x05, 0xF7, 0x00, 0x00}};

/// Two identical units (same name and ids) in slots 0 and 1, connected.
void attach_twins() {
	fresh(nullptr);
	const DelugeMidiEndpoint twin = endpoint("MI-TWIN", 1, 1, 0x1234, 0x0007);
	deluge_host_usb_endpoint_attach(0, &twin);
	deluge_host_usb_endpoint_attach(1, &twin);
	playbackHandler.midiRoutine();
	(void)take_endpoint(0);
	(void)take_endpoint(1);
}

void detach_twins() {
	deluge_host_usb_endpoint_detach(0);
	deluge_host_usb_endpoint_detach(1);
	playbackHandler.midiRoutine();
}

/// Whether hosted slot @p slot was sent one identity reply.
uint8_t replied(uint8_t slot) {
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	return static_cast<uint8_t>(sysex_bytes(take_endpoint(slot)) == identity_reply());
}

// Two identical units are one device, but each connection reassembles its own SysEx: requests interleaved between them
// both complete, and each is answered on the connection it came from.
void leg_twin_sysex() {
	attach_twins();
	endpoint_in(0, kLongIdentityHead);
	endpoint_in(1, kLongIdentityHead);
	playbackHandler.midiRoutine();
	endpoint_in(0, kLongIdentityTail);
	endpoint_in(1, kLongIdentityTail);
	const uint8_t first = replied(0);
	check("TWIN-SYSEX", {static_cast<uint8_t>(hosted_device(0, 0) == hosted_device(1, 0)), first, replied(1)},
	      {1, 1, 1});
	detach_twins();
}

// The settings applied (a card read, Reset MIDI Devices) reach a plugged-in unit's live groups, as a menu edit does:
// both of a twin's connections take the store's input zones.
void leg_apply_hosted() {
	using deluge::midi::Direction;
	attach_twins();
	const deluge::test::midi_settings::Held held;
	deluge::midi::Device* device = hosted_device(0, 0);
	if (device != nullptr) {
		deluge::test::midi_settings::store_lower_members(*device, Direction::In, 4);
		deluge::midi::settings::apply();
	}
	const deluge::midi::GroupProtocol* a = deluge::test::cable_group(connectedUSBMIDIDevices[0][0].connection, 0);
	const deluge::midi::GroupProtocol* b = deluge::test::cable_group(connectedUSBMIDIDevices[0][1].connection, 0);
	check("APPLY-HOSTED",
	      {static_cast<uint8_t>(a != nullptr ? a->zones(Direction::In).lower_last_member() : 0xFF),
	       static_cast<uint8_t>(b != nullptr ? b->zones(Direction::In).lower_last_member() : 0xFF)},
	      {4, 4});
	if (device != nullptr) {
		deluge::test::midi_settings::store_lower_members(*device, Direction::In, 0);
		deluge::midi::settings::apply();
	}
	detach_twins();
}

// A note held on a channel the applied zones take stays held in the unit's live group, as one does through a menu edit
// (mpe_zone_change_spec's menu example, which also checks the instrument: a zone set releases nothing).
void leg_apply_hosted_held() {
	using deluge::midi::Direction;
	attach_twins();
	const deluge::test::midi_settings::Held held;
	endpoint_in(0, {{0x09, 0x92, 0x3C, 0x40}}); // note 60 on channel 3 (index 2)
	playbackHandler.midiRoutine();
	deluge::midi::Device* device = hosted_device(0, 0);
	if (device != nullptr) {
		deluge::test::midi_settings::store_lower_members(*device, Direction::In, 4);
		deluge::midi::settings::apply();
	}
	const deluge::midi::GroupProtocol* a = deluge::test::cable_group(connectedUSBMIDIDevices[0][0].connection, 0);
	check("APPLY-HOSTED-HELD",
	      {static_cast<uint8_t>(a != nullptr ? a->zones(Direction::In).lower_last_member() : 0xFF),
	       static_cast<uint8_t>(a != nullptr && a->held(2, 0x3C))},
	      {4, 1});
	endpoint_in(0, {{0x08, 0x82, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	if (device != nullptr) {
		deluge::test::midi_settings::store_lower_members(*device, Direction::In, 0);
		deluge::midi::settings::apply();
	}
	detach_twins();
}

// A settings apply that changes no zone (Reset MIDI Follow, Unlearn All: a capture, then an apply) leaves each unit's
// live zones as they are: one twin's MCM moved the shared port and its own group, the other twin keeps its own.
void leg_apply_keeps_twin_zones() {
	using deluge::midi::Direction;
	attach_twins();
	const deluge::test::midi_settings::Held held;
	// RPN 6 (MPE configuration) on channel 1, the lower zone's master: 5 member channels, from the first twin
	endpoint_in(0, {{0x0B, 0xB0, 0x65, 0x00}, {0x0B, 0xB0, 0x64, 0x06}, {0x0B, 0xB0, 0x06, 0x05}});
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	deluge::midi::settings::capture();
	deluge::midi::settings::apply();
	const deluge::midi::GroupProtocol* a = deluge::test::cable_group(connectedUSBMIDIDevices[0][0].connection, 0);
	const deluge::midi::GroupProtocol* b = deluge::test::cable_group(connectedUSBMIDIDevices[0][1].connection, 0);
	check("APPLY-KEEPS-TWIN-ZONES",
	      {static_cast<uint8_t>(a != nullptr ? a->zones(Direction::In).lower_last_member() : 0xFF),
	       static_cast<uint8_t>(b != nullptr ? b->zones(Direction::In).lower_last_member() : 0xFF)},
	      {5, 0});
	if (deluge::midi::Device* device = hosted_device(0, 0); device != nullptr) {
		deluge::test::midi_settings::store_lower_members(*device, Direction::In, 0);
		deluge::midi::settings::apply();
	}
	detach_twins();
}

// One unit going mid-SysEx leaves the other's SysEx on the same port whole.
void leg_twin_gone_mid_sysex() {
	attach_twins();
	endpoint_in(0, kLongIdentityHead);
	endpoint_in(1, kLongIdentityHead);
	playbackHandler.midiRoutine();
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
	endpoint_in(1, kLongIdentityTail);
	check("TWIN-GONE-MID-SYSEX", {replied(1)}, {1});
	detach_twins();
}

// An MPE configuration received from one unit sets the port device's zones (kept by the next save, shown) and that
// connection's; the other unit's connection keeps its own.
void leg_mcm_snapshot() {
	attach_twins();
	const deluge::test::midi_settings::Held held;
	deluge::test::midi_settings::saved_now();
	// RPN 6 (MPE configuration) on channel 1, the lower zone's master: 5 member channels
	endpoint_in(0, {{0x0B, 0xB0, 0x65, 0x00}, {0x0B, 0xB0, 0x64, 0x06}, {0x0B, 0xB0, 0x06, 0x05}});
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	deluge::midi::Device* device = hosted_device(0, 0);
	const deluge::midi::GroupProtocol* other = deluge::test::cable_group(connectedUSBMIDIDevices[0][1].connection, 0);
	const deluge::midi::GroupProtocol* sender = deluge::test::cable_group(connectedUSBMIDIDevices[0][0].connection, 0);
	check(
	    "MCM-SNAPSHOT",
	    {static_cast<uint8_t>(device != nullptr
	                              ? device->expression_config().zones(deluge::midi::Direction::In).lower_last_member()
	                              : 0xFF),
	     static_cast<uint8_t>(device != nullptr && deluge::test::midi_settings::next_save_writes(*device)),
	     static_cast<uint8_t>(sender != nullptr ? sender->zones(deluge::midi::Direction::In).lower_last_member()
	                                            : 0xFF),
	     static_cast<uint8_t>(other != nullptr ? other->zones(deluge::midi::Direction::In).lower_last_member() : 0xFF)},
	    {5, 1, 5, 0});
	if (device != nullptr) {
		deluge::test::set_zones(*device, deluge::midi::Direction::In, 0, 15); // as it was, for the legs after
	}
	detach_twins();
}

// A pitch bend range received from a hosted unit (RPN 0) reaches the port's saved state, which a track learned from the
// port reads its bend range from.
void leg_bend_snapshot() {
	attach_twins();
	// RPN 0 (pitch bend sensitivity) on channel 3: 48 semitones
	endpoint_in(0, {{0x0B, 0xB2, 0x65, 0x00}, {0x0B, 0xB2, 0x64, 0x00}, {0x0B, 0xB2, 0x06, 0x30}});
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	deluge::midi::Device* device = hosted_device(0, 0);
	check("BEND-SNAPSHOT",
	      {static_cast<uint8_t>(
	          device != nullptr
	              ? device->expression_config().expression(deluge::midi::Direction::In).channel_bend_range(2)
	              : 0xFF)},
	      {48});
	if (device != nullptr) {
		device->expression_config().expression(deluge::midi::Direction::In).set_channel_bend_range(2, 0); // as it was
	}
	detach_twins();
}

// A Deluge JSON request queued from a unit that is then unplugged is never answered to whatever is plugged into its
// slot next: its connection's state is gone with it.
void leg_sysex_after_unplug() {
	attach_twins();
	const std::string_view json = R"({"ping":{}})";
	Bytes request{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x04, 0x01};
	request.insert(request.end(), json.begin(), json.end());
	request.push_back(0xF7);
	endpoint_in(0, sysex_packets(request, 0));
	playbackHandler.midiRoutine(); // read and queued, not yet answered
	deluge_host_usb_endpoint_detach(0);
	playbackHandler.midiRoutine();
	const DelugeMidiEndpoint other = endpoint("MI-NEXT-IN-SLOT", 1, 1, 0x1234, 0x0008);
	deluge_host_usb_endpoint_attach(0, &other);
	playbackHandler.midiRoutine();
	(void)take_endpoint(0);
	smSysex::handleNextSysEx();
	for (int32_t i = 0; i < kDinRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	check("SYSEX-AFTER-UNPLUG", {static_cast<uint8_t>(take_endpoint(0).size())}, {0});
	deluge_host_usb_endpoint_detach(0);
	detach_twins();
}

// A global command saved to flash keeps only the device's USB ids, no port: read back, it hears every port of the
// device.
void leg_flash_any_port() {
	fresh(nullptr);
	const DelugeMidiEndpoint two = endpoint("MI-FLASH", 2, 2, 0x1234, 0x0F1A);
	deluge_host_usb_endpoint_attach(2, &two);
	playbackHandler.midiRoutine();
	const bool saved_differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
	MIDIDeviceManager::differentiatingInputsByDevice = true;
	const std::array<uint8_t, 4> flash{0x34, 0x12, 0x1A, 0x0F}; // vendor and product ids, little-endian
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::PLAY, flash.data());
	LearnedMIDI& play = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)];
	deluge::midi::Device* second = hosted_device(2, 1);
	check("FLASH-ANY-PORT",
	      {static_cast<uint8_t>(play.any_port), static_cast<uint8_t>(second != nullptr && play.equalsCable(second))},
	      {1, 1});
	play.clear();
	MIDIDeviceManager::differentiatingInputsByDevice = saved_differentiating;
	deluge_host_usb_endpoint_detach(2);
	playbackHandler.midiRoutine();
}

// The computer's third port, "Deluge SysEx", is for tools: nothing but SysEx is taken from it. A note on it is not
// played nor passed on, even with MIDI thru on for it.
void leg_sysex_port_note() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable3);
	usb_in({{0x29, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	Bytes got = take_din();
	const Bytes usb = flatten(take_usb());
	got.insert(got.end(), usb.begin(), usb.end());
	check("SYSEX-PORT-NOTE", got, {});
}

// Clock on the SysEx port moves nothing, even with the port set to receive clock.
void leg_sysex_port_clock() {
	fresh(nullptr);
	deluge::midi::Device& port = MIDIDeviceManager::upstreamUSBMIDICable3;
	const bool saved = port.settings().receive_clock;
	port.settings().receive_clock = true;
	usb_in({{0x2F, 0xFA, 0x00, 0x00}, {0x2F, 0xF8, 0x00, 0x00}, {0x2F, 0xF8, 0x00, 0x00}});
	playbackHandler.midiRoutine();
	const bool following = playbackHandler.isExternalClockActive();
	port.settings().receive_clock = saved;
	if (playbackHandler.playbackState != 0) {
		playbackHandler.endPlayback();
	}
	check("SYSEX-PORT-CLOCK", {static_cast<uint8_t>(following)}, {0});
}

// An MPE configuration message on the SysEx port configures nothing.
void leg_sysex_port_mcm() {
	fresh(nullptr);
	deluge::midi::Device& port = MIDIDeviceManager::upstreamUSBMIDICable3;
	const uint8_t before = port.expression_config().zones(deluge::midi::Direction::In).lower_last_member();
	usb_in({{0x2B, 0xB0, 0x65, 0x00}, {0x2B, 0xB0, 0x64, 0x06}, {0x2B, 0xB0, 0x06, 0x07}});
	playbackHandler.midiRoutine();
	check("SYSEX-PORT-MCM", {port.expression_config().zones(deluge::midi::Direction::In).lower_last_member()},
	      {before});
}

// A tool's identity request on the SysEx port is answered there, and only there.
void leg_sysex_port_identity() {
	fresh(nullptr);
	const Bytes padded{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7};
	usb_in(sysex_packets(padded, 2));
	playbackHandler.midiRoutine();
	const std::vector<Packet> sent = take_usb();
	Bytes got = sysex_bytes(on_cable(sent, 2));
	const Bytes elsewhere = flatten(on_cable(sent, 0));
	got.insert(got.end(), elsewhere.begin(), elsewhere.end());
	check("SYSEX-PORT-IDENTITY", got, identity_reply());
}

// A JSON request on the SysEx port, answered in several packets after the card is free: every packet on the port.
void leg_sysex_port_json() {
	fresh(nullptr);
	const std::string_view json = R"({"ping":{}})";
	Bytes request{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x04, 0x01};
	request.insert(request.end(), json.begin(), json.end());
	request.push_back(0xF7);
	usb_in(sysex_packets(request, 2));
	playbackHandler.midiRoutine();
	smSysex::handleNextSysEx();
	for (int32_t i = 0; i < kUsbRoutines; i++) {
		playbackHandler.midiRoutine();
	}
	const std::vector<Packet> sent = take_usb();
	const size_t on_port = on_cable(sent, 2).size();
	check("SYSEX-PORT-JSON", {static_cast<uint8_t>(on_port > 1), static_cast<uint8_t>(sent.size() - on_port)}, {1, 0});
}

// Unplugged and plugged in again, the SysEx port still takes nothing but SysEx.
void leg_sysex_port_replug() {
	fresh(&MIDIDeviceManager::upstreamUSBMIDICable3);
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	usb_in({{0x29, 0x90, 0x3C, 0x40}});
	playbackHandler.midiRoutine();
	Bytes got = take_din();
	const Bytes usb = flatten(take_usb());
	got.insert(got.end(), usb.begin(), usb.end());
	check("SYSEX-PORT-REPLUG", got, {});
}

// A global command on the computer's SysEx port is saved to flash as that port, and read back to it.
void leg_flash_port_3() {
	fresh(nullptr);
	LearnedMIDI& play = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)];
	play.clear();
	play.cable = &MIDIDeviceManager::upstreamUSBMIDICable3;
	std::array<uint8_t, 4> flash{};
	MIDIDeviceManager::writeDeviceReferenceToFlash(GlobalMIDICommand::PLAY, flash.data());
	play.clear();
	MIDIDeviceManager::readDeviceReferenceFromFlash(GlobalMIDICommand::PLAY, flash.data());
	const bool port_3 = play.cable == &MIDIDeviceManager::upstreamUSBMIDICable3;
	play.clear();
	check("FLASH-PORT-3", {flash[0], flash[1], static_cast<uint8_t>(port_3)}, {VENDOR_ID_UPSTREAM_USB3, 0, 1});
}

constexpr void (*kLegs[])() = {leg_conn_boot_zones,
                               leg_usb_note,
                               leg_computer_first,
                               leg_computer_replug_input,
                               leg_sd_busy,
                               leg_transfers,
                               leg_cable,
                               leg_overflow_usb,
                               leg_overflow_din,
                               leg_usb_corrupt,
                               leg_conn_din_mcm,
                               leg_conn_replug,
                               leg_cin_mismatch,
                               leg_sysex_running_status,
                               leg_tune,
                               leg_stale,
                               leg_malformed,
                               leg_interleave,
                               leg_din_realtime,
                               leg_detach,
                               leg_clock_receive,
                               leg_clock_song_position,
                               leg_sysex_id,
                               leg_endpoint_read,
                               leg_ports_split,
                               leg_ports_past_4,
                               leg_ports_replug_same,
                               leg_twin_sysex,
                               leg_twin_gone_mid_sysex,
                               leg_mcm_snapshot,
                               leg_apply_hosted,
                               leg_apply_hosted_held,
                               leg_apply_keeps_twin_zones,
                               leg_flash_any_port,
                               leg_bend_snapshot,
                               leg_sysex_after_unplug,
                               leg_sysex_port_note,
                               leg_sysex_port_clock,
                               leg_sysex_port_mcm,
                               leg_sysex_port_identity,
                               leg_sysex_port_json,
                               leg_sysex_port_replug,
                               leg_flash_port_3};

void run_tick() {
	switch (g_stage) {
	case Stage::Attach:
		deluge_host_usb_midi_attach(true);
		g_stage = Stage::Settle;
		break;
	case Stage::Settle:
		if (++g_ticks >= kAttachTicks) {
			g_stage = Stage::Legs;
		}
		break;
	case Stage::Legs:
		kLegs[g_leg]();
		if (++g_leg == std::size(kLegs)) {
			thru_only(nullptr);
			deluge_host_usb_midi_attach(false);
			g_report.printResult();
			g_summary_printed = true;
			g_stage = Stage::Done;
		}
		break;
	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_midi_input_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Attach;
	g_step_done = false;
	g_summary_printed = false;
	g_report.reset();
	g_ticks = 0;
	g_leg = 0;
}

bool deluge_scenario_midi_input_complete(void) {
	return g_summary_printed;
}

void deluge_scenario_midi_input_dispatch_step(void) {
	if (g_summary_printed) {
		return;
	}
	g_step_done = false;
	run_tick();
	g_step_done = true;
}

bool deluge_scenario_midi_input_step_done(void) {
	return g_step_done;
}

int32_t deluge_scenario_midi_input_failures(void) {
	return g_report.failures();
}

} // extern "C"
