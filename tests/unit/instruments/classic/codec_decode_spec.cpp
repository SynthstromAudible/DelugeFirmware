#include "instruments/classic/codec.h"
#include "instruments/classic/composed_state.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/words.h"
#include "plugin/plugin.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/tree.h"
#include "support/printers/plugin_result_printer.h"

#include "instruments/classic/state_access.h"
#include "support/record_state.h"
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "support/test_paths.h"

#include <cppspec.hpp>

using namespace deluge::instruments::classic;

namespace {
std::string read(const std::string& name) {
	std::ifstream in(deluge::test::tests_root() / "unit/instruments/classic/fixtures" / name);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

/// The fixtures' expected states were recorded from the app's reader reading each fixture as a preset into a new song,
/// whose input tick magnitude is 0.
constexpr deluge::plugin::CodecContext kNewSong{.input_tick_magnitude = 0};

/// Decode the fixture's sound into the state a new synth starts with (as recorded beside the fixture), and give the
/// first path where it differs from the state the app's reader produced from the same file.
std::string differenceFor(const std::string& fixture) {
	auto doc = deluge::serialization::parse_xml(read(fixture + ".XML"));
	auto expected = deluge::serialization::parse_json(read(fixture + ".expected.json"));
	if (!doc || !expected) {
		return "the fixture does not parse";
	}
	SoundState state;
	if (!decode(*doc->find("sound"), state, kNewSong)) {
		return "decode failed";
	}
	return deluge::serialization::first_difference(dump_state(state), *expected);
}
} // namespace

// clang-format off
describe codec_decode("the Deluge instrument reads every format a sound was saved in", ${
	it("reads none of the sound forms no release writes", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound ringMod="1" mode="fm" oscillatorReset="0" polyphonic="2"><oscillatorA type="square" note="72"/>)"
		    R"(<fileName>SAMPLES/A.WAV</fileName></sound>)");
		SoundState state;
		expect(decode(*doc->find("sound"), state, kNewSong)).to_have_value();
		expect(synth_mode(state)).to_equal(SynthMode::Fm);
		expect(phase_word(source_retrigger(state, SourceId::B))).to_equal(uint32_t{0}); // as every decode starts it: not freed
		expect(voicing(state).polyphony).to_equal(PolyphonyMode::Poly);
		expect(source_tuning(state, SourceId::A).transpose).to_equal(int16_t{0});
	});
	it("reads a zone only in samples", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound mode="subtractive"><continuous>1</continuous><reversed>1</reversed>)"
		    R"(<osc1 type="sample" fileName="SAMPLES/B.WAV"><zone startSeconds="1" startMilliseconds="20" )"
		    R"(endMilliseconds="80" startSamplePos="5" endSamplePos="900"/></osc1></sound>)");
		SoundState state;
		expect(decode(*doc->find("sound"), state, kNewSong)).to_have_value();
		const std::vector<deluge::instruments::classic::state::SourceRange> ranges = source_ranges(state, SourceId::A);
		expect(ranges.size()).to_equal(size_t{1});
		expect(ranges[0].file_path).to_equal(std::string("SAMPLES/B.WAV"));
		expect(ranges[0].zone.start).to_equal(uint64_t{5});
		expect(ranges[0].zone.end).to_equal(uint64_t{900});
		expect(sample_playback(state, SourceId::A).reversed).to_be_false();
	});
	it("clamps unison to what a sound can play", _ {
		auto doc = deluge::serialization::parse_xml(R"(<sound><unison num="20" detune="70" spread="-3"/></sound>)");
		SoundState state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		expect(static_cast<int32_t>(unison(state).count)).to_equal(8);
		expect(static_cast<int32_t>(unison(state).detune)).to_equal(50);
		expect(static_cast<int32_t>(unison(state).spread)).to_equal(0);
	});
	it("reads a unison of no voices as one (main #5385)", _ {
		auto doc = deluge::serialization::parse_xml(R"(<sound><unison num="0"/></sound>)");
		SoundState state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		expect(static_cast<int32_t>(unison(state).count)).to_equal(1);
	});
	it("holds every tune's cents to a quarter tone either way", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound cents="99"><osc1 type="square" cents="-120"/><osc2 type="sine" cents="51"/></sound>)");
		SoundState state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		expect(static_cast<int32_t>(voicing(state).master.cents)).to_equal(50);
		expect(static_cast<int32_t>(source_tuning(state, SourceId::A).cents)).to_equal(-50);
		expect(static_cast<int32_t>(source_tuning(state, SourceId::B).cents)).to_equal(50);
	});
	it("holds a sample range's cents, its source's moved in, to a quarter tone", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound><osc1 type="sample" cents="40"><sampleRanges><sampleRange rangeTopNote="127" cents="30"/></sampleRanges></osc1></sound>)");
		SoundState state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		const std::vector<deluge::instruments::classic::state::SourceRange> ranges = source_ranges(state, SourceId::A);
		expect(ranges.empty()).to_be_false();
		expect(static_cast<int32_t>(ranges[0].tuning.cents)).to_equal(50);
	});
	it("holds a sample's time-stretch amount to the range its speed table covers", _ {
		constexpr int32_t limit = state::kTimeStretchAmountLimit;
		// 200 and -200 are past int8 too: a reader that narrowed before clamping would wrap them to the other side
		for (const auto [above, below] : {std::pair{60, -60}, std::pair{200, -200}}) {
			auto doc = deluge::serialization::parse_xml(
			    "<sound><osc1 type=\"sample\" timeStretchAmount=\"" + std::to_string(above)
			    + "\"/><osc2 type=\"sample\" timeStretchAmount=\"" + std::to_string(below) + "\"/></sound>");
			SoundState read;
			(void)decode(*doc->find("sound"), read, kNewSong);
			expect(static_cast<int32_t>(sample_playback(read, SourceId::A).time_stretch_amount)).to_equal(limit);
			expect(static_cast<int32_t>(sample_playback(read, SourceId::B).time_stretch_amount)).to_equal(-limit);
		}
	});
	it("reads back a wavetable split into ranges", _ {
		SoundState written;
		deluge::test::set(written, "modulator2/transpose", "0"); // a subtractive sound's file holds no modulators; a read starts them at 0
		written = deluge::test::with_kind(written, SourceId::A, OscType::Wavetable);
		written = with_ranges(std::move(written), SourceId::A,
		                      {deluge::instruments::classic::state::SourceRange{.top_note = 48, .file_path = "WAVETABLES/A.WAV"},
		                       deluge::instruments::classic::state::SourceRange{.top_note = 32767, .file_path = "WAVETABLES/B.WAV"}});
		SoundState read;
		(void)decode(encode(written, kNewSong), read, kNewSong);
		expect(deluge::serialization::first_difference(dump_state(read), dump_state(written))).to_equal(std::string{});
	});
	it("reads a factory preset's compressor tag as the sidechain", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound mode="subtractive"><compressor attack="11" release="22" syncLevel="0"/></sound>)");
		SoundState state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		expect(sound_effects(state).sidechain.attack).to_equal(11);
		expect(sound_effects(state).sidechain.release).to_equal(22);
		expect(is_state_key("compressor")).to_be_false();
	});
	it("reads a filter mode and mod-FX type only where the latest release writes them", _ {
		auto doc = deluge::serialization::parse_xml(R"(<sound mode="subtractive"><lpf mode="12dB"/><fx type="flanger"/></sound>)");
		SoundState state;
		const SoundState fresh = state;
		(void)decode(*doc->find("sound"), state, kNewSong);
		expect(sound_effects(state).filter.lpf_mode).to_equal(sound_effects(fresh).filter.lpf_mode);
		expect(sound_effects(state).mod_fx.type).to_equal(sound_effects(fresh).mod_fx.type);
	});
	it("refuses two ranges with the same top note", _ {
		auto doc = deluge::serialization::parse_xml(read("duplicate_range.XML"));
		SoundState state;
		auto decoded = decode(*doc->find("sound"), state, kNewSong);
		expect(decoded).to_have_error();
		expect(decoded.error_or(deluge::plugin::StateError::NotAMap)).to_equal(deluge::plugin::StateError::DuplicateRange);
	});
});

CPPSPEC_SPEC(codec_decode)
