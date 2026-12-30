#include "plugin/types/param.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "project/schema/mapping_schema.h"
#include "project/unrecorded.h"
#include "serialization/parse_json.h"
#include "serialization/schema/value_codec.h"
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include <cstdint>
#include <cstdlib>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.serialization.schema;

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parse_json;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
/// A record holding only a mapping table.
struct Mappings {
	MappingTable table;
	bool operator==(const Mappings&) const = default;
};
inline constexpr std::array kMappingsFields{mapping_list<&Mappings::table>()};
inline constexpr sch::RecordDesc kMappingsDesc = sch::closed_record<kMappingsFields>("mappings");
inline constexpr sch::Schema<Mappings> kMappingsSchema{&kMappingsDesc};

Mapping knob(ControlsAddress owner, uint32_t param, uint8_t cc, bool relative) {
	return {.source = MidiCommand{.channel_or_zone = 2, .note_or_cc = cc},
	        .target = OwnerParamTarget{owner, ParamTarget{ParamSpace::ENGINE, deluge::plugin::ParamId{param}}},
	        .relative = relative};
}
} // namespace

// clang-format off
describe mapping_schema("the mapping table's schema", ${
	it("round-trips a mapping of every target, as written, in order", _ {
		Mappings m;
		m.table.restore(knob({ControlsAddress::Kind::OUTPUT, 3}, 17, 74, false), deluge::project::kUnrecorded);
		m.table.restore(knob({ControlsAddress::Kind::SONG, 0}, 2, 74, true), deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 16, .note_or_cc = 60,
		                     .device = MidiDeviceRef{MidiUsbDownstream{.name = "Keys", .vendor_id = 0x1234, .product_id = 7}}},
		                 .target = ClipMuteTarget{9}}, deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36}, .target = DrumMuteTarget{5}}, deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 40}, .target = SectionLaunchTarget{2}}, deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 4}, .target = TrackInputTarget{3}}, deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 5}, .target = LaneInputTarget{5}}, deluge::project::kUnrecorded);
		const auto back = sch::decode(kMappingsSchema, *parse_json(write_json(sch::encode(kMappingsSchema, m))));
		expect(back).to_have_value();
		expect(back->value).to_equal(m);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
	});

	it("reads a downstream device without a port as any port, and writes it back as none", _ {
		const char* json = R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": {"kind":
		    "usbDownstream", "name": "SQ-1", "vendorId": "0x1234", "productId": "0x0007"}},
		    "target": {"kind": "clipMute", "clip": 4},
		    "relative": false}]})";
		const auto back = sch::decode(kMappingsSchema, *parse_json(json));
		expect(back).to_have_value();
		expect(back->value.table.entries()[0].source.device)
		    .to_equal(std::optional<MidiDeviceRef>{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1234, .product_id = 7}});
		// Written back as the format writes every absent optional, a null; read again, still any port
		const auto again = sch::encode(kMappingsSchema, back->value);
		const auto* written = again.find("mappings")->items()[0].find("source")->find("device")->find("port");
		expect(written != nullptr && written->is_scalar() ? written->str() : std::string{}).to_equal(std::string{"null"});
		const auto reread = sch::decode(kMappingsSchema, *parse_json(write_json(again)));
		expect(reread).to_have_value();
		expect(reread->value).to_equal(back->value);
	});

	it("reads a downstream device's port as written, numbered from 1, and round-trips it", _ {
		const char* json = R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": {"kind":
		    "usbDownstream", "name": "SQ-1", "vendorId": "0x1234", "productId": "0x0007", "port": 2}}, "target": {"kind": "clipMute",
		    "clip": 4}, "relative": false}]})";
		const auto back = sch::decode(kMappingsSchema, *parse_json(json));
		expect(back).to_have_value();
		expect(back->value.table.entries()[0].source.device)
		    .to_equal(std::optional<MidiDeviceRef>{
		        MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1234, .product_id = 7, .port = 2}});
		expect(write_json(sch::encode(kMappingsSchema, back->value))).to_equal(write_json(*parse_json(json)));
	});

	it("writes a device reference as its kind, then only that kind's fields", _ {
		Mappings m;
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36, .device = MidiDeviceRef{MidiDin{}}},
		                 .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 37,
		                     .device = MidiDeviceRef{MidiUsbUpstream{.port = 3}}},
		                 .target = ClipMuteTarget{2}}, deluge::project::kUnrecorded);
		const auto written = sch::encode(kMappingsSchema, m);
		const auto device = [&](std::size_t i) {
			return write_json(*written.find("mappings")->items()[i].find("source")->find("device"));
		};
		expect(device(0)).to_equal(write_json(*parse_json(R"({"kind": "din"})")));
		expect(device(1)).to_equal(write_json(*parse_json(R"({"kind": "usbUpstream", "port": 3})")));
	});

	it("keeps a downstream device with no port as any port, apart from port 1", _ {
		const MidiDeviceRef any = MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288};
		const MidiDeviceRef one = MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288, .port = 1};
		const auto round = [](const MidiDeviceRef& ref) {
			Mappings m;
			m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36, .device = ref},
			                 .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
			return sch::decode(kMappingsSchema, *parse_json(write_json(sch::encode(kMappingsSchema, m))))
			    ->value.table.entries()[0].source.device;
		};
		expect(round(any)).to_equal(std::optional<MidiDeviceRef>{any});
		expect(round(one)).to_equal(std::optional<MidiDeviceRef>{one});
		expect(round(any)).not_().to_equal(round(one));
	});

	it("notes a usbUpstream port outside 1 to 3 and loads; drops a mapping naming an unknown kind, with a note", _ {
		const auto source = [](const char* device) {
			return std::string{R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": )"} + device
			       + R"(}, "target": {"kind": "clipMute", "clip": 4}, "relative": false}]})";
		};
		const auto high = sch::decode(kMappingsSchema, *parse_json(source(R"({"kind": "usbUpstream", "port": 7})")));
		expect(high).to_have_value();
		expect(high->value.table.entries()[0].source.device)
		    .to_equal(std::optional<MidiDeviceRef>{MidiUsbUpstream{.port = 3}});
		expect(high->report.notes.size()).to_equal(std::size_t{1});
		// A newer firmware's device kind: that mapping is dropped, never read as din or as any device; the rest loads
		const auto unknown = sch::decode(kMappingsSchema, *parse_json(R"({"mappings": [
		    {"source": {"channelOrZone": 1, "noteOrCc": 2, "device": {"kind": "bluetooth", "address": "a"}},
		     "target": {"kind": "clipMute", "clip": 4}, "relative": false},
		    {"source": {"channelOrZone": 1, "noteOrCc": 3, "device": {"kind": "din"}},
		     "target": {"kind": "clipMute", "clip": 5}, "relative": false}]})"));
		expect(unknown).to_have_value();
		expect(unknown.has_value() ? unknown->value.table.entries().size() : std::size_t{99}).to_equal(std::size_t{1});
		expect(unknown.has_value() ? unknown->value.table.entries()[0].target : MappingTarget{})
		    .to_equal(MappingTarget{ClipMuteTarget{5}});
		expect(unknown.has_value() ? unknown->report.notes : sch::LoadReport{}.notes)
		    .to_equal(std::vector<sch::LoadNote>{{.kind = sch::LoadNote::Kind::UnknownKindDropped, .path = "mappings/0"}});
	});

	it("writes a downstream device's USB ids as hex text, and reads them in either case", _ {
		Mappings m;
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36,
		                     .device = MidiDeviceRef{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x288}}},
		                 .target = ClipMuteTarget{1}}, deluge::project::kUnrecorded);
		const auto written = sch::encode(kMappingsSchema, m);
		const auto* device = written.find("mappings")->items()[0].find("source")->find("device");
		expect(write_json(*device->find("vendorId"))).to_equal(write_json(*parse_json(R"("0x1c75")")));
		expect(write_json(*device->find("productId"))).to_equal(write_json(*parse_json(R"("0x0288")")));
		const auto upper = sch::decode(kMappingsSchema, *parse_json(R"({"mappings": [{"source": {"channelOrZone": 1,
		    "noteOrCc": 36, "device": {"kind": "usbDownstream", "name": "SQ-1", "vendorId": "0x1C75", "productId": "0x0288",
		    "port": null}}, "target": {"kind": "clipMute", "clip": 1}, "relative": false}]})"));
		expect(upper.has_value() ? upper->value : Mappings{}).to_equal(m);
		expect(upper.has_value() ? upper->report.notes.size() : std::size_t{99}).to_equal(std::size_t{0});
	});

	it("writes a target as a record of its kind", _ {
		Mappings m;
		m.table.restore(knob({ControlsAddress::Kind::DRUM, 8}, 40, 1, true), deluge::project::kUnrecorded);
		const auto written = sch::encode(kMappingsSchema, m);
		const auto& target = *written.find("mappings")->items()[0].find("target");
		expect(write_json(target)).to_equal(write_json(*parse_json(
		    R"({"kind": "param", "ownerKind": "drum", "ownerId": 8, "param": {"space": "engine", "id": 40}})")));
	});

	it("drops an unknown key of a target, which is an identity", _ {
		const auto back = sch::decode(kMappingsSchema, *parse_json(R"({"mappings": [{"source": {"channelOrZone": 1,
		    "noteOrCc": 2, "device": null}, "target": {"kind": "clipMute", "clip": 4, "colour": 1}, "relative": false}]})"));
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::UnknownKeyDropped, "mappings/0/target/colour"}});
	});

	it("round-trips generated tables", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const auto checked = sch::test::round_trip(kMappingsSchema, sch::test::Generator{seed}.record(kMappingsDesc));
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

DELUGE_SPEC(mapping_schema_spec, mapping_schema)
