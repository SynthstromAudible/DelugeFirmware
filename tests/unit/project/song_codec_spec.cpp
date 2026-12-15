#include "codec_support.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/write_json.h"
#include "support/printers/groove_printer.h"
#include "support/printers/project_result_printer.h"
#include "support/printers/song_settings_printer.h"
#include "support/scale_presets.h"

#include <cppspec.hpp>

using namespace deluge::project;
using deluge::project::test::both_shapes;
using deluge::serialization::Value;

namespace {
/// @brief What decode sees after a save: wrap @p encoded as a song, write it as JSON and parse it back.
/// @param encoded The Map an encode produced.
/// @return The song element read back from the written JSON.
Value as_song(const Value& encoded) {
	auto root = Value::makeMap();
	root.set("song", encoded);
	return *deluge::serialization::parseJson(deluge::serialization::write_json(root))->find("song");
}
} // namespace

// clang-format off
describe song_codec("the song-level records", ${
	it("round-trips the transport, reading the tick fraction as unsigned", _ {
		Transport t;
		t.samples_per_timer_tick_big = (uint64_t{12} << 32) | 0xFFFFFFFFu;
		t.inside_world_tick_magnitude = 2;
		Transport back;
		expect(decode(as_song(encode(t)), back)).to_have_value();
		expect(back).to_equal(t);
		both_shapes(R"(<song timePerTimerTick="12" timerTickFraction="-1" inputTickMagnitude="2"/>)",
		            R"({"song": {"timePerTimerTick": 12, "timerTickFraction": -1, "inputTickMagnitude": 2}})",
		            [&](const Value& song) {
			Transport read;
			(void)decode(song, read);
			expect(read).to_equal(t);
		});
	});

	it("round-trips the groove at any tick magnitude", _ {
		Groove g{.swing_amount = -20, .swing_interval = deluge::plugin::sync_level_from_index(6)};
		Groove back;
		DecodeContext relative{.input_tick_magnitude = 3};
		expect(decode(as_song(encode(g, 3)), back, relative)).to_have_value();
		expect(back).to_equal(g);
	});

	it("reads a swing interval relative to the tick magnitude", _ {
		both_shapes(R"(<song swingAmount="10" swingInterval="5"/>)",
		            R"({"song": {"swingAmount": 10, "swingInterval": 5}})", [&](const Value& song) {
			Groove relative;
			(void)decode(song, relative, {.input_tick_magnitude = 3});
			expect(deluge::plugin::index_of(relative.swing_interval)).to_equal(3);
		});
	});

	it("keeps the swing interval it holds when a file gives none", _ {
		both_shapes(R"(<song/>)", R"({"song": {}})", [&](const Value& song) {
			Groove g{.swing_amount = 0, .swing_interval = deluge::plugin::sync_level_from_index(6)};
			(void)decode(song, g, {.input_tick_magnitude = 3});
			expect(deluge::plugin::index_of(g.swing_interval)).to_equal(6);
		});
	});

	it("clamps the swing amount after narrowing it, as the reader does", _ {
		both_shapes(R"(<song swingAmount="80"/>)", R"({"song": {"swingAmount": 80}})", [&](const Value& song) {
			Groove g;
			(void)decode(song, g, {});
			expect(static_cast<int>(g.swing_amount)).to_equal(49);
		});
		both_shapes(R"(<song swingAmount="200"/>)", R"({"song": {"swingAmount": 200}})", [&](const Value& song) {
			Groove g;
			(void)decode(song, g, {});
			expect(static_cast<int>(g.swing_amount)).to_equal(-49); // 200 narrows to -56
		});
	});

	it("keeps a value the file lacks", _ {
		both_shapes(R"(<song/>)", R"({"song": {}})", [&](const Value& song) {
			Groove g{.swing_amount = 7, .swing_interval = deluge::plugin::sync_level_from_index(4)};
			Groove before = g;
			(void)decode(song, g, {});
			expect(g).to_equal(before);
			ScaleSettings s;
			s.key.rootNote = 5;
			ScaleSettings sBefore = s;
			(void)decode(song, s);
			expect(s).to_equal(sBefore);
		});
	});

	it("round-trips the scale, and accepts mode notes out of order as addUntrusted does", _ {
		ScaleSettings s;
		s.key.rootNote = 9;
		s.key.modeNotes = deluge::music::PitchClassSet{0, 2, 3, 5, 7, 8, 10};
		s.user_scale_notes = deluge::music::PitchClassSet{0, 4, 7};
		s.disabled_scales.add(deluge::test::preset_at(2));
		ScaleSettings back;
		expect(decode(as_song(encode(s)), back)).to_have_value();
		expect(back).to_equal(s);
		both_shapes(R"(<song><modeNotes><modeNote>0</modeNote><modeNote>4</modeNote><modeNote>2</modeNote></modeNotes></song>)",
		            R"({"song": {"modeNotes": [{"modeNote": 0}, {"modeNote": 4}, {"modeNote": 2}]}})",
		            [&](const Value& song) {
			ScaleSettings read;
			(void)decode(song, read);
			expect(read.key.modeNotes).to_equal(deluge::music::PitchClassSet{0, 4, 5});
		});
	});

	it("round-trips the reverb through one rounding, fixing the old width", _ {
		ReverbSettings r{.room_size = 0.3f, .hpf = 0.1f, .lpf = 0.9f, .damping = 0.5f, .width = 1.0f, .pan = -12,
		                 .sidechain_volume = 5, .sidechain_shape = 6, .sidechain_attack = 7, .sidechain_release = 8,
		                 .sidechain_sync = deluge::plugin::sync_level_from_index(7)};
		DecodeContext at2{.input_tick_magnitude = 2};
		ReverbSettings once;
		(void)decode(as_song(encode(r, 2)), once, at2);
		ReverbSettings twice;
		(void)decode(as_song(encode(once, 2)), twice, at2);
		expect(twice).to_equal(once);
		expect(deluge::plugin::index_of(once.sidechain_sync)).to_equal(7);
		both_shapes(R"(<song width="-2147483648"/>)", R"({"song": {"width": -2147483648}})", [&](const Value& reverb) {
			ReverbSettings read;
			(void)decode(reverb, read, {});
			expect(read.width).to_equal(1.0f);
		});
	});
});

CPPSPEC_SPEC(song_codec)
