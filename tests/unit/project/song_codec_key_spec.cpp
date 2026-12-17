#include "codec_support.h"
#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "project/scale_settings.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/printers/project_result_printer.h"
#include "support/printers/song_settings_printer.h"
#include "support/scale_presets.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>

#include <cppspec.hpp>

using namespace deluge::project;
using deluge::music::built_in_scales;
using deluge::music::Key;
using deluge::music::PitchClassSet;
using deluge::project::test::json_song;
using deluge::project::test::xml_song;
using deluge::serialization::Value;

namespace {

/// @brief The song read back from @p encoded, written as JSON and parsed again: what a save and load see.
Value as_song(const Value& encoded) {
	auto root = Value::make_map();
	root.set("song", encoded);
	return *deluge::serialization::parse_json(deluge::serialization::write_json(root))->find("song");
}

/// @brief @p song decoded from @p source into a song's settings that already hold a key the decode must not keep.
ScaleSettings decoded(const Value& song, SongSource source) {
	ScaleSettings scale;
	scale.key = Key{.mode = PitchClassSet{0, 1}, .root = 7}; // neither the file's nor the new-song key
	(void)decode(song, source, built_in_scales(), scale);
	return scale;
}

} // namespace

// clang-format off
describe song_codec_key("the song's key and scales", ${
	it("round-trips the key and scales", _ {
		ScaleSettings s;
		s.key = Key{.mode = PitchClassSet{0, 2, 3, 5, 7, 8, 10}, .root = 9};
		s.user_scale_notes = PitchClassSet{0, 4, 7};
		s.disabled_scales.add(deluge::test::preset("dorian"));
		s.disabled_scales.add(deluge::test::preset("hirajoshi"));
		const Value encoded = encode(s, built_in_scales());
		expect(deluge::serialization::write_json(as_song(encoded))).to_equal(deluge::serialization::write_json(
		    json_song(R"({"song": {"key": {"tuning": "12-edo", "root": 9, "mode": [0, 2, 3, 5, 7, 8, 10]},
		                           "scales": {"user": [0, 4, 7], "disabled": ["dorian", "hirajoshi"]}}})")));
		ScaleSettings back;
		expect(decode(as_song(encoded), SongSource::NextJson, built_in_scales(), back)).to_have_value();
		expect(back).to_equal(s);
	});

	it("decodes main's out-of-order mode notes with today's rule", _ {
		const ScaleSettings read = decoded(
		    xml_song(R"(<song rootNote="2"><modeNotes><modeNote>0</modeNote><modeNote>4</modeNote><modeNote>2</modeNote></modeNotes><scales><userScale>1189</userScale><disabledPresetScales>4</disabledPresetScales></scales></song>)"),
		    SongSource::MainXml);
		expect(read.key).to_equal(Key{.mode = PitchClassSet{0, 4, 5}, .root = 2});
		expect(read.user_scale_notes).to_equal(PitchClassSet{0, 2, 5, 7, 10});
		expect(read.disabled_scales.contains(deluge::test::preset("dorian"))).to_be_true();
	});

	it("keeps a root outside the octave", _ {
		for (const int16_t root : {int16_t{14}, int16_t{-3}}) {
			ScaleSettings s;
			s.key = Key{.mode = PitchClassSet{0, 2, 4, 5, 7, 9, 11}, .root = root};
			expect(decoded(as_song(encode(s, built_in_scales())), SongSource::NextJson).key).to_equal(s.key);
		}
	});

	it("reads only the new shape from JSON", _ {
		// Written by an earlier next build with main's keys: the song keeps the key it has, a new song's on a load
		const ScaleSettings read = decoded(
		    json_song(R"({"song": {"rootNote": 2, "modeNotes": [{"modeNote": 0}, {"modeNote": 3}]}})"),
		    SongSource::NextJson);
		expect(read.key).to_equal(Key{.mode = PitchClassSet{0, 1}, .root = 7});
	});

	it("loads another tuning with the new-song key", _ {
		const ScaleSettings read = decoded(
		    json_song(R"({"song": {"key": {"tuning": "22-shruti", "root": 3, "mode": [0, 4, 9, 13]}}})"),
		    SongSource::NextJson);
		expect(read.key).to_equal(new_song_key());
		expect(deluge::serialization::write_json(*encode(read, built_in_scales()).find("key")))
		    .to_equal(deluge::serialization::write_json(*json_song(
		        R"({"song": {"key": {"tuning": "12-edo", "root": 0, "mode": [0, 2, 4, 5, 7, 9, 11]}}})").find("key")));
	});

	it("treats a missing tuning as 12-EDO", _ {
		const ScaleSettings read =
		    decoded(json_song(R"({"song": {"key": {"root": 5, "mode": [0, 3, 7]}}})"), SongSource::NextJson);
		expect(read.key).to_equal(Key{.mode = PitchClassSet{0, 3, 7}, .root = 5});
	});

	it("ignores an unknown scale id", _ {
		const ScaleSettings read = decoded(
		    json_song(R"({"song": {"scales": {"disabled": ["minor", "noSuchScale"]}}})"), SongSource::NextJson);
		deluge::music::ScaleSet minor_only;
		minor_only.add(deluge::test::preset("minor"));
		expect(read.disabled_scales).to_equal(minor_only);
	});

	it("keeps every scale disabled when the song disables them all, as the song reader always has", _ {
		std::string every;
		for (std::size_t i = 0; i < built_in_scales().size(); ++i) {
			every += std::string{i == 0 ? "" : ", "} + "\"" + std::string{built_in_scales().get(deluge::test::preset_at(i)).id} + "\"";
		}
		const ScaleSettings read = decoded(
		    json_song(R"({"song": {"scales": {"disabled": [)" + every + "]}}}"), SongSource::NextJson);
		expect(static_cast<int>(std::popcount(built_in_scales().bits_of(read.disabled_scales))))
		    .to_equal(static_cast<int>(built_in_scales().size()));
		const ScaleSettings main = decoded(
		    xml_song(R"(<song><scales><disabledPresetScales>65535</disabledPresetScales></scales></song>)"), SongSource::MainXml);
		expect(static_cast<int>(std::popcount(built_in_scales().bits_of(main.disabled_scales))))
		    .to_equal(static_cast<int>(built_in_scales().size()));
	});
});

CPPSPEC_SPEC(song_codec_key)
