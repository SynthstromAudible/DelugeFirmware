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
#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"
#include "midi/message.h"
#include "playback/playback_handler.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// See staging_release_scenario.cpp: the app's printf alias has no provider in this harness.
#ifdef printf
#undef printf
#endif

extern "C" uint32_t deluge_host_midi_out_take(uint8_t* dst, uint32_t cap);
extern "C" void deluge_host_out_flush();

DELUGE_SCENARIO_DECLARE(midi_output);

namespace {

#include "../../fixtures/midi/midi_output_recording.inc"

using Bytes = std::vector<uint8_t>;
using Packet = std::array<uint8_t, 4>;
using deluge::midi::Message;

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

std::vector<Packet> on_cable(const std::vector<Packet>& packets, uint8_t cable) {
	std::vector<Packet> out;
	std::ranges::copy_if(packets, std::back_inserter(out), [cable](const Packet& p) { return (p[0] >> 4) == cable; });
	return out;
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

void send_sysex(MIDICable& cable, const Bytes& sysex) {
	cable.sendSysex(sysex.data(), static_cast<int32_t>(sysex.size()));
}

/// Starts a leg from silence: USB attached, nothing stalled, thru off, nothing queued or kept.
void fresh() {
	deluge_host_usb_midi_attach(true);
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, false);
	deluge_host_midi_out_stall(kUsbPort, false);
	for (MIDICable* cable : {static_cast<MIDICable*>(&MIDIDeviceManager::dinMIDIPorts),
	                         static_cast<MIDICable*>(&MIDIDeviceManager::upstreamUSBMIDICable1),
	                         static_cast<MIDICable*>(&MIDIDeviceManager::upstreamUSBMIDICable2),
	                         static_cast<MIDICable*>(&MIDIDeviceManager::upstreamUSBMIDICable3)}) {
		cable->protocol.set_reply_id(deluge::midi::SysexId::Deluge);
	}
	(void)take_din();
	(void)take_usb();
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

MIDICable* const kUsbCables[] = {&MIDIDeviceManager::upstreamUSBMIDICable1, &MIDIDeviceManager::upstreamUSBMIDICable2,
                                 &MIDIDeviceManager::upstreamUSBMIDICable3};

void leg_din_kinds() {
	fresh();
	for (const Message& m : every_kind()) {
		MIDIDeviceManager::dinMIDIPorts.sendMessage(m);
	}
	record("DIN-KINDS", take_din(), take_usb());
}

void leg_usb_kinds() {
	fresh();
	for (MIDICable* cable : kUsbCables) {
		for (const Message& m : every_kind()) {
			cable->sendMessage(m);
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
	MIDIDeviceManager::upstreamUSBMIDICable1.protocol.set_reply_id(deluge::midi::SysexId::Developer);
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
	MIDIDeviceManager::upstreamUSBMIDICable1.protocol.set_reply_id(deluge::midi::SysexId::Deluge);
}

void leg_clock_after_sysex() {
	fresh();
	send_sysex(MIDIDeviceManager::dinMIDIPorts, sysex_of(300));
	MIDIDeviceManager::dinMIDIPorts.sendMessage(Message::clock());
	record("CLOCK-AFTER-SYSEX", take_din(), take_usb());
}

// Fix 1: a DIN SysEx that does not fit was refused and lost; it waits and goes whole.
void leg_din_paused() {
	fresh();
	deluge_host_midi_out_stall(DELUGE_MIDI_DIN, true);
	for (int32_t i = 0; i < 250; i++) {
		MIDIDeviceManager::dinMIDIPorts.sendMessage(Message::note_on(0, 0x3C, 0x40));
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
		MIDIDeviceManager::upstreamUSBMIDICable1.sendMessage(Message::note_on(0, 0x3C, 0x40));
	}
	const Bytes sysex = sysex_of(600);
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable2, sysex);
	deluge_host_midi_out_stall(kUsbPort, false);
	drain(20);
	check("USB-PAUSED", sysex_bytes(on_cable(take_usb(), 1)), sysex);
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
	MIDIDeviceManager::upstreamUSBMIDICable1.sendMessage(Message::from_status(0xF1, 0x23, 0));
	MIDIDeviceManager::upstreamUSBMIDICable1.sendMessage(Message::from_status(0xF3, 0x05, 0));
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
	MIDIDeviceManager::dinMIDIPorts.sendMessage(Message::clock());
	MIDIDeviceManager::dinMIDIPorts.sendMessage(Message::note_on(0, 0x3C, 0x40));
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
		MIDIDeviceManager::upstreamUSBMIDICable2.sendMessage(Message::note_on(0, 0x3C, 0x40));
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
		MIDIDeviceManager::upstreamUSBMIDICable2.sendMessage(Message::note_on(0, 0x3C, 0x40));
	}
	send_sysex(MIDIDeviceManager::upstreamUSBMIDICable1, sysex_of(600));
	MIDIDeviceManager::upstreamUSBMIDICable1.sendMessage(Message::note_on(0, 0x3C, 0x40));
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
MIDICableUSBHosted g_pooled;

// Any route's SysEx gets a sender, not only the shipped cables': a device on cable 3 sends one whole; a detach in the
// middle of the next abandons it, and after the replug a new one goes out alone.
void leg_pooled_sysex() {
	fresh();
	g_pooled.routes.clear();
	(void)g_pooled.routes.add({.port = kUsbPort, .group = 3, .may_send = true});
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
	g_pooled.routes.clear();
	(void)g_pooled.routes.add({.port = kUsbPort, .group = 4, .may_send = false});
	g_pooled.sendMessage(Message::note_on(0, 0x3C, 0x40));
	send_sysex(g_pooled, {0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7});
	drain(5);
	check("NO-SEND", flatten(take_usb()), {0x44, 0xF0, 0x01, 0x02, 0x47, 0x03, 0x04, 0xF7});
	g_pooled.routes.clear();
}

constexpr void (*kLegs[])() = {leg_din_kinds,         leg_usb_kinds,  leg_din_sysex,  leg_usb_sysex,    leg_0x7d,
                               leg_clock_after_sysex, leg_din_paused, leg_usb_paused, leg_din_large,    leg_f1f3,
                               leg_din_interleave,    leg_busy,       leg_detach,     leg_pooled_sysex, leg_no_send};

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
