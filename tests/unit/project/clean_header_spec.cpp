#include "project/clean_header.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/schema/midi_settings_schema.h"
#include "serialization/parse_json.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/json_writer.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
#include "serialization/schema/writer.h"
#include "serialization/sink.h"
#include "serialization/source.h"
#include "serialization/write_json.h"
#include "support/printers/midi_settings_printer.h"
#include "support/printers/schema_report_printer.h"

#include <array>
#include <cstddef>
#include <format>
#include <sstream>
#include <string>
#include <string_view>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::project;
using deluge::serialization::StringSink;
using deluge::serialization::TextSource;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
constexpr std::array<std::size_t, 3> kChunks{1, 7, 4096};

/// A device's settings away from their defaults.
MidiDeviceSettings device() {
	return {.device = MidiUsbUpstream{.port = 3}, .connection = {.velocity_to_level = 90}, .mappings = {"Learned"}};
}

/// What reading @p text as a midiDevice document through a JsonReader gives, as text: the record written back and
/// every note, or the error.
std::string read(std::string_view text, std::size_t chunk) {
	TextSource source{text, chunk};
	sch::JsonReader in{source};
	const auto loaded = read_clean_document(in, "midiDevice", schema::kMidiDeviceSettingsSchema);
	std::ostringstream out;
	if (!loaded) {
		out << "error " << loaded.error();
		return out.str();
	}
	out << loaded->report;
	return write_json(sch::encode(schema::kMidiDeviceSettingsSchema, loaded->value)) + out.str();
}

/// The text of a midiDevice document: header and body in the order given.
std::string document(bool header_first, int schema_revision = static_cast<int>(kSchemaRevision)) {
	const std::string head =
	    std::format(R"("deluge": {{"kind": "midiDevice", "schema": {}, "firmware": "x"}})", schema_revision);
	const std::string body =
	    std::format(R"("midiDevice": {})", write_json(sch::encode(schema::kMidiDeviceSettingsSchema, device())));
	return header_first ? std::format("{{{}, {}}}", head, body) : std::format("{{{}, {}}}", body, head);
}
} // namespace

// clang-format off
describe clean_header("the clean documents' header on the stream", ${
	it("reads a body that comes before its header the same as one after", _ {
		for (const std::size_t chunk : kChunks) {
			expect(read(document(false), chunk)).to_equal(read(document(true), chunk));
			expect(read(document(false, 3), chunk)).to_equal(read(document(true, 3), chunk));
		}
		expect(read(document(true), 4096)).to_equal(
		    write_json(sch::encode(schema::kMidiDeviceSettingsSchema, decode_midi_device(*deluge::serialization::parse_json(document(true)))->value)) + "[]");
	});

	it("reports a missing header, a wrong kind and a missing body at today's paths, on the stream", _ {
		for (const std::size_t chunk : kChunks) {
			expect(read(R"({"midiDevice": {}})", chunk)).to_equal(std::string{"error {NotADocument at }"});
			expect(read(R"([1])", chunk)).to_equal(std::string{"error {NotADocument at }"});
			expect(read(R"({"deluge": {"kind": "song"}, "midiDevice": {}})", chunk))
			    .to_equal(std::string{"error {WrongKind at deluge/kind}"});
			expect(read(std::format(R"({{"deluge": {{"kind": "midiDevice", "schema": {}}}, "other": 1}})", kSchemaRevision), chunk))
			    .to_equal(std::string{"error {NotADocument at midiDevice}"});
		}
	});

	it("notes another schema revision on the stream", _ {
		for (const std::size_t chunk : kChunks) {
			expect(read(document(true, 3), chunk)).to_contain(std::string{"[{SchemaRevisionDiffers at deluge/schema}]"});
		}
	});

	it("writes the header and body as make_clean_document does", _ {
		StringSink sink;
		{
			sch::JsonWriter out{sink};
			write_clean_document(out, "midiDevice", "x", [](sch::Writer& body) {
				sch::encode(schema::kMidiDeviceSettingsSchema, device(), body);
			});
		}
		expect(std::move(sink).take()).to_equal(write_json(make_clean_document(
		    "midiDevice", "x", sch::encode(schema::kMidiDeviceSettingsSchema, device()))));
	});
});
// clang-format on

DELUGE_SPEC(clean_header_spec, clean_header)
