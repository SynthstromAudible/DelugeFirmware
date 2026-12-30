#include "codec_support.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/unrecorded.h"
#include "serialization/parse_json.h"
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/project_result_printer.h"
#include "support/printers/song_settings_printer.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.serialization.value;

using namespace deluge::project;
using deluge::project::test::both_shapes;
using deluge::serialization::Value;

namespace {
Value saved(const Arrangement& arrangement, const MappingTable& mappings) {
	auto song = Value::make_map();
	song.set("sections", encode_sections(arrangement, mappings));
	song.set("sessionMacros", encode_macros(arrangement));
	auto root = Value::make_map();
	root.set("song", std::move(song));
	return *deluge::serialization::parse_json(deluge::serialization::write_json(root))->find("song");
}

Mapping launch(uint8_t section, uint8_t channel, uint8_t note, std::optional<MidiDeviceRef> device) {
	return Mapping{.source = MidiCommand{.channel_or_zone = channel, .note_or_cc = note, .device = std::move(device)},
	               .target = SectionLaunchTarget{section}};
}
bool learned(const MappingTable& mappings, uint8_t section) {
	return mappings.find(SectionLaunchTarget{section}) != nullptr;
}
} // namespace

// clang-format off
describe arrangement_codec("the arrangement", ${
	it("round-trips sections with every kind of device and macros of every kind", _ {
		Arrangement a;
		MappingTable m;
		a.sections[0].num_repetitions = 3;
		m.learn(launch(1, 2, 60, MidiDeviceRef{deluge::project::MidiDin{}}), deluge::project::kUnrecorded);
		m.learn(launch(2, 16, 61, MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 3}}), deluge::project::kUnrecorded);
		m.learn(launch(3, 20, 62, MidiDeviceRef{deluge::project::MidiUsbDownstream{.name = "Key \"bed\" \\ 2",
		                                        .vendor_id = 0x00A1, .product_id = 0x0B02}}), deluge::project::kUnrecorded);
		m.learn(launch(4, 5, 7, std::nullopt), deluge::project::kUnrecorded);
		a.session_macros[0] = {.kind = SessionMacroKind::CLIP_LAUNCH, .clip_id = 11};
		a.session_macros[1] = {.kind = SessionMacroKind::OUTPUT_CYCLE, .output_id = 4};
		a.session_macros[3] = {.kind = SessionMacroKind::SECTION, .section = 5};
		Arrangement back;
		MappingTable backMappings;
		expect(decode(saved(a, m), back, backMappings)).to_have_value();
		expect(back).to_equal(a);
		expect(backMappings).to_equal(m);
	});

	it("drops a learned program change and a note out of range, keeps the repeats", _ {
		both_shapes(
		    R"(<song><sections><section id="1" numRepeats="2" midiCommandChannel="40" midiCommandNote="60"/><section id="2" midiCommandChannel="3" midiCommandNote="200"/></sections></song>)",
		    R"({"song": {"sections": [{"section": {"id": 1, "numRepeats": 2, "midiCommandChannel": 40, "midiCommandNote": 60}}, {"section": {"id": 2, "midiCommandChannel": 3, "midiCommandNote": 200}}]}})",
		    [&](const Value& song) {
			Arrangement a;
			MappingTable m;
			(void)decode(song, a, m);
			expect(learned(m, 1)).to_be_false();
			expect(learned(m, 2)).to_be_false();
			expect(static_cast<int>(a.sections[1].num_repetitions)).to_equal(2);
		});
	});

	it("reads repeats out of range as none", _ {
		both_shapes(R"(<song><sections><section id="0" numRepeats="12000"/></sections></song>)",
		            R"({"song": {"sections": [{"section": {"id": 0, "numRepeats": 12000}}]}})", [&](const Value& song) {
			Arrangement a;
			MappingTable m;
			a.sections[0].num_repetitions = 9;
			(void)decode(song, a, m);
			expect(static_cast<int>(a.sections[0].num_repetitions)).to_equal(0);
		});
	});

	it("reads a device by port, or by hosted name and hex ids", _ {
		both_shapes(
		    R"(<song><sections><section id="0" midiCommandChannel="1" midiCommandNote="2"><midiCommandDevice port="upstreamUSB2"/></section><section id="1" midiCommandChannel="1" midiCommandNote="2"><midiCommandDevice name="Pads" vendorId="0x09E8" productId="0x0028"/></section></sections></song>)",
		    R"({"song": {"sections": [{"section": {"id": 0, "midiCommandChannel": 1, "midiCommandNote": 2, "midiCommandDevice": {"port": "upstreamUSB2"}}}, {"section": {"id": 1, "midiCommandChannel": 1, "midiCommandNote": 2, "midiCommandDevice": {"name": "Pads", "vendorId": "0x09E8", "productId": "0x0028"}}}]}})",
		    [&](const Value& song) {
			Arrangement a;
			MappingTable m;
			(void)decode(song, a, m);
			expect(*m.find(SectionLaunchTarget{0})->source.device).to_equal(MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 2}});
			const MidiDeviceRef& device = *m.find(SectionLaunchTarget{1})->source.device;
			expect(deluge::project::kind_of(device)).to_equal(deluge::project::MidiDeviceKind::UsbDownstream);
			const auto hosted = std::get<deluge::project::MidiUsbDownstream>(device);
			expect(hosted.name).to_equal(std::string("Pads"));
			expect(static_cast<int>(hosted.vendor_id)).to_equal(0x09E8);
			expect(static_cast<int>(hosted.product_id)).to_equal(0x0028);
		});
	});

	it("reports a legacy positional target for the host and keeps the macro", _ {
		both_shapes(
		    R"(<song><sessionMacros><macro kind="output_cycle" output="2"/><macro kind="clip_launch" clip="0"/><macro kind="clip_launch"/></sessionMacros></song>)",
		    R"({"song": {"sessionMacros": [{"macro": {"kind": "output_cycle", "output": 2}}, {"macro": {"kind": "clip_launch", "clip": 0}}, {"macro": {"kind": "clip_launch"}}]}})",
		    [&](const Value& song) {
			Arrangement a;
			MappingTable m;
			LegacyMacroTargets legacy;
			(void)decode(song, a, m, &legacy);
			expect(a.session_macros[0].kind).to_equal(SessionMacroKind::OUTPUT_CYCLE);
			expect(*legacy.output_index[0]).to_equal(2);
			expect(a.session_macros[1].kind).to_equal(SessionMacroKind::CLIP_LAUNCH);
			expect(*legacy.clip_index[1]).to_equal(0);
			expect(a.session_macros[2].kind).to_equal(SessionMacroKind::NO_MACRO);
		});
	});
	it("keeps main's section colour and writes it back", _ {
		both_shapes(
		    R"(<song><sections><section id="2" numRepeats="1" colour="5"/></sections></song>)",
		    R"({"song": {"sections": [{"section": {"id": 2, "numRepeats": 1, "colour": 5}}]}})",
		    [&](const Value& song) {
			Arrangement a;
			MappingTable m;
			expect(decode(song, a, m)).to_have_value();
			expect(a.sections[2].extras.holds("colour")).to_equal(true);
			const Value sections = encode_sections(a, m);
			const Value& third = *sections.items()[2].find("section");
			expect(third.find("colour") != nullptr ? third.find("colour")->str() : std::string{"(none)"})
			    .to_equal(std::string{"5"});
			expect(sections.items()[1].find("section")->find("colour")).to_be_null();
		});
	});

	it("writes a section without main's keys as before", _ {
		Arrangement a;
		const Value sections = encode_sections(a, MappingTable{});
		std::vector<std::string> keys;
		for (const auto& entry : sections.items()[0].find("section")->entries()) {
			keys.push_back(entry.first);
		}
		expect(keys).to_equal(std::vector<std::string>{"id", "numRepeats"});
	});
});

CPPSPEC_SPEC(arrangement_codec)
