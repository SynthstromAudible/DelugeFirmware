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
/// @brief MIDI output reaches the wire as it always has, on DIN and on USB: recording legs compare the exact DIN bytes
/// and USB packets the app sends with the legacy app's (MO-REC lines, `midi_output_recording.inc`); fix legs check what
/// the output fixes promise (MO-). Each leg runs in one tick; a leg that needs queue room to come back runs the MIDI
/// routine and flushes between steps.
///
/// Gate midi-output:
///     MIDI output on DIN and USB must stay byte for byte what the app has always sent, for every message kind and
///     SysEx length, on every USB cable, with the 0x7D reply and a clock after a DIN SysEx; and a SysEx must never be
///     lost to a full queue: one that does not fit waits and goes whole, a DIN SysEx over 1 KB goes, a second SysEx on
///     a busy cable is refused rather than mixed in, a clock may go between a paused DIN SysEx's bytes while a note
///     waits for its end, F1 and F3 take code index 0x2 on USB, and a USB detach abandons a SysEx in progress.
#include "definitions_cxx.hpp"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "libdeluge/midi_io.h"
#include "libdeluge/timed_output.h"
#include "libdeluge/usb.h"
#include "playback/playback_handler.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "scenarios/support/usb_midi_capture.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import deluge.midi.device;
import deluge.midi.protocol;
import deluge.midi.wire;

// See staging_release_scenario.cpp: the app's printf alias has no provider in this harness.
#ifdef printf
#undef printf
#endif

extern "C" uint32_t deluge_host_midi_out_take(uint8_t* dst, uint32_t cap);

DELUGE_SCENARIO_DECLARE(midi_output);

namespace {

#include "../../fixtures/midi/midi_output_recording.inc"

using deluge::midi::Message;
using deluge::scenarios::usb_midi::Bytes;
using deluge::scenarios::usb_midi::endpoint;
using deluge::scenarios::usb_midi::endpoint_in;
using deluge::scenarios::usb_midi::flatten;
using deluge::scenarios::usb_midi::on_cable;
using deluge::scenarios::usb_midi::Packet;
using deluge::scenarios::usb_midi::sysex_bytes;
using deluge::scenarios::usb_midi::take_endpoint;
using deluge::scenarios::usb_midi::take_usb;

/// The USB peripheral's port.
constexpr DelugeMidiPort kUsbPort = 1;
/// Ticks after attaching USB-MIDI before the first leg, so the MIDI routine has attached the cables.
constexpr int32_t kAttachTicks = 10;
/// MIDI routines a draining leg runs, each followed by a flush: enough to drain a 2,000-byte SysEx.
constexpr int32_t kDrainRoutines = 80;

enum class Stage : uint8_t { Attach, Settle, Legs, Done };

Stage g_stage = Stage::Attach;
bool g_step_done = false;
bool g_summary_printed = false;
deluge::scenarios::ScenarioReport g_report{"MO"};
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

/// A SysEx of @p length bytes, framed, its payload counting up.
Bytes sysex_of(size_t length) {
	Bytes out(length, 0);
	for (size_t i = 0; i < length; i++) {
		out[i] = static_cast<uint8_t>(i & 0x7F);
	}
	out.front() = 0xF0;
	out.back() = 0xF7;
	return out;
}

void send_sysex(deluge::midi::Device& cable, const Bytes& sysex) {
	midiEngine.send_sysex(cable, sysex.data(), static_cast<int32_t>(sysex.size()));
}

/// Starts a leg from silence: USB attached, nothing stalled, thru off, nothing queued or kept.
void fresh() {
	deluge_host_usb_midi_attach(true);
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, false);
	deluge_host_midi_out_stall(kUsbPort, false);
	for (deluge::midi::Device* cable :
	     {&MIDIDeviceManager::dinMIDIPorts, &MIDIDeviceManager::upstreamUSBMIDICable1,
	      &MIDIDeviceManager::upstreamUSBMIDICable2, &MIDIDeviceManager::upstreamUSBMIDICable3}) {
		deluge::test::live_group(*cable).set_reply_id(deluge::midi::SysexId::Deluge);
	}
	(void)take_din();
	(void)take_usb();
}

/// The routines that follow a USB connection change, as the app runs them: the MIDI routine connects what the board
/// reports (before its reads), and the slow routine runs a freshly connected device's hook.
void connect_routines() {
	midiEngine.checkIncomingUsbMidi();
	MIDIDeviceManager::slowRoutine();
}

/// Runs the MIDI routine and flushes, @p n times: queue room comes back, and a paused SysEx goes on.
void drain(int32_t n = kDrainRoutines) {
	for (int32_t i = 0; i < n; i++) {
		playbackHandler.midiRoutine();
		deluge_host_out_flush();
	}
}

void check(const char* leg, const Bytes& got, const Bytes& want) {
	printf("MO-%s got=%s want=%s\n", leg, hex(got).c_str(), hex(want).c_str());
	if (got != want) {
		g_report.fail("%s: got %s, want %s", leg, hex(got).c_str(), hex(want).c_str());
	}
}

/// Prints a recording leg's output and compares it with the legacy app's.
void record(std::string_view leg, const Bytes& din, const std::vector<Packet>& usb) {
	const std::string got = "din=" + hex(din) + " usb=" + hex(flatten(usb));
	printf("MO-REC %.*s %s\n", static_cast<int>(leg.size()), leg.data(), got.c_str());
	const auto* entry = std::ranges::find(kRecording, leg, &std::pair<std::string_view, std::string_view>::first);
	if (entry == std::end(kRecording)) {
		g_report.fail("%.*s: no recording", static_cast<int>(leg.size()), leg.data());
	}
	else if (entry->second != got) {
		g_report.fail("%.*s: differs from the recording", static_cast<int>(leg.size()), leg.data());
	}
}

/// Every message kind the app sends, with data bytes 0x12 and 0x34, on channels 0 and 15.
std::vector<Message> every_kind() {
	std::vector<Message> out;
	for (const uint8_t status : {0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0}) {
		for (const uint8_t channel : {0, 15}) {
			out.push_back(Message::from_status(static_cast<uint8_t>(status | channel), 0x12, 0x34));
		}
	}
	for (const uint8_t status : {0xF1, 0xF2, 0xF3, 0xF6, 0xF8, 0xFA, 0xFB, 0xFC, 0xFE, 0xFF}) {
		out.push_back(Message::from_status(status, 0x12, 0x34));
	}
	return out;
}

deluge::midi::Device* const kUsbCables[] = {&MIDIDeviceManager::upstreamUSBMIDICable1,
                                            &MIDIDeviceManager::upstreamUSBMIDICable2,
                                            &MIDIDeviceManager::upstreamUSBMIDICable3};

void leg_din_kinds() {
	fresh();
	for (const Message& m : every_kind()) {
		midiEngine.send(MIDIDeviceManager::dinMIDIPorts, m);
	}
	record("DIN-KINDS", take_din(), take_usb());
}

void leg_usb_kinds() {
	fresh();
	for (deluge::midi::Device* cable : kUsbCables) {
		for (const Message& m : every_kind()) {
			midiEngine.send(*cable, m);
		}
	}
	record("USB-KINDS", take_din(), take_usb());
}

void leg_din_sysex() {
	fresh();
	for (const size_t length : {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20}) {
		send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex_of(length));
	}
	// Each long one alone: the DIN queue holds 1,024 bytes.
	Bytes din = take_din();
	for (const size_t length : {100, 511, 512, 1000, 1023, 1024}) {
		send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex_of(length));
		const Bytes more = take_din();
		din.insert(din.end(), more.begin(), more.end());
	}
	record("DIN-SYSEX", din, take_usb());
}

void leg_usb_sysex() {
	fresh();
	std::vector<Packet> usb;
	const auto take_into = [&usb] {
		const std::vector<Packet> more = take_usb();
		usb.insert(usb.end(), more.begin(), more.end());
	};
	for (const size_t length : {6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 100, 1024}) {
		send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(length));
		take_into();
	}
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(3072));
	take_into();
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable2, sysex_of(100));
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable3, sysex_of(100));
	take_into();
	record("USB-SYSEX", take_din(), usb);
}

/// A SysEx of @p length bytes under the Deluge header, the rest as `sysex_of`'s.
Bytes deluge_sysex_of(size_t length) {
	Bytes out = sysex_of(length);
	std::ranges::copy(deluge::midi::kDelugeSysexId, out.begin() + 1);
	return out;
}

// A cable whose requests use the developer ID sends a Deluge-header message as F0 7D and the rest after the header.
void leg_0x7d() {
	fresh();
	deluge::test::live_group(MIDIDeviceManager::upstreamUSBMIDICable1).set_reply_id(deluge::midi::SysexId::Developer);
	Bytes want;
	for (const size_t length : {20, 200}) {
		const Bytes sysex = deluge_sysex_of(length);
		send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex);
		want.insert(want.end(), {0xF0, 0x7D});
		want.insert(want.end(), sysex.begin() + 5, sysex.end());
	}
	const std::vector<Packet> usb = take_usb();
	check("0X7D", sysex_bytes(usb), want);
	record("0X7D", take_din(), usb);
	deluge::test::live_group(MIDIDeviceManager::upstreamUSBMIDICable1).set_reply_id(deluge::midi::SysexId::Deluge);
}

void leg_clock_after_sysex() {
	fresh();
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex_of(300));
	midiEngine.send(MIDIDeviceManager::dinMIDIPorts, Message::clock());
	record("CLOCK-AFTER-SYSEX", take_din(), take_usb());
}

// Fix 1: a DIN SysEx that does not fit was refused and lost; it waits and goes whole.
void leg_din_paused() {
	fresh();
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, true);
	for (int32_t i = 0; i < 250; i++) {
		midiEngine.send(MIDIDeviceManager::dinMIDIPorts, Message::note_on(0, 0x3C, 0x40));
	}
	const Bytes sysex = sysex_of(300);
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex);
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, false);
	drain(20);
	const Bytes din = take_din();
	const Bytes tail = din.size() >= sysex.size() ? Bytes(din.end() - sysex.size(), din.end()) : din;
	check("DIN-PAUSED", tail, sysex);
}

// Fix 1: a USB SysEx into a nearly full queue lost everything past the first packets; it waits and goes whole.
void leg_usb_paused() {
	fresh();
	deluge_host_midi_out_stall(kUsbPort, true);
	for (int32_t i = 0; i < 1000; i++) {
		midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::note_on(0, 0x3C, 0x40));
	}
	const Bytes sysex = sysex_of(600);
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable2, sysex);
	deluge_host_midi_out_stall(kUsbPort, false);
	drain(20);
	check("USB-PAUSED", sysex_bytes(on_cable(take_usb(), 1)), sysex);
}

// A SysEx is taken only while its route's sender is idle: can_send_sysex says so before the send, so a caller whose
// message cannot be made again (the event drain) waits instead of losing it.
void leg_sysex_ready() {
	fresh();
	const auto ready = [](deluge::midi::Device& cable) {
		return Bytes{static_cast<uint8_t>(midiEngine.can_send_sysex(cable) ? 1 : 0)};
	};
	deluge::midi::Device& usb = MIDIDeviceManager::upstreamUSBMIDICable1;
	Bytes got = ready(usb);
	// A full queue holds the SysEx in its sender, as in leg_usb_paused.
	deluge_host_midi_out_stall(kUsbPort, true);
	for (int32_t i = 0; i < 1000; i++) {
		midiEngine.send(usb, Message::note_on(0, 0x3C, 0x40));
	}
	send_sysex(usb, sysex_of(600));
	const Bytes busy = ready(usb);
	got.insert(got.end(), busy.begin(), busy.end());
	deluge_host_midi_out_stall(kUsbPort, false);
	drain(20);
	const Bytes done = ready(usb);
	got.insert(got.end(), done.begin(), done.end());
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex_of(2000));
	const Bytes din_busy = ready(MIDIDeviceManager::dinMIDIPorts);
	got.insert(got.end(), din_busy.begin(), din_busy.end());
	drain();
	const Bytes din_done = ready(MIDIDeviceManager::dinMIDIPorts);
	got.insert(got.end(), din_done.begin(), din_done.end());
	(void)take_usb();
	(void)take_din();
	check("SYSEX-READY", got, {1, 0, 1, 0, 1});
}

// Fix 2: a DIN SysEx larger than the DIN queue was refused; it goes.
void leg_din_large() {
	fresh();
	const Bytes sysex = sysex_of(2000);
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex);
	drain();
	check("DIN-LARGE", take_din(), sysex);
}

// Fix 3: F1 and F3 went on USB with code index 0xF, which carries one byte; USB-MIDI 1.0 gives them 0x2.
void leg_f1f3() {
	fresh();
	midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::from_status(0xF1, 0x23, 0));
	midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::from_status(0xF3, 0x05, 0));
	check("F1F3", flatten(take_usb()), {0x02, 0xF1, 0x23, 0x00, 0x02, 0xF3, 0x05, 0x00});
}

// A clock sent while a DIN SysEx is paused goes between its bytes (MIDI 1.0 allows real-time there); a note waits for
// its end.
void leg_din_interleave() {
	fresh();
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, true);
	const Bytes sysex = sysex_of(2000);
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex);
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, false);
	deluge_host_out_flush();
	midiEngine.send(MIDIDeviceManager::dinMIDIPorts, Message::clock());
	midiEngine.send(MIDIDeviceManager::dinMIDIPorts, Message::note_on(0, 0x3C, 0x40));
	drain();
	Bytes din = take_din();
	const auto start = std::ranges::find(din, 0xF0);
	const auto end = std::ranges::find(din, 0xF7);
	const auto clock = std::ranges::find(din, 0xF8);
	const bool inside = start < clock && clock < end;
	if (clock != din.end()) {
		din.erase(clock);
	}
	Bytes want = sysex;
	want.insert(want.end(), {0x90, 0x3C, 0x40});
	check("DIN-INTERLEAVE", inside ? din : Bytes{}, want);
}

// A second SysEx on a cable still sending one is refused, not mixed in.
void leg_busy() {
	fresh();
	deluge_host_midi_out_stall(kUsbPort, true);
	for (int32_t i = 0; i < 1000; i++) {
		midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable2, Message::note_on(0, 0x3C, 0x40));
	}
	const Bytes first = sysex_of(600);
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, first);
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(50));
	deluge_host_midi_out_stall(kUsbPort, false);
	drain(20);
	check("BUSY", sysex_bytes(on_cable(take_usb(), 0)), first);
}

// A USB detach abandons a SysEx in progress, the packets still queued and a note held behind it: after the replug,
// a new SysEx goes out alone.
void leg_detach() {
	fresh();
	deluge_host_midi_out_stall(kUsbPort, true);
	for (int32_t i = 0; i < 1000; i++) {
		midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable2, Message::note_on(0, 0x3C, 0x40));
	}
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(600));
	midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::note_on(0, 0x3C, 0x40));
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_midi_out_stall(kUsbPort, false);
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("DETACH", flatten(take_usb()), {0x04, 0xF0, 0x01, 0x02, 0x07, 0x03, 0x04, 0xF7});
}

/// A device on a cable no shipped device uses, its route set by the leg.
deluge::midi::Endpoint g_pooled_endpoint{deluge::midi::EndpointKind::UsbDownstream, "MO-POOLED", 0, 0};
deluge::midi::Device g_pooled = deluge::midi::Device::hosted(g_pooled_endpoint, 0, false);

// Any route's SysEx gets a sender, not only the shipped cables': a device on cable 3 sends one whole; a detach in the
// middle of the next abandons it, and after the replug a new one goes out alone.
void leg_pooled_sysex() {
	fresh();
	g_pooled.routes().clear();
	(void)g_pooled.routes().add({.port = kUsbPort, .group = 3, .may_send = true});
	const Bytes whole = sysex_of(300);
	send_sysex(g_pooled, whole);
	drain(5);
	check("POOLED-SYSEX", sysex_bytes(on_cable(take_usb(), 3)), whole);

	deluge_host_midi_out_stall(kUsbPort, true);
	send_sysex(g_pooled, sysex_of(600));
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	deluge_host_midi_out_stall(kUsbPort, false);
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	(void)take_usb();
	send_sysex(g_pooled, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("POOLED-DETACH", flatten(on_cable(take_usb(), 3)), {0x34, 0xF0, 0x01, 0x02, 0x37, 0x03, 0x04, 0xF7});
}

// A route that may not send (a device the app sends no MIDI) takes no channel message, but does take a SysEx.
void leg_no_send() {
	fresh();
	g_pooled.routes().clear();
	(void)g_pooled.routes().add({.port = kUsbPort, .group = 4, .may_send = false});
	midiEngine.send(g_pooled, Message::note_on(0, 0x3C, 0x40));
	send_sysex(g_pooled, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("NO-SEND", flatten(take_usb()), {0x44, 0xF0, 0x01, 0x02, 0x47, 0x03, 0x04, 0xF7});
	g_pooled.routes().clear();
}

/// Runs @p n MIDI routines and returns what hosted slot @p slot's device was sent, taken after each, as the device's
/// queue (16 packets) empties onto the bus.
std::vector<Packet> drain_endpoint(uint8_t slot, int32_t n = kDrainRoutines) {
	std::vector<Packet> sent;
	for (int32_t i = 0; i < n; i++) {
		drain(1);
		const std::vector<Packet> more = take_endpoint(slot);
		sent.insert(sent.end(), more.begin(), more.end());
	}
	return sent;
}

/// How many SysEx messages from Lumi Keys' manufacturer (00 21 10) @p packets carry.
uint8_t lumi_sysex_count(const std::vector<Packet>& packets) {
	const Bytes bytes = sysex_bytes(packets);
	constexpr std::array<uint8_t, 4> kHead{0xF0, 0x00, 0x21, 0x10};
	uint8_t count = 0;
	for (auto at = bytes.begin(); (at = std::search(at, bytes.end(), kHead.begin(), kHead.end())) != bytes.end();
	     ++at) {
		count++;
	}
	return count;
}

// One hosted device on two slots, slot 2 connected first: it has a route on each, its SysEx goes to the lower slot (0,
// the only one the host records), and its connect hook (Lumi Keys' setup SysEx) runs once per connection.
void leg_hosted_slots() {
	fresh();
	constexpr uint16_t kLumiVendor = 0x2af4;
	constexpr uint16_t kLumiProduct = 0x0e00;
	const auto plug = [](uint8_t slot) {
		const DelugeMidiEndpoint seam = endpoint("MO-HOSTED", 1, 1, kLumiVendor, kLumiProduct);
		deluge_host_usb_endpoint_attach(slot, &seam);
	};
	plug(2);
	connect_routines();
	plug(0);
	connect_routines();
	deluge::midi::Device& device = *deluge::test::cable_device(connectedUSBMIDIDevices[0][0].connection, 0);
	const auto routes = device.routes().entries();
	check("HOSTED-ROUTES",
	      {static_cast<uint8_t>(routes.size()), static_cast<uint8_t>(routes.front().port),
	       static_cast<uint8_t>(routes.back().port)},
	      {2, deluge_midi_usb_host_port(0), deluge_midi_usb_host_port(2)});

	(void)take_endpoint(2);
	const uint8_t first = lumi_sysex_count(drain_endpoint(0, 20));
	connect_routines();
	const uint8_t again = lumi_sysex_count(drain_endpoint(0, 20));
	deluge_host_usb_endpoint_detach(0);
	plug(0); // replugged before the routine sees it go: a new device in the slot
	connect_routines();
	const uint8_t replugged = lumi_sysex_count(drain_endpoint(0, 20));
	check("HOSTED-HOOK", {static_cast<uint8_t>(first > 0), again, static_cast<uint8_t>(replugged == first)}, {1, 0, 1});

	midiEngine.send(device, Message::note_on(0, 0x3C, 0x40));
	send_sysex(device, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	check("HOSTED-SEND", flatten(drain_endpoint(0)),
	      {0x09, 0x90, 0x3C, 0x40, 0x04, 0xF0, 0x01, 0x02, 0x07, 0x03, 0x04, 0xF7});
	deluge_host_usb_endpoint_detach(0);
	deluge_host_usb_endpoint_detach(2);
	connect_routines();
}

/// The hosted device named @p name, if the Deluge knows one.
deluge::midi::Device* hosted_named(std::string_view name) {
	deluge::midi::Device* found = nullptr;
	MIDIDeviceManager::forEachHostedDevice([&](deluge::midi::Device& device) {
		if (found == nullptr && device.name() == name) {
			found = &device;
		}
	});
	return found;
}

/// How many routes @p device has, and the port of its first (0 when it has none).
Bytes routes_of(const deluge::midi::Device* device) {
	if (device == nullptr) {
		return {0xFF};
	}
	const auto routes = device->routes().entries();
	return {static_cast<uint8_t>(routes.size()), static_cast<uint8_t>(routes.empty() ? 0 : routes.front().port)};
}

// A device the board reports in a slot connects on the app's routine: it has a route on the slot's port, and a note
// and a long SysEx (the pooled sender, batch by batch) reach it.
void leg_endpoint_connect() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-EP", 1, 1);
	deluge_host_usb_endpoint_attach(0, &seam);
	connect_routines();
	deluge::midi::Device* device = hosted_named("MO-EP");
	Bytes got = routes_of(device);
	if (device != nullptr) {
		midiEngine.send(*device, Message::note_on(0, 0x3C, 0x40));
		drain(5);
		got.push_back(static_cast<uint8_t>(flatten(take_endpoint(0)) == Bytes{0x09, 0x90, 0x3C, 0x40}));
		Bytes sysex{0xF0};
		for (int32_t i = 0; i < 598; i++) {
			sysex.push_back(static_cast<uint8_t>(i % 0x80));
		}
		sysex.push_back(0xF7);
		send_sysex(*device, sysex);
		// The device takes 16 packets at a time, as the board's queue does
		got.push_back(static_cast<uint8_t>(sysex_bytes(drain_endpoint(0, 60)) == sysex));
	}
	check("ENDPOINT-CONNECT", got, {1, deluge_midi_usb_host_port(0), 1, 1});
	deluge_host_usb_endpoint_detach(0);
	connect_routines();
}

// A slot whose device is replaced between two routines disconnects the old device and connects the new one.
void leg_endpoint_replace() {
	fresh();
	// Distinct IDs: a device known by the same IDs under another name would be taken for this one renamed
	const DelugeMidiEndpoint a = endpoint("MO-EP-A", 1, 1, 0x1209, 0x0ea1);
	const DelugeMidiEndpoint b = endpoint("MO-EP-B", 1, 1, 0x1209, 0x0eb2);
	deluge_host_usb_endpoint_attach(2, &a);
	connect_routines();
	deluge_host_usb_endpoint_detach(2);
	deluge_host_usb_endpoint_attach(2, &b);
	connect_routines();
	Bytes got = routes_of(hosted_named("MO-EP-A"));
	const Bytes now = routes_of(hosted_named("MO-EP-B"));
	got.insert(got.end(), now.begin(), now.end());
	check("ENDPOINT-REPLACE", got, {0, 0, 1, deluge_midi_usb_host_port(2)});
	deluge_host_usb_endpoint_detach(2);
	connect_routines();
}

// A device with cables only towards it (a sink) is connected and sent to.
void leg_endpoint_sink() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-EP-SINK", 0, 1);
	deluge_host_usb_endpoint_attach(3, &seam);
	connect_routines();
	deluge::midi::Device* device = hosted_named("MO-EP-SINK");
	if (device != nullptr) {
		midiEngine.send(*device, Message::note_on(0, 0x3C, 0x40));
		drain(5);
	}
	check("ENDPOINT-SINK", flatten(take_endpoint(3)), {0x09, 0x90, 0x3C, 0x40});
	deluge_host_usb_endpoint_detach(3);
	connect_routines();
}

// An endpoint that takes no MIDI from the Deluge (by its name) gets none on any of its ports.
void leg_no_send_ports() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("Synthstrom MIDI Foot Controller", 2, 2);
	deluge_host_usb_endpoint_attach(4, &seam);
	connect_routines();
	midiEngine.sendUsbMidi(Message::note_on(0, 0x3C, 0x40), kMIDIOutputFilterNoMPE);
	drain(5);
	check("NO-SEND-PORTS", flatten(take_endpoint(4)), {});
	deluge_host_usb_endpoint_detach(4);
	connect_routines();
}

// A many-port Lumi Keys runs its connect hook once per connection, not once per port.
void leg_lumi_once() {
	fresh();
	const DelugeMidiEndpoint one = endpoint("MO-LUMI", 1, 1, 0x2af4, 0x0e00);
	deluge_host_usb_endpoint_attach(2, &one);
	connect_routines();
	const uint8_t single = lumi_sysex_count(drain_endpoint(2, 20));
	deluge_host_usb_endpoint_detach(2);
	connect_routines();
	const DelugeMidiEndpoint two = endpoint("MO-LUMI", 2, 2, 0x2af4, 0x0e00);
	deluge_host_usb_endpoint_attach(2, &two);
	connect_routines();
	const uint8_t many = lumi_sysex_count(drain_endpoint(2, 20));
	check("LUMI-ONCE", {static_cast<uint8_t>(single > 0), static_cast<uint8_t>(many == single)}, {1, 1});
	deluge_host_usb_endpoint_detach(2);
	connect_routines();
}

// A clip's note reaches every port of a many-port endpoint, each on its own cable.
void leg_ports_broadcast() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-BCAST", 2, 2, 0x1209, 0x0ec3);
	deluge_host_usb_endpoint_attach(5, &seam);
	connect_routines();
	(void)take_endpoint(5);
	midiEngine.sendNote(MIDISource{}, true, 0x3C, 0x40, 0, kMIDIOutputFilterNoMPE);
	drain(5);
	const std::vector<Packet> sent = take_endpoint(5);
	check("PORTS-BROADCAST", flatten(on_cable(sent, 0)), {0x09, 0x90, 0x3C, 0x40});
	check("PORTS-BROADCAST-2", flatten(on_cable(sent, 1)), {0x19, 0x90, 0x3C, 0x40});
	deluge_host_usb_endpoint_detach(5);
	connect_routines();
}

// Each port's own settings decide what it gets: clock off on port 2 sends clock on port 1 only.
void leg_port_clock_off() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-CLOCKS", 2, 2, 0x1209, 0x0ec4);
	deluge_host_usb_endpoint_attach(5, &seam);
	connect_routines();
	(void)take_endpoint(5);
	deluge::midi::Device* second = hosted_named("MO-CLOCKS 2");
	if (second != nullptr) {
		second->settings().send_clock = false;
	}
	midiEngine.sendClock(MIDISource{});
	drain(5);
	const std::vector<Packet> sent = take_endpoint(5);
	check("PORT-CLOCK-OFF",
	      {static_cast<uint8_t>(second != nullptr), static_cast<uint8_t>(on_cable(sent, 0).size()),
	       static_cast<uint8_t>(on_cable(sent, 1).size())},
	      {1, 1, 0});
	if (second != nullptr) {
		second->settings().send_clock = true;
	}
	deluge_host_usb_endpoint_detach(5);
	connect_routines();
}

// A device with several cables is one device per port: a broadcast goes once on each port's own cable.
void leg_endpoint_one_cable() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-EP-TWO", 2, 2, 0x1209, 0x0ec2);
	deluge_host_usb_endpoint_attach(5, &seam);
	connect_routines();
	midiEngine.sendUsbMidi(Message::note_on(0, 0x3C, 0x40), kMIDIOutputFilterNoMPE);
	drain(5);
	check("ENDPOINT-ONE-CABLE", flatten(take_endpoint(5)), {0x09, 0x90, 0x3C, 0x40, 0x19, 0x90, 0x3C, 0x40});
	deluge_host_usb_endpoint_detach(5);
	connect_routines();
}

// A device with no cables towards it (a source) is never sent to: its route may not send.
void leg_endpoint_source() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-EP-SOURCE", 1, 0, 0x1209, 0x0ec3);
	deluge_host_usb_endpoint_attach(1, &seam);
	connect_routines();
	deluge::midi::Device* device = hosted_named("MO-EP-SOURCE");
	const auto routes = device != nullptr ? device->routes().entries() : decltype(device->routes().entries()){};
	check("ENDPOINT-SOURCE",
	      {static_cast<uint8_t>(routes.size()), static_cast<uint8_t>(!routes.empty() && routes.front().may_send)},
	      {1, 0});
	deluge_host_usb_endpoint_detach(1);
	connect_routines();
}

// Every cable of an endpoint connects, past the fourth, each its own port's device: a note on the sixth cable is held
// by the sixth port's device, not the first's.
void leg_endpoint_cables() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-EP-CABLES", 6, 6);
	deluge_host_usb_endpoint_attach(4, &seam);
	connect_routines();
	deluge::midi::Device* first_port = hosted_named("MO-EP-CABLES 1");
	deluge::midi::Device* sixth_port = hosted_named("MO-EP-CABLES 6");
	endpoint_in(4, {{0x09, 0x90, 0x3C, 0x40}, {0x59, 0x90, 0x3E, 0x40}});
	drain(5);
	// Held by each cable's connection, whose state is its own
	const deluge::midi::GroupProtocol* first_group =
	    deluge::test::cable_group(connectedUSBMIDIDevices[0][4].connection, 0);
	const deluge::midi::GroupProtocol* sixth_group =
	    deluge::test::cable_group(connectedUSBMIDIDevices[0][4].connection, 5);
	const bool first = first_port != nullptr && first_group != nullptr && first_group->held(0, 0x3C);
	const bool sixth = sixth_port != nullptr && sixth_group != nullptr && sixth_group->held(0, 0x3E);
	const bool apart = first_group != nullptr && !first_group->held(0, 0x3E);
	check("ENDPOINT-CABLES",
	      {static_cast<uint8_t>(connectedUSBMIDIDevices[0][4].connection.cable_count() - 1),
	       static_cast<uint8_t>(first), static_cast<uint8_t>(sixth), static_cast<uint8_t>(apart)},
	      {5, 1, 1, 1});
	deluge_host_usb_endpoint_detach(4);
	connect_routines();
}

// The computer's port and each hosted slot's are apart: a hosted device never shares the computer's port.
void leg_ports_apart() {
	fresh();
	check("PORTS-APART",
	      {deluge_midi_usb_peripheral_port(), deluge_midi_usb_host_port(0), deluge_midi_usb_host_port(5),
	       deluge_midi_port_count()},
	      {1, 2, 7, 8});
}

// What the app writes to a hosted slot's port goes to that slot's device, encoded as USB-MIDI 1.0 packets.
void leg_endpoint_write() {
	fresh();
	const DelugeMidiEndpoint device = endpoint("MO-EP-WRITE", 1, 1);
	deluge_host_usb_endpoint_attach(1, &device);
	DelugeMidiEndpoint seen{};
	(void)deluge_midi_endpoint(deluge_midi_usb_host_port(1), &seen);
	deluge_midi_endpoint_accept(deluge_midi_usb_host_port(1), seen.generation); // as the app does once it connects
	const DelugeUmpPacket note{.words = {0x20903C40, 0, 0, 0}};
	const bool written = deluge_midi_write_ump(deluge_midi_usb_host_port(1), &note, 1, 0);
	check("ENDPOINT-WRITE", flatten(take_endpoint(1)), {0x09, 0x90, 0x3C, 0x40});
	check("ENDPOINT-WRITTEN", {static_cast<uint8_t>(written)}, {1});
	deluge_host_usb_endpoint_detach(1);
}

/// A note to the computer's first cable, and whether it reached the computer. One routine first: the app learns that
/// a computer came or went on its routine, as it would from the board.
uint8_t computer_hears() {
	drain(1);
	(void)take_usb();
	midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::note_on(0, 0x3C, 0x40));
	drain(5);
	return static_cast<uint8_t>(flatten(on_cable(take_usb(), 0)) == Bytes{0x09, 0x90, 0x3C, 0x40});
}

/// Hosted slot @p slot's generation as the board reports it (0 when the slot reads empty).
uint32_t slot_generation(uint8_t slot) {
	DelugeMidiEndpoint seen{};
	return deluge_midi_endpoint(deluge_midi_usb_host_port(slot), &seen) ? seen.generation : 0;
}

/// Plugs the computer and a device in slot 0 into the bench, for a role leg.
void role_bench() {
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-ROLE", 1, 1, 0x1209, 0x0e70);
	deluge_host_usb_endpoint_attach(0, &seam);
	connect_routines();
}

/// Back to the bench: no role modelled, slot 0 empty.
void role_done() {
	deluge_host_usb_role_reset();
	deluge_host_usb_endpoint_detach(0);
	connect_routines();
}

// Computer, then Devices, then Computer again: each role drops what the other served, and coming back restores it.
void leg_role_computer_devices() {
	role_bench();
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	connect_routines();
	Bytes got{static_cast<uint8_t>(deluge_usb_is_host()), computer_hears()};
	const Bytes gone = routes_of(hosted_named("MO-ROLE"));
	got.insert(got.end(), gone.begin(), gone.end());
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	connect_routines();
	got.push_back(static_cast<uint8_t>(deluge_usb_is_host()));
	got.push_back(computer_hears());
	deluge::midi::Device* device = hosted_named("MO-ROLE");
	const Bytes back = routes_of(device);
	got.insert(got.end(), back.begin(), back.end());
	if (device != nullptr) {
		midiEngine.send(*device, Message::note_on(0, 0x3C, 0x40));
		drain(5);
		got.push_back(static_cast<uint8_t>(flatten(take_endpoint(0)) == Bytes{0x09, 0x90, 0x3C, 0x40}));
	}
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	connect_routines();
	got.push_back(computer_hears());
	check("ROLE-COMPUTER-DEVICES", got, {0, 1, 0, 0, 1, 0, 1, deluge_midi_usb_host_port(0), 1, 1});
	role_done();
}

// Leaving the host role and coming back finds the device again, as a new enumeration: a new generation.
void leg_role_return() {
	role_bench();
	const uint32_t attached = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	const uint32_t first = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	const uint32_t away = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	const uint32_t again = slot_generation(0);
	check("ROLE-RETURN", {static_cast<uint8_t>(first), static_cast<uint8_t>(away), static_cast<uint8_t>(again)},
	      {static_cast<uint8_t>(attached + 1), 0, static_cast<uint8_t>(attached + 2)});
	role_done();
}

// Auto decides by what is plugged in: a device in a slot keeps the port a host, none makes it the computer's.
void leg_role_auto() {
	role_bench();
	deluge_usb_set_role(DELUGE_USB_ROLE_AUTO);
	Bytes got{static_cast<uint8_t>(deluge_usb_is_host())};
	deluge_host_usb_role_reset();
	deluge_host_usb_endpoint_detach(0);
	connect_routines();
	deluge_usb_set_role(DELUGE_USB_ROLE_AUTO);
	connect_routines();
	got.push_back(static_cast<uint8_t>(deluge_usb_is_host()));
	got.push_back(computer_hears());
	check("ROLE-AUTO", got, {1, 0, 1});
	role_done();
}

// Several changes before the app looks: the last one is the role.
void leg_role_last_wins() {
	role_bench();
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	connect_routines();
	check("ROLE-LAST-WINS", {computer_hears(), static_cast<uint8_t>(slot_generation(0))}, {1, 0});
	role_done();
}

// Setting the role the port is already in changes nothing: the device stays, under the same generation.
void leg_role_same() {
	role_bench();
	const uint32_t attached = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	check("ROLE-SAME", {static_cast<uint8_t>(slot_generation(0))}, {static_cast<uint8_t>(attached + 1)});
	role_done();
}

// Choosing Auto decides again even from the role Auto chose: the board ends the session and runs the window afresh,
// so a device plugged in is found again, under a new generation, each time.
void leg_role_auto_again() {
	role_bench();
	const uint32_t attached = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_AUTO);
	const uint32_t first = slot_generation(0);
	deluge_usb_set_role(DELUGE_USB_ROLE_AUTO);
	check("ROLE-AUTO-AGAIN",
	      {static_cast<uint8_t>(deluge_usb_is_host()), static_cast<uint8_t>(first),
	       static_cast<uint8_t>(slot_generation(0))},
	      {1, static_cast<uint8_t>(attached + 1), static_cast<uint8_t>(attached + 2)});
	role_done();
}

// Every port reads through one call: DIN always; the computer a generation for each connection, the Deluge's two
// ports, no name, gone while the port is a host and new when it comes back; a hosted slot its device.
void leg_endpoints() {
	role_bench();
	const DelugeMidiPort computer = deluge_midi_usb_peripheral_port();
	const DelugeMidiPort slot0 = deluge_midi_usb_host_port(0);
	DelugeMidiEndpoint seen{};
	DelugeMidiEndpoint hosted{};
	DelugeMidiEndpoint din{};
	const bool din_there = deluge_midi_endpoint(DELUGE_MIDI_DIN, &din);
	(void)deluge_midi_endpoint(slot0, &hosted);
	const bool connected = deluge_midi_endpoint(computer, &seen);
	const uint32_t first = seen.generation;
	const std::string cable0{seen.cable_names[0]};
	deluge_host_usb_midi_attach(false);
	const bool gone = deluge_midi_endpoint(computer, &seen);
	deluge_host_usb_midi_attach(true);
	(void)deluge_midi_endpoint(computer, &seen);
	const uint32_t replugged = seen.generation;
	deluge_usb_set_role(DELUGE_USB_ROLE_DEVICES);
	const bool hosting = deluge_midi_endpoint(computer, &seen);
	deluge_usb_set_role(DELUGE_USB_ROLE_COMPUTER);
	(void)deluge_midi_endpoint(computer, &seen);
	DelugeMidiEndpoint past{};
	const bool past_end = deluge_midi_endpoint(deluge_midi_port_count(), &past);
	check("ENDPOINTS",
	      {static_cast<uint8_t>(din_there), din.kind, static_cast<uint8_t>(din.generation), hosted.kind,
	       static_cast<uint8_t>(connected), seen.kind, seen.cables_from_device, seen.cables_to_device,
	       static_cast<uint8_t>(seen.name[0]), static_cast<uint8_t>(gone), static_cast<uint8_t>(replugged - first),
	       static_cast<uint8_t>(hosting), static_cast<uint8_t>(seen.generation - first),
	       static_cast<uint8_t>(cable0 == "Deluge MIDI"), static_cast<uint8_t>(past_end)},
	      {1, DELUGE_MIDI_DIN, 1, DELUGE_MIDI_USB_HOST, 1, DELUGE_MIDI_USB_DEVICE, DELUGE_USB_MIDI_DEVICE_PORTS,
	       DELUGE_USB_MIDI_DEVICE_PORTS, 0, 0, 1, 0, 2, 1, 0});
	role_done();
}

// Unplugged and plugged in again between two routines: a new connection. The SysEx it was sent is abandoned, and the
// next goes out alone.
void leg_computer_replug() {
	fresh();
	deluge_host_midi_out_stall(kUsbPort, true);
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(600));
	deluge_host_usb_midi_attach(false);
	deluge_host_usb_midi_attach(true);
	deluge_host_midi_out_stall(kUsbPort, false);
	playbackHandler.midiRoutine();
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("COMPUTER-REPLUG", flatten(take_usb()), {0x04, 0xF0, 0x01, 0x02, 0x07, 0x03, 0x04, 0xF7});
}

// Output queued for the old connection never reaches the new one.
void leg_computer_queue() {
	fresh();
	deluge_host_midi_out_stall(kUsbPort, true);
	for (int32_t i = 0; i < 20; i++) {
		midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable2, Message::note_on(0, 0x3C, 0x40));
	}
	deluge_host_usb_midi_attach(false);
	deluge_host_usb_midi_attach(true);
	deluge_host_midi_out_stall(kUsbPort, false);
	playbackHandler.midiRoutine();
	deluge_host_out_flush();
	check("COMPUTER-QUEUE", flatten(take_usb()), {});
}

// A write after a replug, before the app has seen it, is refused, for the computer and for a hosted slot alike; once
// the routine accepts the new connection, writes go.
void leg_stale_write() {
	role_bench();
	DelugeUmpPacket note{};
	note.words[0] = 0x20903C40;
	deluge_host_usb_midi_attach(false);
	deluge_host_usb_midi_attach(true);
	const DelugeMidiEndpoint swap = endpoint("MO-SWAP", 1, 1, 0x1209, 0x0e71);
	deluge_host_usb_endpoint_attach(0, &swap);
	const bool computer_stale = deluge_midi_write_ump(kUsbPort, &note, 1, 0);
	const bool hosted_stale = deluge_midi_write_ump(deluge_midi_usb_host_port(0), &note, 1, 0);
	const uint32_t room_stale = deluge_midi_write_room(kUsbPort);
	playbackHandler.midiRoutine();
	const bool computer_new = deluge_midi_write_ump(kUsbPort, &note, 1, 0);
	const bool hosted_new = deluge_midi_write_ump(deluge_midi_usb_host_port(0), &note, 1, 0);
	check("STALE-WRITE",
	      {static_cast<uint8_t>(computer_stale), static_cast<uint8_t>(hosted_stale), static_cast<uint8_t>(room_stale),
	       static_cast<uint8_t>(computer_new), static_cast<uint8_t>(hosted_new)},
	      {0, 0, 0, 1, 1});
	role_done();
}

// A SysEx begun to the computer's port after it went holds no sender: once it is back, a new one goes out whole.
void leg_computer_gone_sysex() {
	fresh();
	deluge_host_usb_midi_attach(false);
	playbackHandler.midiRoutine();
	const Bytes long_sysex = sysex_of(600);
	(void)midiEngine.sendSysex(deluge_midi_usb_peripheral_port(), 0, long_sysex, {});
	drain(3);
	deluge_host_usb_midi_attach(true);
	playbackHandler.midiRoutine();
	(void)take_usb();
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("COMPUTER-GONE-SYSEX", flatten(take_usb()), {0x04, 0xF0, 0x01, 0x02, 0x07, 0x03, 0x04, 0xF7});
}

// Resetting the MIDI devices keeps the computer's connection: what the app sends after it still reaches the computer.
void leg_reset_keeps_connection() {
	fresh();
	deluge::midi::settings::reset_devices();
	midiEngine.send(MIDIDeviceManager::upstreamUSBMIDICable1, Message::note_on(0, 0x3C, 0x40));
	drain(5);
	check("RESET-CONNECTED", flatten(on_cable(take_usb(), 0)), {0x09, 0x90, 0x3C, 0x40});
}

// The computer's third port, "Deluge SysEx", is for tools: nothing is broadcast to it, though it is set to take
// everything (clock on, every zone open).
void leg_sysex_port_broadcast() {
	fresh();
	connect_routines();
	deluge::midi::Device& port = MIDIDeviceManager::upstreamUSBMIDICable3;
	const bool saved = port.settings().send_clock;
	port.settings().send_clock = true;
	midiEngine.sendUsbMidi(Message::note_on(0, 0x3C, 0x40), kMIDIOutputFilterNoMPE);
	midiEngine.sendUsbMidi(Message::control_change(0, 0x07, 0x40), kMIDIOutputFilterNoMPE);
	midiEngine.sendUsbMidi(Message::clock(), kMIDIOutputFilterNoMPE);
	port.settings().send_clock = saved;
	check("SYSEX-PORT-BROADCAST", flatten(on_cable(take_usb(), 2)), {});
}

// Nor are its output zones announced to it.
void leg_sysex_port_announce() {
	fresh();
	deluge::midi::Device& port = MIDIDeviceManager::upstreamUSBMIDICable3;
	const deluge::midi::MpeZones saved = port.expression_config().zones(deluge::midi::Direction::Out);
	deluge::test::set_zones(port, deluge::midi::Direction::Out, 3, 15);
	midiEngine.announce_output_zones(port);
	deluge::test::set_zones(port, deluge::midi::Direction::Out, saved.lower_last_member(), saved.upper_last_member());
	check("SYSEX-PORT-ANNOUNCE", flatten(on_cable(take_usb(), 2)), {});
}

// Its output zones narrow no other port's: the zones the Deluge keeps to on its outputs are those without it.
void leg_sysex_port_recount() {
	fresh();
	connect_routines();
	deluge::midi::Device& port = MIDIDeviceManager::upstreamUSBMIDICable3;
	const deluge::midi::MpeZones saved = port.expression_config().zones(deluge::midi::Direction::Out);
	deluge::test::set_zones(port, deluge::midi::Direction::Out, 0, 15);
	MIDIDeviceManager::recountSmallestMPEZones();
	const uint8_t without = MIDIDeviceManager::lowestLastMemberChannelOfLowerZoneOnConnectedOutput;
	deluge::test::set_zones(port, deluge::midi::Direction::Out, 3, 15);
	MIDIDeviceManager::recountSmallestMPEZones();
	const uint8_t with = MIDIDeviceManager::lowestLastMemberChannelOfLowerZoneOnConnectedOutput;
	deluge::test::set_zones(port, deluge::midi::Direction::Out, saved.lower_last_member(), saved.upper_last_member());
	MIDIDeviceManager::recountSmallestMPEZones();
	check("SYSEX-PORT-RECOUNT", {with}, {without});
}

// The settings applied set a plugged-in unit's output zones on its live group and announce them to it with the RPN 6
// a menu edit sends (`midiEngine.send_rpn` on channel 1, as the menu writer calls it).
void leg_apply_hosted_announce() {
	using deluge::midi::Direction;
	fresh();
	const DelugeMidiEndpoint seam = endpoint("MO-APPLY", 1, 1, 0x1209, 0x0eaa);
	deluge_host_usb_endpoint_attach(0, &seam);
	connect_routines();
	deluge::midi::Device* device = hosted_named("MO-APPLY");
	Bytes got;
	Bytes want;
	if (device != nullptr) {
		{
			const deluge::test::midi_settings::Held held;
			deluge::test::midi_settings::store_lower_members(*device, Direction::Out, 6);
			deluge::midi::settings::apply();
			got = flatten(drain_endpoint(0));
			const deluge::midi::GroupProtocol* live =
			    deluge::test::cable_group(connectedUSBMIDIDevices[0][0].connection, 0);
			got.push_back(live != nullptr ? live->zones(Direction::Out).lower_last_member() : 0xFF);
		}
		(void)drain_endpoint(0); // the store put back
		midiEngine.send_rpn(*device, 0, 6, 6);
		want = flatten(drain_endpoint(0));
		want.push_back(6);
	}
	check("APPLY-HOSTED-ANNOUNCE", got, want.empty() ? Bytes{0xFF} : want);
	deluge_host_usb_endpoint_detach(0);
	connect_routines();
}

// A real LUMI Keys BLOCK is a device the Deluge sends no music to, but its own configuration (zones, colours, scale)
// is still sent to it: the policy drops music and replies, not what the device's driver addresses to it.
void leg_lumi_block_config() {
	fresh();
	const DelugeMidiEndpoint lumi = endpoint("LUMI Keys BLOCK", 1, 1, 0x2af4, 0x0e00);
	deluge_host_usb_endpoint_attach(2, &lumi);
	connect_routines();
	const uint8_t configured = lumi_sysex_count(drain_endpoint(2, 20));
	check("LUMI-BLOCK-CONFIG", {static_cast<uint8_t>(configured > 0)}, {1});
	deluge_host_usb_endpoint_detach(2);
	connect_routines();
}

/// MIDI follow's channel A on channel 0, its feedback to A, and input differentiation as a leg sets them, each put back
/// when it goes out of scope.
class FeedbackSetup {
public:
	FeedbackSetup(deluge::midi::Device* bound, bool differentiating)
	    : saved_{midiEngine.midiFollowChannelType[0]}, saved_feedback_{midiEngine.midiFollowFeedbackChannelType},
	      saved_differentiating_{MIDIDeviceManager::differentiatingInputsByDevice} {
		LearnedMIDI& a = midiEngine.midiFollowChannelType[0];
		a.clear();
		a.channelOrZone = 0;
		a.cable = bound;
		midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
		MIDIDeviceManager::differentiatingInputsByDevice = differentiating;
	}
	FeedbackSetup(const FeedbackSetup&) = delete;
	FeedbackSetup& operator=(const FeedbackSetup&) = delete;
	~FeedbackSetup() {
		midiEngine.midiFollowChannelType[0] = saved_;
		midiEngine.midiFollowFeedbackChannelType = saved_feedback_;
		MIDIDeviceManager::differentiatingInputsByDevice = saved_differentiating_;
	}

private:
	LearnedMIDI saved_;
	MIDIFollowFeedbackChannelType saved_feedback_;
	bool saved_differentiating_;
};

/// The feedback CC the feedback legs send: CC 20 at knob position 0 (value 64), on channel 0.
constexpr uint8_t kFeedbackCc = 20;
const Bytes kFeedbackDin{0xB0, kFeedbackCc, 0x40};
const Bytes kFeedbackUsb{0x0B, 0xB0, kFeedbackCc, 0x40};

// MIDI follow's feedback, its channel bound to the computer's first cable and inputs told apart: it goes to that
// device alone, not to DIN.
void leg_feedback_bound() {
	fresh();
	const FeedbackSetup setup{&MIDIDeviceManager::upstreamUSBMIDICable1, true};
	midiFollow.sendCCForMidiFollowFeedback(kFeedbackCc, 0);
	check("FEEDBACK-BOUND-DIN", take_din(), {});
	const std::vector<Packet> usb = take_usb();
	check("FEEDBACK-BOUND-USB", flatten(on_cable(usb, 0)), kFeedbackUsb);
	Bytes others = flatten(on_cable(usb, 1));
	const Bytes third = flatten(on_cable(usb, 2));
	others.insert(others.end(), third.begin(), third.end());
	check("FEEDBACK-BOUND-OTHER-CABLES", others, {});
}

// MIDI follow's feedback with no device bound (inputs told apart), or bound with inputs not told apart: it goes to
// every device, DIN and the computer alike.
void leg_feedback_unbound() {
	fresh();
	{
		const FeedbackSetup setup{nullptr, true};
		midiFollow.sendCCForMidiFollowFeedback(kFeedbackCc, 0);
		check("FEEDBACK-UNBOUND-DIN", take_din(), kFeedbackDin);
		check("FEEDBACK-UNBOUND-USB", flatten(on_cable(take_usb(), 0)), kFeedbackUsb);
	}
	{
		const FeedbackSetup setup{&MIDIDeviceManager::upstreamUSBMIDICable1, false};
		midiFollow.sendCCForMidiFollowFeedback(kFeedbackCc, 0);
		check("FEEDBACK-UNDIFFERENTIATED-DIN", take_din(), kFeedbackDin);
		check("FEEDBACK-UNDIFFERENTIATED-USB", flatten(on_cable(take_usb(), 0)), kFeedbackUsb);
	}
}

constexpr void (*kLegs[])() = {leg_din_kinds,
                               leg_usb_kinds,
                               leg_din_sysex,
                               leg_usb_sysex,
                               leg_0x7d,
                               leg_clock_after_sysex,
                               leg_din_paused,
                               leg_usb_paused,
                               leg_din_large,
                               leg_sysex_ready,
                               leg_f1f3,
                               leg_din_interleave,
                               leg_busy,
                               leg_detach,
                               leg_pooled_sysex,
                               leg_no_send,
                               leg_hosted_slots,
                               leg_reset_keeps_connection,
                               leg_ports_apart,
                               leg_endpoint_write,
                               leg_endpoint_connect,
                               leg_endpoint_replace,
                               leg_endpoint_sink,
                               leg_endpoint_cables,
                               leg_endpoint_one_cable,
                               leg_endpoint_source,
                               leg_role_computer_devices,
                               leg_role_return,
                               leg_role_auto,
                               leg_role_last_wins,
                               leg_role_same,
                               leg_role_auto_again,
                               leg_endpoints,
                               leg_computer_replug,
                               leg_computer_queue,
                               leg_stale_write,
                               leg_computer_gone_sysex,
                               leg_no_send_ports,
                               leg_lumi_once,
                               leg_ports_broadcast,
                               leg_port_clock_off,
                               leg_sysex_port_broadcast,
                               leg_sysex_port_announce,
                               leg_sysex_port_recount,
                               leg_lumi_block_config,
                               leg_apply_hosted_announce,
                               leg_feedback_bound,
                               leg_feedback_unbound};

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
			deluge_host_midi_out_stall(DELUGE_MIDI_DIN, false);
			deluge_host_midi_out_stall(kUsbPort, false);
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

void deluge_scenario_midi_output_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Attach;
	g_step_done = false;
	g_summary_printed = false;
	g_report.reset();
	g_ticks = 0;
	g_leg = 0;
}

bool deluge_scenario_midi_output_complete(void) {
	return g_summary_printed;
}

void deluge_scenario_midi_output_dispatch_step(void) {
	if (g_summary_printed) {
		return;
	}
	g_step_done = false;
	run_tick();
	g_step_done = true;
}

bool deluge_scenario_midi_output_step_done(void) {
	return g_step_done;
}

int32_t deluge_scenario_midi_output_failures(void) {
	return g_report.failures();
}

} // extern "C"
