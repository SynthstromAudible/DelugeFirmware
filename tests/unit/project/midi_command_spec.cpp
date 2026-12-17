#include "project/midi_command.h"
#include "project/midi_command_codec.h"
#include "project/midi_device_ref.h"
#include "serialization/parse_json.h"
#include "serialization/write_json.h"
#include "support/printers/mapping_printer.h"

#include <cstddef>
#include <optional>

#include <cppspec.hpp>

using deluge::project::MidiCommand;
using deluge::project::MidiDeviceRef;
using deluge::project::MidiDin;
using deluge::project::MidiUsbDownstream;
using deluge::project::MidiUsbUpstream;
using deluge::serialization::parse_json;
using deluge::serialization::write_json;

// clang-format off
describe midi_command("a section's MIDI launch command", ${
	it("is empty by default", _ {
		MidiCommand command;
		expect(command.contains_something()).to_be_false();
		expect(command.device).not_().to_have_value();
	});

	it("names a channel or zone, a note or CC, and optionally a device", _ {
		MidiCommand command{.channel_or_zone = 2, .note_or_cc = 60,
		                    .device = MidiDeviceRef{MidiUsbDownstream{.name = "Keys", .vendor_id = 0x1234,
		                                                              .product_id = 0x0042}}};
		expect(command.contains_something()).to_be_true();
		MidiCommand same = command;
		expect(same).to_equal(command);
		std::get<MidiUsbDownstream>(*same.device).product_id = 0x0043;
		expect(same).not_().to_equal(command);
	});

	it("numbers an upstream port 1 to 3 wherever it is written, a number outside them at the nearer end", _ {
		expect(upstream_index(MidiUsbUpstream{.port = 0})).to_equal(std::size_t{0});
		expect(upstream_index(MidiUsbUpstream{.port = 2})).to_equal(std::size_t{1});
		expect(upstream_index(MidiUsbUpstream{.port = 9})).to_equal(std::size_t{2});
		expect(std::string{deluge::project::kUpstreamPortWords[upstream_index(MidiUsbUpstream{.port = 9})]})
		    .to_equal(std::string{"upstreamUSB3"});
	});

	it("reads and writes every legacy device attribute form", _ {
		struct Case {
			const char* attributes;
			MidiDeviceRef device;
		};
		const Case cases[] = {
		    {R"({"port": "din"})", MidiDin{}},
		    {R"({"port": "upstreamUSB"})", MidiUsbUpstream{.port = 1}},
		    {R"({"port": "upstreamUSB2"})", MidiUsbUpstream{.port = 2}},
		    {R"({"port": "upstreamUSB3"})", MidiUsbUpstream{.port = 3}},
		    {R"({"name": "SQ-1", "vendorId": "0x1C75", "productId": "0x0288", "hostPort": 2})",
		     MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288, .port = 2}},
		    {R"({"name": "SQ-1", "vendorId": "0x1C75", "productId": "0x0288"})",
		     MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288}},
		};
		for (const Case& c : cases) {
			const auto node = parse_json(c.attributes);
			expect(deluge::project::decode_device(*node)).to_equal(std::optional<MidiDeviceRef>{c.device});
			expect(write_json(deluge::project::encode_device(c.device))).to_equal(write_json(*node));
		}
	});
});

CPPSPEC_SPEC(midi_command)
