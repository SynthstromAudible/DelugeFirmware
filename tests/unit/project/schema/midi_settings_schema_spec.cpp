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

#include "plugin/types/param.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/param_address.h"
#include "project/schema/midi_settings_schema.h"
#include "serialization/parse_json.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/midi_settings_printer.h"
#include "support/printers/schema_report_printer.h"

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parse_json;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {

/// @p value through JSON text and back.
template <typename T>
auto json_round_trip(const sch::Schema<T>& schema, const T& value) {
	return sch::decode(schema, *parse_json(write_json(sch::encode(schema, value))));
}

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

MidiBinding cc(uint8_t channel, std::optional<uint8_t> number, BindingTarget target) {
	return {.control = MidiControl{.type = MidiControlType::Cc, .channel = channel, .number = number},
	        .target = std::move(target)};
}

const ParamBindingTarget kCutoff{.param = ParamTarget{ParamSpace::ENGINE, deluge::plugin::ParamId{17}},
                                 .scope = ParamScope::Sound};

} // namespace

// clang-format off
describe midi_settings_schema("the MIDI settings documents' schemas", ${
	it("round-trips a device's settings, its name exactly as written", _ {
		const MidiDeviceSettings s{
		    .device = MidiUsbDownstream{.name = "SQ-1: \"A/B\" Ünit", .vendor_id = 0x1c75, .product_id = 0x0288, .port = 2},
		    .connection = {.send_clock = false, .receive_clock = true, .thru = true, .relative = true, .velocity_to_level = 64},
		    .zones = {.in = {.lower_members = 15}, .out = {.upper_members = 3}},
		    .mappings = {"Launch Control XL", "Learned"}};
		const auto back = json_round_trip(kMidiDeviceSettingsSchema, s);
		expect(back).to_have_value();
		expect(back.has_value() ? back->value : MidiDeviceSettings{}).to_equal(s);
		expect(back.has_value() ? back->report.notes.size() : std::size_t{99}).to_equal(std::size_t{0});
	});

	it("writes a binding's channel as a number or a word", _ {
		MidiMappings m;
		m.bindings = {cc(0, 74, kCutoff),
		              {.control = MidiControl{.type = MidiControlType::Note, .channel = kLowerZoneChannel, .number = 60},
		               .target = kCutoff},
		              cc(kFollowChannel, 74, kCutoff)};
		const Value written = sch::encode(kMidiMappingsSchema, m);
		const auto channel = [&](std::size_t i) {
			return json_of(written.find("bindings")->items()[i].find("control")->find("channel"));
		};
		expect(channel(0)).to_equal(std::string{"1"});
		expect(channel(1)).to_equal(std::string{"\"lowerZone\""});
		expect(channel(2)).to_equal(std::string{"\"follow\""});
		const auto back = json_round_trip(kMidiMappingsSchema, m);
		expect(back.has_value() ? back->value : MidiMappings{}).to_equal(m);
	});

	it("clamps a channel outside 1 to 16 and notes a word a field does not take, and loads", _ {
		const auto mappings = sch::decode(kMidiMappingsSchema, *parse_json(R"({"bindings": [
		    {"control": {"type": "cc", "channel": 17, "number": 74},
		     "target": {"kind": "command", "command": "play"}}]})"));
		expect(mappings).to_have_value();
		expect(mappings.has_value() ? mappings->report.notes.size() : std::size_t{99}).to_equal(std::size_t{1});
		expect(mappings.has_value() ? mappings->value.bindings[0].control->channel : uint8_t{99}).to_equal(uint8_t{15});

		// A follow channel is a channel or a zone; "follow" names no channel there
		const auto follow =
		    sch::decode(kMidiFollowSchema, *parse_json(R"({"channels": {"a": {"channel": "follow", "device": null}}})"));
		expect(follow).to_have_value();
		expect(follow.has_value() ? follow->report.notes.size() : std::size_t{99}).to_equal(std::size_t{1});
		expect(follow.has_value() ? follow->value.channels[0] : std::nullopt)
		    .to_equal(std::optional<FollowChannel>{FollowChannel{}});
	});

	it("round-trips an unbound binding, a command and a whole-channel control", _ {
		MidiMappings m;
		m.bindings = {{.control = std::nullopt, .target = kCutoff},
		              {.control = MidiControl{.type = MidiControlType::Note, .channel = 15, .number = 36},
		               .target = CommandBindingTarget{GlobalCommand::PLAY}},
		              {.control = MidiControl{.type = MidiControlType::Note, .channel = 0, .number = std::nullopt},
		               .target = CommandBindingTarget{GlobalCommand::TRANSPOSE}}};
		const Value written = sch::encode(kMidiMappingsSchema, m);
		expect(json_of(written.find("bindings")->items()[1].find("target")))
		    .to_equal(json(R"({"kind": "command", "command": "play"})"));
		const auto back = json_round_trip(kMidiMappingsSchema, m);
		expect(back).to_have_value();
		expect(back.has_value() ? back->value : MidiMappings{}).to_equal(m);
	});

	it("round-trips every follow channel, set or not, with and without a device", _ {
		MidiFollowSettings f;
		f.channels[0] = FollowChannel{.channel_or_zone = 0, .device = MidiDeviceRef{MidiDin{}}};
		f.channels[18] = FollowChannel{.channel_or_zone = 15, .device = MidiDeviceRef{MidiUsbUpstream{.port = 2}}};
		f.channels[3] = FollowChannel{.channel_or_zone = kUpperZoneChannel, .device = std::nullopt};
		f.kit_root_note = 48;
		f.feedback = {.channel = FollowFeedbackChannel::TrackAndB, .automation = FollowFeedbackAutomation::Medium, .filter = true};
		f.display_param_popup = true;
		f.mappings = {"Converted"};
		f.flash_imported = true;
		const Value written = sch::encode(kMidiFollowSchema, f);
		const Value* channels = written.find("channels");
		expect(json_of(channels != nullptr ? channels->find("a") : nullptr))
		    .to_equal(json(R"({"channel": 1, "device": {"kind": "din"}})"));
		expect(json_of(channels != nullptr ? channels->find("track16") : nullptr))
		    .to_equal(json(R"({"channel": 16, "device": {"kind": "usbUpstream", "port": 2}})"));
		expect(json_of(channels != nullptr ? channels->find("track1") : nullptr))
		    .to_equal(json(R"({"channel": "upperZone", "device": null})"));
		expect(json_of(channels != nullptr ? channels->find("b") : nullptr)).to_equal(std::string{"null"});
		const auto back = json_round_trip(kMidiFollowSchema, f);
		expect(back).to_have_value();
		expect(back.has_value() ? back->value : MidiFollowSettings{}).to_equal(f);
	});

	it("keeps keys a newer firmware wrote in every record but an identity", _ {
		const auto mappings = sch::decode(kMidiMappingsSchema, *parse_json(R"({"bindings": [{
		    "control": {"type": "cc", "channel": 1, "number": 74, "resolution": 14},
		    "target": {"kind": "command", "command": "play"}, "curve": "exp"}]})"));
		expect(mappings).to_have_value();
		const Value m = sch::encode(kMidiMappingsSchema, mappings.has_value() ? mappings->value : MidiMappings{});
		const Value& binding = m.find("bindings")->items()[0];
		expect(json_of(binding.find("curve"))).to_equal(json(R"("exp")"));
		expect(json_of(binding.find("control")->find("resolution"))).to_equal(json("14"));

		const auto device = sch::decode(kMidiDeviceSettingsSchema, *parse_json(R"({"device": {"kind": "din"},
		    "connection": {"thru": true, "mpeBendRange": 48}, "zones": {"in": {"lowerMembers": 3, "bendRange": 2},
		    "out": {}, "fallback": "lower"}})"));
		expect(device).to_have_value();
		const Value d = sch::encode(kMidiDeviceSettingsSchema, device.has_value() ? device->value : MidiDeviceSettings{});
		expect(json_of(d.find("connection")->find("mpeBendRange"))).to_equal(json("48"));
		expect(json_of(d.find("zones")->find("in")->find("bendRange"))).to_equal(json("2"));
		expect(json_of(d.find("zones")->find("fallback"))).to_equal(json(R"("lower")"));

		const auto follow = sch::decode(kMidiFollowSchema, *parse_json(R"({
		    "channels": {"a": {"channel": 1, "device": null, "priority": 2}},
		    "feedback": {"channel": "a", "automation": "low", "filter": false, "rate": 5}})"));
		expect(follow).to_have_value();
		const Value f = sch::encode(kMidiFollowSchema, follow.has_value() ? follow->value : MidiFollowSettings{});
		expect(json_of(f.find("channels")->find("a")->find("priority"))).to_equal(json("2"));
		expect(json_of(f.find("feedback")->find("rate"))).to_equal(json("5"));
	});

	it("drops a binding of an unknown target kind, and unsets a follow channel of an unknown device kind", _ {
		const auto mappings = sch::decode(kMidiMappingsSchema, *parse_json(R"({"bindings": [
		    {"control": {"type": "cc", "channel": 1, "number": 74}, "target": {"kind": "scene", "scene": 3}},
		    {"control": {"type": "cc", "channel": 1, "number": 75}, "target": {"kind": "command", "command": "play"}}]})"));
		expect(mappings).to_have_value();
		expect(mappings.has_value() ? mappings->value.bindings : std::vector<MidiBinding>{})
		    .to_equal(std::vector<MidiBinding>{cc(0, 75, CommandBindingTarget{GlobalCommand::PLAY})});
		expect(mappings.has_value() ? mappings->report.notes : std::vector<sch::LoadNote>{})
		    .to_equal(std::vector<sch::LoadNote>{{.kind = sch::LoadNote::Kind::UnknownKindDropped, .path = "bindings/0"}});

		const auto follow = sch::decode(kMidiFollowSchema, *parse_json(R"({"channels": {
		    "a": {"channel": 1, "device": {"kind": "bluetooth"}}, "b": {"channel": 2, "device": null}}})"));
		expect(follow).to_have_value();
		expect(follow.has_value() ? follow->value.channels[0] : FollowChannel{}).to_equal(std::optional<FollowChannel>{});
		expect(follow.has_value() ? follow->value.channels[1] : std::nullopt)
		    .to_equal(std::optional<FollowChannel>{FollowChannel{.channel_or_zone = 1}});
		expect(follow.has_value() ? follow->report.notes : std::vector<sch::LoadNote>{})
		    .to_equal(std::vector<sch::LoadNote>{{.kind = sch::LoadNote::Kind::UnknownKindDropped, .path = "channels/a"}});
	});

	it("writes every command word in GlobalCommand order", _ {
		MidiMappings m;
		for (std::size_t i = 0; i < kGlobalCommandCount; ++i) {
			m.bindings.push_back(cc(0, static_cast<uint8_t>(i), CommandBindingTarget{static_cast<GlobalCommand>(i)}));
		}
		const Value written = sch::encode(kMidiMappingsSchema, m);
		std::string words;
		for (const Value& item : written.find("bindings")->items()) {
			words += item.find("target")->find("command")->str() + " ";
		}
		expect(words).to_equal(std::string{
		    "restart play record tap loop loopLayering undo redo fill transpose nextSong shift "});
	});
});
// clang-format on

CPPSPEC_SPEC(midi_settings_schema)
