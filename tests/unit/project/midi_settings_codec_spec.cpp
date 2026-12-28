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

#include "project/clean_header.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/param_address.h"
#include "serialization/parse_json.h"
#include "serialization/schema/report.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/midi_settings_printer.h"
#include "support/printers/optional_printer.h"
#include "support/printers/schema_report_printer.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;
using deluge::serialization::parse_json;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {

/// The JSON of @p node, as written, without the final newline.
std::string json_of(const Value* node) {
	if (node == nullptr) {
		return "(absent)";
	}
	std::string text = write_json(*node);
	while (!text.empty() && text.back() == '\n') {
		text.pop_back();
	}
	return text;
}

/// @p text as json_of writes it.
std::string json(std::string_view text) {
	const auto parsed = parse_json(text);
	return parsed ? json_of(&*parsed) : std::string{"(not JSON)"};
}

/// The header a document of @p kind written by @p firmware holds, at this firmware's schema revision.
std::string header(std::string_view kind, std::string_view firmware) {
	return json(R"({"kind": ")" + std::string{kind} + R"(", "schema": )" + std::to_string(kSchemaRevision)
	            + R"(, "firmware": ")" + std::string{firmware} + R"("})");
}

/// @p doc through JSON text.
Value through_text(const Value& doc) {
	return *parse_json(write_json(doc));
}

/// A device's settings away from their defaults.
MidiDeviceSettings device_fixture() {
	return {.device = MidiUsbUpstream{.port = 3},
	        .connection = {.send_clock = false, .velocity_to_level = 100},
	        .zones = {.in = {.lower_members = 7}},
	        .mappings = {"Learned"}};
}

/// A mappings file of two bindings.
MidiMappings mappings_fixture() {
	MidiMappings mappings;
	mappings.bindings = {
	    {.control = MidiControl{.type = MidiControlType::ProgramChange, .channel = 9, .number = std::nullopt},
		 .target = CommandBindingTarget{GlobalCommand::NEXT_SONG}},
	    {.control = MidiControl{.type = MidiControlType::Cc, .channel = kFollowChannel, .number = 71},
		 .target = ParamBindingTarget{.param = engine_target(4), .scope = ParamScope::Global}}};
	return mappings;
}

/// MIDI follow's settings away from their defaults.
MidiFollowSettings follow_fixture() {
	MidiFollowSettings follow;
	follow.channels[1] = FollowChannel{.channel_or_zone = kLowerZoneChannel, .device = std::nullopt};
	follow.kit_root_note = 60;
	follow.legacy_notice_shown = true;
	follow.mappings = {"Mine"};
	return follow;
}

/// The first half of @p text: a file cut short mid-write.
std::string_view first_half(std::string_view text) {
	return text.substr(0, text.size() / 2);
}

} // namespace

// clang-format off
describe midi_settings_codec("the MIDI settings as clean documents", ${
	it("writes each settings document with its kind in the deluge header", _ {
		const Value follow = encode_midi_follow(MidiFollowSettings{}, "2.0.0-test");
		expect(json_of(follow.find("deluge")))
		    .to_equal(header("midiFollow", "2.0.0-test"));
		expect(json_of(follow.find("midiFollow"))).not_().to_equal(std::string{"(absent)"});
		expect(json_of(encode_midi_device(MidiDeviceSettings{}, "x").find("deluge")))
		    .to_equal(header("midiDevice", "x"));
		expect(json_of(encode_midi_mappings(MidiMappings{}, "x").find("deluge")))
		    .to_equal(header("midiMappings", "x"));
	});

	it("refuses a document of another kind, and one with no header", _ {
		const auto other = decode_midi_device(encode_midi_mappings(MidiMappings{}, "x"));
		expect(other).not_().to_have_value();
		expect(other.has_value() ? sch::LoadError::Kind::WrongType : other.error().kind)
		    .to_equal(sch::LoadError::Kind::WrongKind);
		const auto bare = decode_midi_follow(*parse_json(R"({"midiFollow": {}})"));
		expect(bare.has_value() ? sch::LoadError::Kind::WrongType : bare.error().kind)
		    .to_equal(sch::LoadError::Kind::NotADocument);
	});

	it("drops a stack entry that is no file name", _ {
		MidiFollowSettings follow;
		follow.mappings = {"Mine", "../Settings", "a/b", "c\\d", "e:f", "", ".", "Bad?", "Learned DIN"};
		const auto f = decode_midi_follow(through_text(encode_midi_follow(follow, "x")));
		expect(f.has_value() ? f->value.mappings : std::vector<std::string>{})
		    .to_equal(std::vector<std::string>{"Mine", "Learned DIN"});
		MidiDeviceSettings device{.device = MidiDin{}};
		device.mappings = {"Ok", "x/../y"};
		const auto d = decode_midi_device(through_text(encode_midi_device(device, "x")));
		expect(d.has_value() ? d->value.mappings : std::vector<std::string>{}).to_equal(std::vector<std::string>{"Ok"});
	});

	it("notes a document of another schema revision, and reads it", _ {
		const auto back = decode_midi_mappings(*parse_json(
		    R"({"deluge": {"kind": "midiMappings", "schema": 3, "firmware": "x"}, "midiMappings": {"bindings": []}})"));
		expect(back).to_have_value();
		expect(back.has_value() ? back->report.notes.size() : std::size_t{99}).to_equal(std::size_t{1});
	});

	it("keeps keys a newer firmware wrote, through a round trip", _ {
		const auto back = decode_midi_device(*parse_json(R"({"deluge": )" + header("midiDevice", "x") + R"(,
		    "midiDevice": {"device": {"kind": "din"}, "ciProfile": {"x": 1}}})"));
		expect(back).to_have_value();
		const Value again = encode_midi_device(back.has_value() ? back->value : MidiDeviceSettings{}, "x");
		const Value* body = again.find("midiDevice");
		expect(json_of(body != nullptr ? body->find("ciProfile") : nullptr)).to_equal(json(R"({"x": 1})"));
	});

	it("round-trips each document through JSON", _ {
		const MidiDeviceSettings device{.device = MidiUsbUpstream{.port = 3},
		                                .connection = {.send_clock = false, .velocity_to_level = 100},
		                                .zones = {.in = {.lower_members = 7}},
		                                .mappings = {"Learned"}};
		const auto d = decode_midi_device(through_text(encode_midi_device(device, "x")));
		expect(d.has_value() ? d->value : MidiDeviceSettings{}).to_equal(device);

		MidiMappings mappings;
		mappings.bindings = {
		    {.control = MidiControl{.type = MidiControlType::ProgramChange, .channel = 9, .number = std::nullopt},
		     .target = CommandBindingTarget{GlobalCommand::NEXT_SONG}},
		    {.control = MidiControl{.type = MidiControlType::Cc, .channel = kFollowChannel, .number = 71},
		     .target = ParamBindingTarget{.param = engine_target(4), .scope = ParamScope::Global}}};
		const auto m = decode_midi_mappings(through_text(encode_midi_mappings(mappings, "x")));
		expect(m.has_value() ? m->value : MidiMappings{}).to_equal(mappings);

		MidiFollowSettings follow;
		follow.channels[1] = FollowChannel{.channel_or_zone = kLowerZoneChannel, .device = std::nullopt};
		follow.kit_root_note = 60;
		follow.legacy_notice_shown = true;
		const auto f = decode_midi_follow(through_text(encode_midi_follow(follow, "x")));
		expect(f.has_value() ? f->value : MidiFollowSettings{}).to_equal(follow);
	});
	it("writes each MIDI settings document's text as write_json of its tree does", _ {
		expect(encode_midi_device_json(device_fixture(), "x")).to_equal(write_json(encode_midi_device(device_fixture(), "x")));
		expect(encode_midi_mappings_json(mappings_fixture(), "x"))
		    .to_equal(write_json(encode_midi_mappings(mappings_fixture(), "x")));
		expect(encode_midi_follow_json(follow_fixture(), "x")).to_equal(write_json(encode_midi_follow(follow_fixture(), "x")));
	});

	it("reads each MIDI settings text as the tree decode does", _ {
		const std::string device = encode_midi_device_json(device_fixture(), "x");
		const auto d = decode_midi_device_json(device);
		expect(d).to_have_value();
		expect(d.has_value() ? d->value : MidiDeviceSettings{}).to_equal(decode_midi_device(*parse_json(device))->value);
		const std::string mappings = encode_midi_mappings_json(mappings_fixture(), "x");
		const auto m = decode_midi_mappings_json(mappings);
		expect(m.has_value() ? m->value : MidiMappings{}).to_equal(mappings_fixture());
		const std::string follow = encode_midi_follow_json(follow_fixture(), "x");
		const auto f = decode_midi_follow_json(follow);
		expect(f.has_value() ? f->value : MidiFollowSettings{}).to_equal(follow_fixture());
		const auto other = decode_midi_follow_json(R"({"deluge": {"kind": "midiFollow", "schema": 3, "firmware": "x"}, "midiFollow": {"mappings": ["a/b", "Ok"]}})");
		expect(other.has_value() ? other->value.mappings : std::vector<std::string>{}).to_equal(std::vector<std::string>{"Ok"});
		expect(other.has_value() ? other->report.notes.size() : std::size_t{99}).to_equal(std::size_t{1});
	});

	it("reads a truncated MIDI settings text as Malformed", _ {
		// The error's kind, or none when the text decoded.
		const auto kind_of = [](const auto& loaded) -> std::optional<sch::LoadError::Kind> {
			return loaded.has_value() ? std::nullopt : std::optional{loaded.error().kind};
		};
		expect(kind_of(decode_midi_device_json(first_half(encode_midi_device_json(device_fixture(), "x")))))
		    .to_equal(std::optional{sch::LoadError::Kind::Malformed});
		expect(kind_of(decode_midi_mappings_json(first_half(encode_midi_mappings_json(mappings_fixture(), "x")))))
		    .to_equal(std::optional{sch::LoadError::Kind::Malformed});
		expect(kind_of(decode_midi_follow_json(first_half(encode_midi_follow_json(follow_fixture(), "x")))))
		    .to_equal(std::optional{sch::LoadError::Kind::Malformed});
	});
});
// clang-format on

CPPSPEC_SPEC(midi_settings_codec)
