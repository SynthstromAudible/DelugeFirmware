#include "instruments/classic/codec.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "plugin/plugin.h"
#include "serialization/parse_xml.h"
#include "serialization/tree.h"

#include "support/record_state.h"
#include <string>
#include <vector>

#include <cppspec.hpp>

import deluge.serialization.value;

using namespace deluge::instruments::classic;
using deluge::serialization::Value;

namespace {
constexpr deluge::plugin::CodecContext kContext{.input_tick_magnitude = 0};
std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> out;
	for (const auto& [key, value] : map.entries()) {
		out.push_back(key);
	}
	return out;
}
} // namespace

// clang-format off
describe slot_from_state("a slot rebuilt from a state", ${
	it("replaces the instrument's keys and keeps every other entry in place", _ {
		const Value slot = *deluge::serialization::parse_xml(R"(<sound polyphonic="mono" lpfMode="24dB"
			mode="subtractive"><defaultParams volume="0x00000000" /><unison num="1" detune="8" spread="0" />
			<arpeggiator mode="off" /></sound>)")->find("sound");
		SoundState state;
		deluge::test::set(state, "polyphonic", to_string(PolyphonyMode::Poly));
		deluge::test::set(state, "unison/num", "3");
		const Value rebuilt = with_state(slot, state, kContext);
		expect(*deluge::serialization::text_of(rebuilt.find("polyphonic"))).to_equal(std::string("poly"));
		expect(*deluge::serialization::text_of(rebuilt.find("unison")->find("num"))).to_equal(std::string("3"));
		expect(*deluge::serialization::text_of(rebuilt.find("lpfMode"))).to_equal(std::string("24dB"));
		expect(rebuilt.find("defaultParams")).not_().to_be_null();
		expect(rebuilt.find("arpeggiator")).not_().to_be_null();
		// the kept entries stay in their order around the instrument's
		const auto order = keys(rebuilt);
		expect(order[0]).to_equal(std::string("polyphonic"));
		expect(order[1]).to_equal(std::string("lpfMode"));
		expect(order[2]).to_equal(std::string("mode"));
	});

	it("drops an instrument key the state no longer writes, and appends one it now does", _ {
		const Value slot = *deluge::serialization::parse_xml(R"(<sound mode="fm" transpose="3">
			<modulator1 transpose="0" /><modulator2 transpose="0" /></sound>)")->find("sound");
		SoundState state; // subtractive, transpose 0: no modulators, no transpose
		const Value rebuilt = with_state(slot, state, kContext);
		expect(rebuilt.find("modulator1")).to_be_null();
		expect(rebuilt.find("transpose")).to_be_null();
		expect(rebuilt.find("osc1")).not_().to_be_null(); // appended
	});

	it("drops a factory preset's compressor tag, so a re-decode reads the sidechain it holds", _ {
		const Value slot = *deluge::serialization::parse_xml(
		                        R"(<sound mode="subtractive"><compressor attack="11" release="22" /></sound>)")
		                        ->find("sound");
		SoundState state;
		expect(decode(slot, state, kContext).has_value()).to_be_true();
		const Value rebuilt = with_state(slot, state, kContext);
		expect(rebuilt.find("compressor")).to_be_null();
		expect(rebuilt.find("sidechain")).not_().to_be_null();
		SoundState again;
		expect(decode(rebuilt, again, kContext).has_value()).to_be_true();
		expect(sound_effects(again).sidechain.attack).to_equal(11);
	});
	it("leaves the encoding's keys equal to a fresh encode", _ {
		SoundState state;
		deluge::test::set(state, "unison/detune", "12");
		const Value rebuilt = with_state(Value::make_map(), state, kContext);
		expect(deluge::serialization::first_difference(rebuilt, encode(state, kContext))).to_equal(std::string{});
	});
});

CPPSPEC_SPEC(slot_from_state)
