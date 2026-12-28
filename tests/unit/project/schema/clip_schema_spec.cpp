#include "controls_test_plugins.h"
#include "plugin/types/voice_priority.h"
#include "project/controller_mapping.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/document.h"
#include "project/launch_style.h"
#include "project/schema/clip_schema.h"
#include "project/schema/plugin_nodes.h"
#include "project/sequence_direction.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/song_document_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include <cstdint>
#include <cstdlib>

#include <array>
#include <string>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parse_json;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
/// A record holding only a song document's clips, so the clips are tested alone.
inline constexpr std::array kClipsOnlyFields{kClipsField};
inline constexpr sch::RecordDesc kClipsOnlyDesc = sch::closed_record<kClipsOnlyFields>("clipsOnly");
inline constexpr sch::Schema<SongDocument> kClipsOnly{&kClipsOnlyDesc};

/// The walk's context: the clips' params are a plugin node.
const CleanContext& clean() {
	static const CodecPlugins plugins = test::test_plugins();
	static const CleanContext held{&plugins, 0};
	return held;
}

SongDocument song_with_clips() {
	SongDocument song;
	DocClip& kit = song.clips[4];
	kit.fields.name = "beat";
	kit.fields.loop_length = 384;
	kit.fields.launch_style = LaunchStyle::FILL;
	kit.fields.values.midi_pgm = 3;
	DocNoteRow& row = kit.note_rows.emplace_back();
	row.y = -32768;
	row.bend_range = 12;
	row.sequence_direction = SequenceDirection::OBEY_PARENT;
	song.clip_order.push_back({.id = 4, .in_kit = true});
	DocClip& audio = song.clips[9];
	audio.fields.section = 255;
	DocAudioClip& sample = song.audio_clips[9];
	sample.file_path = "SAMPLES/loop.wav";
	sample.end_pos = 44100;
	sample.reversed = true;
	sample.voice_priority = deluge::plugin::VoicePriority::High;
	song.clip_order.push_back({.id = 9, .audio = true, .arrangement_only = true});
	return song;
}

std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}
} // namespace

// clang-format off
describe clip_schema("the clips' schema", ${
	it("round-trips instrument and audio clips in their order", _ {
		const SongDocument song = song_with_clips();
		const Value written = sch::encode(kClipsOnly, song, clean());
		const auto back = sch::decode(kClipsOnly, *parse_json(write_json(written)), clean());
		expect(back).to_have_value();
		expect(back->value).to_equal(song);
		expect(write_json(sch::encode(kClipsOnly, back->value, clean()))).to_equal(write_json(written));
	});

	it("writes each clip as a record of its kind, its entry's fields first", _ {
		const Value written = sch::encode(kClipsOnly, song_with_clips(), clean());
		const Value& kit = written.find("clips")->items()[0];
		const Value& audio = written.find("clips")->items()[1];
		expect(kit.find("kind")->str()).to_equal(std::string{"instrument"});
		expect(audio.find("kind")->str()).to_equal(std::string{"audio"});
		expect(keys(kit)).to_equal(std::vector<std::string>{"kind", "id", "track", "arrangementOnly", "name",
		    "sequenceDirection", "values", "loopLength", "colourOffset", "launchStyle", "section", "params", "inKit", "noteRows"});
		expect(audio.find("filePath")->str()).to_equal(std::string{"SAMPLES/loop.wav"});
		expect(audio.find("voicePriority")->str()).to_equal(std::string{"high"});
	});

	it("round-trips a legacy audio clip whose priority lies past High, reading it as High", _ {
		const auto root = deluge::serialization::parse_xml(
		    R"(<song><instruments><audioTrack id="3" name="VOX" mode="Looper/FX" inputChannel="left"/></instruments>)"
		    R"(<sessionClips><audioClip id="9" length="96" trackName="VOX" priority="5"/></sessionClips></song>)");
		const SongDocument song = *decode_song(*root, SongSource::MainXml, test::test_plugins());
		expect(song.audio_clips.at(9).voice_priority).to_equal(deluge::plugin::VoicePriority::High);
		const auto back = sch::decode(kClipsOnly, *parse_json(write_json(sch::encode(kClipsOnly, song, clean()))), clean());
		expect(back).to_have_value();
		if (!back) {
			return;
		}
		expect(back->value.audio_clips).to_equal(song.audio_clips);
	});

	it("refuses two clips with one id", _ {
		const auto back = sch::decode(kClipsOnly, *parse_json(
		    R"({"clips": [{"kind": "instrument", "id": 3}, {"kind": "audio", "id": 3}]})"), clean());
		expect(back.error()).to_equal(sch::LoadError{sch::LoadError::Kind::DuplicateId, "clips/1"});
	});

	it("keeps a clip's unknown key with the clip", _ {
		const auto back = sch::decode(kClipsOnly, *parse_json(R"({"clips": [{"kind": "instrument", "id": 3, "glow": 1}]})"), clean());
		expect(back->value.clips.at(3).extras.holds("glow")).to_equal(true);
		expect(sch::encode(kClipsOnly, back->value, clean()).find("clips")->items()[0].find("glow")->str()).to_equal(std::string{"1"});
	});

	it("round-trips generated clips", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const auto checked = sch::test::round_trip(kClipsOnly, sch::test::Generator{seed}.record(kClipsOnlyDesc), clean());
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

DELUGE_SPEC(clip_schema_spec, clip_schema)
