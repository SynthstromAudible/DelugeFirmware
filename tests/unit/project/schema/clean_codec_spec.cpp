#include "controls_test_plugins.h"
#include "project/clean_codec.h"
#include "project/clean_header.h"
#include "project/controller_mapping.h"
#include "project/document.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/note.h"
#include "project/note_probability.h"
#include "project/preset_document.h"
#include "project/schema/plugin_nodes.h"
#include "project/schema/song_schema.h"
#include "project/song_codec.h"
#include "project/unrecorded.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/write_json.h"
#include "support/printers/preset_document_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/song_document_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include "support/printers/note_printer.h"

#include <cstdint>
#include <cstdlib>

#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.serialization.schema;
import deluge.serialization.value;

using namespace deluge::project;
using deluge::serialization::parse_json;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
const CodecPlugins& plugins() {
	static const CodecPlugins held = test::test_plugins();
	return held;
}
constexpr std::string_view kFirmware = "c2.0.0-dev";

SongDocument legacy_song() {
	return *decode_song(*deluge::serialization::parse_xml(R"(<song inputTickMagnitude="2" swingAmount="10">
	    <reverb roomSize="1073741824"/>
	    <sections><section id="0" numRepeats="2" midiCommandChannel="1" midiCommandNote="60"/></sections>
	    <instruments>
	        <sound id="1" presetName="LEAD"><osc1 type="square"/></sound>
	        <kit id="2" presetName="KIT"><soundSources><sound id="5" name="KICK"><osc1 type="sample"/></sound></soundSources></kit>
	    </instruments>
	    <sessionClips>
	        <instrumentClip id="10" name="A"><noteRows><noteRow y="60"/></noteRows></instrumentClip>
	    </sessionClips>
	</song>)"),
	                    SongSource::MainXml, plugins());
}

Value through_text(const Value& document) {
	return *parse_json(write_json(document));
}
} // namespace

// clang-format off
describe clean_codec("the clean format's envelope", ${
	it("round-trips a song read from a legacy file", _ {
		const SongDocument song = legacy_song();
		const Value written = encode_clean(song, kFirmware, plugins());
		const auto back = decode_clean(through_text(written), plugins());
		expect(back).to_have_value();
		expect(back->value).to_equal(song);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
		expect(write_json(encode_clean(back->value, kFirmware, plugins()))).to_equal(write_json(written));
	});

	it("reads a row's notes as the firmware's reader would hold them, whatever the file's fields say", _ {
		SongDocument song = legacy_song();
		const std::vector<Note> written{
		    {.pos = 0, .length = 8, .velocity = kDefaultVelocity, .probability = kFollowPreviousProbability | kProbabilityValueCount, .lift = kDefaultLift},
		    {.pos = 4, .length = 2, .velocity = kDefaultVelocity, .probability = kProbabilityValueCount, .lift = kDefaultLift}, // starts before the note before ends
		    {.pos = 8, .length = 2, .velocity = kDefaultVelocity, .probability = kProbabilityValueCount, .iterance = {.divisor = 0, .steps = 0x05}, .lift = kDefaultLift}}; // no cycle of divisor 0 plays these steps
		expect(song.clips.at(10).note_rows.front().notes.assign(written).has_value()).to_be_true(); // no cycle of divisor 0 plays these steps
		const auto back = decode_clean(through_text(encode_clean(song, kFirmware, plugins())), plugins());
		const auto& read = back->value.clips.at(10).note_rows.front().notes;
		expect(std::vector<Note>(read.begin(), read.end()))
		    .to_equal(std::vector<Note>{
		        {.pos = 0, .length = 8, .velocity = kDefaultVelocity, .probability = kProbabilityValueCount, .lift = kDefaultLift},
		        {.pos = 8, .length = 2, .velocity = kDefaultVelocity, .probability = kProbabilityValueCount, .lift = kDefaultLift}});
	});

	it("heads a document with its kind, schema revision and firmware", _ {
		const Value written = encode_clean(legacy_song(), kFirmware, plugins());
		const Value& header = *written.find("deluge");
		expect(header.find("kind")->str()).to_equal(std::string{"song"});
		expect(header.find("schema")->str()).to_equal(std::to_string(kSchemaRevision));
		expect(header.find("firmware")->str()).to_equal(std::string{kFirmware});
		expect(is_clean_document(written)).to_equal(true);
	});

	it("tells a legacy document from a clean one, and refuses it", _ {
		const Value old = *deluge::serialization::parse_xml(R"(<song/>)");
		expect(is_clean_document(old)).to_equal(false);
		expect(decode_clean(old, plugins()).error().kind).to_equal(sch::LoadError::Kind::NotADocument);
	});

	it("refuses a preset as a song", _ {
		const Value preset = encode_preset_clean(extract_preset(legacy_song(), 1), 2, kFirmware, plugins());
		expect(decode_clean(preset, plugins()).error()).to_equal(sch::LoadError{sch::LoadError::Kind::WrongKind, "deluge/kind"});
	});

	it("reads a document of another revision, noting it", _ {
		Value written = through_text(encode_clean(legacy_song(), kFirmware, plugins()));
		written.find_mut("deluge")->replace_or_append("schema", Value::make_integer(kSchemaRevision + 1));
		const auto back = decode_clean(written, plugins());
		expect(back).to_have_value();
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{{sch::LoadNote::Kind::SchemaRevisionDiffers, "deluge/schema"}});
	});

	it("takes a kit out of its song as a preset, its drums and its own mappings with it", _ {
		SongDocument song = legacy_song();
		song.mappings.restore({.source = MidiCommand{.channel_or_zone = 3, .note_or_cc = 36}, .target = DrumMuteTarget{5}}, deluge::project::kUnrecorded);
		song.mappings.restore({.source = MidiCommand{.channel_or_zone = 3, .note_or_cc = 37}, .target = ClipMuteTarget{10}}, deluge::project::kUnrecorded);
		const PresetDocument preset = extract_preset(song, 2);
		expect(preset.output_order.size()).to_equal(std::size_t{1});
		expect(preset.drums.size()).to_equal(std::size_t{1});
		expect(preset.mappings.entries().size()).to_equal(std::size_t{1});
		const auto back = decode_preset_clean(through_text(encode_preset_clean(preset, 2, kFirmware, plugins())), plugins());
		expect(back).to_have_value();
		expect(back->value).to_equal(preset);
	});

	it("reads a preset's one output and drops a second", _ {
		const Value one = through_text(encode_preset_clean(extract_preset(legacy_song(), 1), 2, kFirmware, plugins()));
		Value two = one;
		Value outputs = *one.find("preset")->find("outputs");
		Value second = outputs.items()[0];
		second.replace_or_append("id", Value::make_integer(9));
		outputs.append(second);
		two.find_mut("preset")->replace_or_append("outputs", outputs);
		const auto back = decode_preset_clean(through_text(two), plugins());
		expect(back).to_have_value();
		expect(back->value.output_order.size()).to_equal(std::size_t{1});
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::TooManyItems, "preset/outputs/1"}});
	});

	it("round-trips generated songs", _ {
		const schema::CleanContext clean{&plugins(), 1};
		for (uint32_t seed = 1; seed <= 100; ++seed) {
			const auto checked = sch::test::round_trip(schema::kSongSchema,
			    sch::test::Generator{seed}.record(schema::kSongDesc), clean);
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

DELUGE_SPEC(clean_codec_spec, clean_codec)
