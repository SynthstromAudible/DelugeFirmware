#include "project/schema/mapping_schema.h"
#include "serialization/parse_json.h"
#include "serialization/schema/codec.h"
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include <cppspec.hpp>

#include <cstdlib>

#include <array>
#include <optional>
#include <string>

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parseJson;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
/// A record holding only a mapping table.
struct Mappings {
	MappingTable table;
	bool operator==(const Mappings&) const = default;
};
inline constexpr std::array kMappingsFields{
    sch::list_with("mappings", sch::kMemberAccess<&Mappings::table>, kMappingListOps, kMappingItem)};
inline constexpr sch::RecordDesc kMappingsDesc = sch::closed_record("mappings", kMappingsFields);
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
		m.table.restore(knob({ControlsAddress::Kind::OUTPUT, 3}, 17, 74, false));
		m.table.restore(knob({ControlsAddress::Kind::SONG, 0}, 2, 74, true));
		m.table.restore({.source = MidiCommand{.channel_or_zone = 16, .note_or_cc = 60,
		                     .device = MidiDeviceRef{MidiUsbDownstream{.name = "Keys", .vendor_id = 0x1234, .product_id = 7}}},
		                 .target = ClipMuteTarget{9}});
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36}, .target = DrumMuteTarget{5}});
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 40}, .target = SectionLaunchTarget{2}});
		m.table.restore({.source = MidiCommand{.channel_or_zone = 4}, .target = TrackInputTarget{3}});
		m.table.restore({.source = MidiCommand{.channel_or_zone = 5}, .target = LaneInputTarget{5}});
		const auto back = sch::decode(kMappingsSchema, *parseJson(write_json(sch::encode(kMappingsSchema, m))));
		expect(back).to_have_value();
		expect(back->value).to_equal(m);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
	});

	it("reads a downstream device without a port as any port, and writes it back as none", _ {
		const char* json = R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": {"kind":
		    "usbDownstream", "name": "SQ-1", "vendorId": 4660, "productId": 7}}, "target": {"kind": "clipMute", "clip": 4},
		    "relative": false}]})";
		const auto back = sch::decode(kMappingsSchema, *parseJson(json));
		expect(back).to_have_value();
		const std::optional<MidiDeviceRef>& device = back->value.table.entries()[0].source.device;
		expect(device.has_value()).to_be_true();
		expect(*device).to_equal(MidiDeviceRef{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 4660, .product_id = 7}});
		// Written back as the format writes every absent optional, a null; read again, still any port
		const auto again = sch::encode(kMappingsSchema, back->value);
		const auto* written = again.find("mappings")->items()[0].find("source")->find("device")->find("port");
		expect(written != nullptr && written->isScalar() ? written->str() : std::string{}).to_equal(std::string{"null"});
		const auto reread = sch::decode(kMappingsSchema, *parseJson(write_json(again)));
		expect(reread).to_have_value();
		expect(reread->value).to_equal(back->value);
	});

	it("reads a downstream device's port as written, numbered from 1, and round-trips it", _ {
		const char* json = R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": {"kind":
		    "usbDownstream", "name": "SQ-1", "vendorId": 4660, "productId": 7, "port": 2}}, "target": {"kind": "clipMute",
		    "clip": 4}, "relative": false}]})";
		const auto back = sch::decode(kMappingsSchema, *parseJson(json));
		expect(back).to_have_value();
		const std::optional<MidiDeviceRef>& device = back->value.table.entries()[0].source.device;
		expect(device.has_value()).to_be_true();
		expect(*device).to_equal(
		    MidiDeviceRef{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 4660, .product_id = 7, .port = 2}});
		expect(write_json(sch::encode(kMappingsSchema, back->value))).to_equal(write_json(*parseJson(json)));
	});

	it("writes a device reference as its kind, then only that kind's fields", _ {
		Mappings m;
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36, .device = MidiDeviceRef{MidiDin{}}},
		                 .target = ClipMuteTarget{1}});
		m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 37,
		                     .device = MidiDeviceRef{MidiUsbUpstream{.port = 3}}},
		                 .target = ClipMuteTarget{2}});
		const auto written = sch::encode(kMappingsSchema, m);
		const auto device = [&](std::size_t i) {
			return write_json(*written.find("mappings")->items()[i].find("source")->find("device"));
		};
		expect(device(0)).to_equal(write_json(*parseJson(R"({"kind": "din"})")));
		expect(device(1)).to_equal(write_json(*parseJson(R"({"kind": "usbUpstream", "port": 3})")));
	});

	it("keeps a downstream device with no port as any port, apart from port 1", _ {
		const MidiDeviceRef any = MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288};
		const MidiDeviceRef one = MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288, .port = 1};
		const auto round = [](const MidiDeviceRef& ref) {
			Mappings m;
			m.table.restore({.source = MidiCommand{.channel_or_zone = 1, .note_or_cc = 36, .device = ref},
			                 .target = ClipMuteTarget{1}});
			return sch::decode(kMappingsSchema, *parseJson(write_json(sch::encode(kMappingsSchema, m))))
			    ->value.table.entries()[0].source.device;
		};
		expect(round(any)).to_equal(std::optional<MidiDeviceRef>{any});
		expect(round(one)).to_equal(std::optional<MidiDeviceRef>{one});
		expect(round(any)).not_().to_equal(round(one));
	});

	it("notes a usbUpstream port outside 1 to 3 and loads; refuses an unknown kind, never reads it as din", _ {
		const auto source = [](const char* device) {
			return std::string{R"({"mappings": [{"source": {"channelOrZone": 1, "noteOrCc": 2, "device": )"} + device
			       + R"(}, "target": {"kind": "clipMute", "clip": 4}, "relative": false}]})";
		};
		const auto high = sch::decode(kMappingsSchema, *parseJson(source(R"({"kind": "usbUpstream", "port": 7})")));
		expect(high).to_have_value();
		expect(high->value.table.entries()[0].source.device)
		    .to_equal(std::optional<MidiDeviceRef>{MidiUsbUpstream{.port = 3}});
		expect(high->report.notes.size()).to_equal(std::size_t{1});
		// The schema system's rule for every variant: a kind no alternative has refuses the document
		const auto unknown = sch::decode(kMappingsSchema, *parseJson(source(R"({"kind": "bluetooth"})")));
		expect(unknown).not_().to_have_value();
		expect(unknown.has_value() ? sch::LoadError::Kind::WRONG_TYPE : unknown.error().kind)
		    .to_equal(sch::LoadError::Kind::UNKNOWN_KIND);
	});

	it("writes a target as a record of its kind", _ {
		Mappings m;
		m.table.restore(knob({ControlsAddress::Kind::DRUM, 8}, 40, 1, true));
		const auto written = sch::encode(kMappingsSchema, m);
		const auto& target = *written.find("mappings")->items()[0].find("target");
		expect(write_json(target)).to_equal(write_json(*parseJson(
		    R"({"kind": "param", "ownerKind": "drum", "ownerId": 8, "param": {"space": "engine", "id": 40}})")));
	});

	it("drops an unknown key of a target, which is an identity", _ {
		const auto back = sch::decode(kMappingsSchema, *parseJson(R"({"mappings": [{"source": {"channelOrZone": 1,
		    "noteOrCc": 2, "device": null}, "target": {"kind": "clipMute", "clip": 4, "colour": 1}, "relative": false}]})"));
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::UNKNOWN_KEY_DROPPED, "mappings/0/target/colour"}});
	});

	it("round-trips generated tables", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const auto checked = sch::test::round_trip(kMappingsSchema, sch::test::Generator{seed}.record(kMappingsDesc));
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

int mapping_schema_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(mapping_schema).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
