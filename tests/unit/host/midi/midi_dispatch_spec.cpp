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

#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_settings.h"
#include "unit/host/midi/recording_receivers.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.midi.wire;
import deluge.host.midi.control;

using namespace deluge::host::midi::control;
using deluge::host::midi::control::test::RecordingReceivers;
using deluge::host::midi::control::test::TableLookup;
using deluge::midi::Message;
using deluge::project::GlobalCommand;

namespace {

constexpr uint8_t kChannel = 3;
constexpr uint8_t kMember = 2;
constexpr uint8_t kLowerZone = 16;
constexpr uint8_t kNote = 60;
constexpr uint8_t kCc = 20;

Arrival plain(Message message) {
	return Arrival{.message = message, .role = ChannelRole::Plain, .zone = std::nullopt};
}

Arrival member(Message message) {
	return Arrival{.message = message, .role = ChannelRole::ZoneMember, .zone = kLowerZone};
}

Control control(ControlKind kind, uint8_t channel, int32_t number, std::optional<uint8_t> zone = std::nullopt) {
	return Control{.kind = kind, .channel = channel, .zone = zone, .number = number};
}

Target command(GlobalCommand c) {
	return deluge::project::CommandBindingTarget{.command = c};
}

Target section(uint8_t s) {
	return deluge::project::SectionLaunchTarget{.section = s};
}

/// The calls one arrival makes, with @p rows as the lookup's table.
std::vector<std::string> calls(const Arrival& arrival, std::vector<std::pair<Control, Target>> rows = {},
                               bool learn_takes = false) {
	TableLookup lookup;
	lookup.rows = std::move(rows);
	RecordingReceivers receivers;
	receivers.learn_takes = learn_takes;
	dispatch(arrival, lookup, receivers);
	return receivers.calls;
}

using Calls = std::vector<std::string>;

/// The scope each lookup visit asked for while one arrival was dispatched.
Calls scopes(const Arrival& arrival) {
	TableLookup lookup;
	RecordingReceivers receivers;
	dispatch(arrival, lookup, receivers);
	Calls named;
	for (const CommandScope scope : lookup.scopes) {
		named.emplace_back(scope == CommandScope::All ? "all" : "momentary");
	}
	return named;
}

} // namespace

// clang-format off
describe midi_dispatch("the MIDI dispatcher", ${
	const Control note = control(ControlKind::Note, kChannel, kNote);
	const Control cc = control(ControlKind::Cc, kChannel, kCc);

	it("a note-on taken by learn reaches nothing else", _ {
		expect(calls(plain(Message::note_on(kChannel, kNote, 100)), {}, true)).to_equal(Calls{"learn"});
	});

	it("a note-on hitting a command claims it before follow", _ {
		expect(calls(plain(Message::note_on(kChannel, kNote, 100)),
		             {{note, command(GlobalCommand::PLAY)}, {note, command(GlobalCommand::RECORD)}, {note, section(2)}}))
		    .to_equal(Calls{"learn", "command PLAY press", "command RECORD press", "mapping section 2 press"});
	});

	it("a note-on hitting nothing goes to follow, then the outputs", _ {
		expect(calls(plain(Message::note_on(kChannel, kNote, 100)))).to_equal(Calls{"learn", "follow", "outputs knobs"});
	});

	it("a member's note carries its zone to the lookup", _ {
		const Control zoned = control(ControlKind::Note, kMember, kNote, kLowerZone);
		expect(calls(member(Message::note_on(kMember, kNote, 100)), {{zoned, command(GlobalCommand::PLAY)}}))
		    .to_equal(Calls{"learn", "command PLAY press"});
	});

	it("a note-off releases every momentary command it hits", _ {
		const Calls released{"command TRANSPOSE release", "command FILL release", "command SHIFT release"};
		const std::vector<std::pair<Control, Target>> rows{{note, command(GlobalCommand::TRANSPOSE)},
		                                                  {note, command(GlobalCommand::FILL)},
		                                                  {note, command(GlobalCommand::SHIFT)}};
		expect(calls(plain(Message::note_off(kChannel, kNote, 64)), rows)).to_equal(released);
		expect(calls(plain(Message::note_on(kChannel, kNote, 0)), rows)).to_equal(released, "a note-on at velocity 0");
		expect(calls(plain(Message::note_off(kChannel, kNote, 64)),
		             {{note, command(GlobalCommand::SHIFT)}, {note, command(GlobalCommand::FILL)}}))
		    .to_equal(Calls{"command SHIFT release", "command FILL release"}, "in the order the lookup finds them");
	});

	it("asks the lookup about the momentary commands alone for a note-off, and every command otherwise", _ {
		expect(scopes(plain(Message::note_off(kChannel, kNote, 64)))).to_equal(Calls{"momentary"});
		expect(scopes(plain(Message::control_change(kChannel, kCc, 0)))).to_equal(Calls{"all"}, "a CC at 0");
		expect(scopes(plain(Message::note_on(kChannel, kNote, 100)))).to_equal(Calls{"all"}, "a note-on");
	});

	it("a note-off hitting PLAY passes through to follow and the outputs", _ {
		expect(calls(plain(Message::note_off(kChannel, kNote, 64)), {{note, command(GlobalCommand::PLAY)}}))
		    .to_equal(Calls{"follow", "outputs knobs"});
	});

	it("a note-off hitting a section is claimed by its release", _ {
		expect(calls(plain(Message::note_off(kChannel, kNote, 64)), {{note, section(2)}}))
		    .to_equal(Calls{"mapping section 2 release"});
	});

	it("a CC above 0 presses what it hits and is claimed", _ {
		expect(calls(plain(Message::control_change(kChannel, kCc, 100)), {{cc, command(GlobalCommand::FILL)}}))
		    .to_equal(Calls{"learn", "command FILL press"});
	});

	it("a CC at 0 releases the momentary command it hits", _ {
		expect(calls(plain(Message::control_change(kChannel, kCc, 0)), {{cc, command(GlobalCommand::FILL)}}))
		    .to_equal(Calls{"learn", "command FILL release"});
	});

	it("a CC at 0 hitting any command is claimed", _ {
		expect(calls(plain(Message::control_change(kChannel, kCc, 0)), {{cc, command(GlobalCommand::TAP)}}))
		    .to_equal(Calls{"learn"});
	});

	it("a CC taken by learn reaches nothing else", _ {
		expect(calls(plain(Message::control_change(kChannel, kCc, 100)), {}, true)).to_equal(Calls{"learn"});
	});

	it("a member CC skips learn and commands and keeps knobs from acting", _ {
		const Control zoned = control(ControlKind::Cc, kMember, kCc, kLowerZone);
		expect(calls(member(Message::control_change(kMember, kCc, 100)), {{zoned, command(GlobalCommand::FILL)}}))
		    .to_equal(Calls{"expression", "follow", "song knobs", "outputs"});
	});

	it("all-notes-off is a note-off on number -32768", _ {
		const Control all = control(ControlKind::Note, kChannel, -32768);
		expect(calls(plain(Message::control_change(kChannel, 123, 0)), {{all, command(GlobalCommand::TRANSPOSE)}}))
		    .to_equal(Calls{"command TRANSPOSE release"});
		expect(calls(plain(Message::control_change(kChannel, 123, 0)))).to_equal(Calls{"follow", "outputs knobs"});
		expect(calls(plain(Message::control_change(kChannel, 123, 1)))).to_equal(Calls{}, "CC 123 not at 0");
	});

	it("CC 121 reaches nothing", _ {
		expect(calls(plain(Message::control_change(kChannel, 121, 0)))).to_equal(Calls{});
	});

	it("a program change reaches only learn and its hits", _ {
		const Control pc = control(ControlKind::ProgramChange, kChannel, 5);
		expect(calls(plain(Message::program_change(kChannel, 5)), {{pc, command(GlobalCommand::NEXT_SONG)}}))
		    .to_equal(Calls{"learn", "command NEXT_SONG press"});
		expect(calls(plain(Message::program_change(kChannel, 5)))).to_equal(Calls{"learn"}, "with no hit");
	});

	it("a pitch bend on a member is expression and reaches follow and the outputs without knobs", _ {
		expect(calls(member(Message::pitch_bend(kMember, 9000)))).to_equal(Calls{"expression", "follow", "outputs"});
		expect(calls(plain(Message::pitch_bend(kChannel, 9000))))
		    .to_equal(Calls{"learn", "follow", "outputs knobs"}, "on a plain channel");
		expect(calls(plain(Message::pitch_bend(kChannel, 9000)), {}, true)).to_equal(Calls{"learn"}, "taken by learn");
	});

	it("channel aftertouch on a member is expression; poly aftertouch never is", _ {
		expect(calls(member(Message::channel_aftertouch(kMember, 50))))
		    .to_equal(Calls{"expression", "follow", "outputs knobs"});
		expect(calls(member(Message::poly_aftertouch(kMember, kNote, 50))))
		    .to_equal(Calls{"follow", "outputs knobs"}, "poly");
	});

	it("a system message reaches nothing", _ {
		expect(calls(plain(Message::clock()))).to_equal(Calls{});
	});
});
// clang-format on

CPPSPEC_SPEC(midi_dispatch)
