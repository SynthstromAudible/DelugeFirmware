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

#include "control/midi_dispatch.h"

#include <array>

namespace deluge::control {
namespace {

using midi::Kind;
using project::GlobalCommand;

/// The CC a sequencer sends for all notes off.
constexpr uint8_t kAllNotesOffCc = 123;
/// The first channel-mode CC: from here up a CC is not a control.
constexpr uint8_t kFirstChannelModeCc = 120;
/// The number a note-off for all notes carries.
constexpr int32_t kAllNotes = -32768;

/// The momentary commands, in the order a release looks for the one it lets go.
constexpr std::array kMomentary{GlobalCommand::TRANSPOSE, GlobalCommand::FILL, GlobalCommand::SHIFT};

/// @p arrival's control of @p kind numbered @p number.
Control control_of(const Arrival& arrival, ControlKind kind, int32_t number) {
	return Control{.kind = kind, .channel = arrival.message.channel, .zone = arrival.zone, .number = number};
}

/// Press every target @p control hits.
/// @return Whether it hit any.
bool press(const Control& control, const Lookup& lookup, Receivers& receivers) {
	bool hit_any = false;
	lookup.visit(control, [&](const Target& target) {
		hit_any = true;
		if (const auto* command = std::get_if<project::CommandBindingTarget>(&target)) {
			receivers.command(command->command, Edge::Press, control);
		}
		else {
			receivers.mapping(target, Edge::Press);
		}
	});
	return hit_any;
}

/// Let go what @p control hits: the first momentary command it hits, and every mapping (as each is found).
/// @return Whether a momentary command or a mapping took the release.
bool release(const Control& control, const Lookup& lookup, Receivers& receivers) {
	bool claimed = false;
	std::array<bool, kMomentary.size()> momentary{};
	lookup.visit(control, [&](const Target& target) {
		if (const auto* command = std::get_if<project::CommandBindingTarget>(&target)) {
			for (size_t i = 0; i < kMomentary.size(); i++) {
				if (command->command == kMomentary[i]) {
					momentary[i] = true;
				}
			}
		}
		else {
			claimed = true;
			receivers.mapping(target, Edge::Release);
		}
	});
	for (size_t i = 0; i < kMomentary.size(); i++) {
		if (momentary[i]) {
			receivers.command(kMomentary[i], Edge::Release, control);
			return true;
		}
	}
	return claimed;
}

/// A note-on: learn, then what it hits, then follow and the outputs.
void note_on(const Arrival& arrival, const Lookup& lookup, Receivers& receivers) {
	if (receivers.learn(arrival)) {
		return;
	}
	if (press(control_of(arrival, ControlKind::Note, arrival.message.data1), lookup, receivers)) {
		return;
	}
	receivers.follow(arrival);
	receivers.outputs(arrival, true);
}

/// A note-off (or all notes off, numbered kAllNotes): what it lets go, then follow and the outputs.
void note_off(const Arrival& arrival, int32_t number, const Lookup& lookup, Receivers& receivers) {
	if (release(control_of(arrival, ControlKind::Note, number), lookup, receivers)) {
		return;
	}
	receivers.follow(arrival);
	receivers.outputs(arrival, true);
}

/// A control change below the channel-mode CCs.
void control_change(const Arrival& arrival, const Lookup& lookup, Receivers& receivers) {
	const bool member = arrival.role == ChannelRole::ZoneMember;
	if (member) {
		receivers.expression(arrival);
	}
	else {
		if (receivers.learn(arrival)) {
			return;
		}
		const Control control = control_of(arrival, ControlKind::Cc, arrival.message.data1);
		const bool claimed =
		    arrival.message.data2 > 0 ? press(control, lookup, receivers) : release(control, lookup, receivers);
		if (claimed) {
			return;
		}
	}
	receivers.follow(arrival);
	receivers.song_knobs(arrival);
	receivers.outputs(arrival, !member);
}

} // namespace

void dispatch(const Arrival& arrival, const Lookup& lookup, Receivers& receivers) {
	const midi::Message& message = arrival.message;
	const bool member = arrival.role == ChannelRole::ZoneMember;
	switch (message.kind) {
	case Kind::NoteOn:
		if (message.data2 != 0) {
			note_on(arrival, lookup, receivers);
		}
		else {
			note_off(arrival, message.data1, lookup, receivers);
		}
		return;
	case Kind::NoteOff:
		note_off(arrival, message.data1, lookup, receivers);
		return;
	case Kind::ControlChange:
		if (message.data1 == kAllNotesOffCc) {
			if (message.data2 == 0) {
				note_off(arrival, kAllNotes, lookup, receivers);
			}
		}
		else if (message.data1 < kFirstChannelModeCc) {
			control_change(arrival, lookup, receivers);
		}
		return;
	case Kind::ProgramChange:
		if (!receivers.learn(arrival)) {
			(void)press(control_of(arrival, ControlKind::ProgramChange, message.data1), lookup, receivers);
		}
		return;
	case Kind::PitchBend:
		if (member) {
			receivers.expression(arrival);
		}
		else if (receivers.learn(arrival)) {
			return;
		}
		receivers.follow(arrival);
		receivers.outputs(arrival, !member);
		return;
	case Kind::ChannelAftertouch:
		if (member) {
			receivers.expression(arrival);
		}
		receivers.follow(arrival);
		receivers.outputs(arrival, true);
		return;
	case Kind::PolyAftertouch:
		receivers.follow(arrival);
		receivers.outputs(arrival, true);
		return;
	default:
		return;
	}
}

} // namespace deluge::control
