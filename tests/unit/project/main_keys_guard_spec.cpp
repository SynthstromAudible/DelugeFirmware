// Every key in src/project/main_keys.h is one next neither reads nor writes yet. When a port starts reading one, this
// spec fails until the port deletes its row: a kept key and a read key would both be written.
#include "effects/words.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_rules.h"
#include "instruments/classic/words.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/main_keys.h"
#include "serialization/parse_xml.h"

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

import deluge.serialization.value;

using namespace deluge::project;
using deluge::serialization::Value;
namespace classic = deluge::instruments::classic;

namespace {
/// Every key @p value holds at any depth.
void collect_keys(const Value& value, std::set<std::string>& into) {
	if (value.is_map()) {
		for (const auto& [key, child] : value.entries()) {
			into.insert(key);
			collect_keys(child, into);
		}
	}
	else if (value.is_array()) {
		for (const Value& item : value.items()) {
			collect_keys(item, into);
		}
	}
}
/// The listed keys of @p homes (kept as themselves, not ValueOf) found among @p keys.
std::vector<std::string> listed_among(const std::set<std::string>& keys, std::initializer_list<MainKeyHome> homes) {
	std::vector<std::string> found;
	for (const MainKey& row : kMainKeys) {
		const bool home_of = std::ranges::find(homes, row.home) != homes.end();
		if (home_of && row.form != MainKeyForm::ValueOf && keys.contains(std::string{row.key})) {
			found.emplace_back(row.key);
		}
	}
	return found;
}
std::set<std::string> keys_under(const classic::SoundPieces& pieces, std::string_view element) {
	std::set<std::string> keys;
	if (const Value* held = pieces.body.find(element)) {
		collect_keys(*held, keys);
	}
	return keys;
}
const std::vector<std::string> kNone{};
} // namespace

// clang-format off
describe main_keys_guard("main's keys next keeps are keys next neither reads nor writes", ${
	it("a section's encoding holds no listed key", _ {
		std::set<std::string> keys;
		collect_keys(encode_sections(Arrangement{}, MappingTable{}), keys);
		expect(listed_among(keys, {MainKeyHome::Section})).to_equal(kNone);
	});

	it("a sound's encoding holds no listed oscillator, range or modulator key", _ {
		for (classic::SynthMode mode : {classic::SynthMode::Subtractive, classic::SynthMode::Fm,
		                                classic::SynthMode::Ringmod}) {
			const classic::SoundState state = classic::switch_engine(classic::SoundState{}, mode);
			const classic::SoundPieces pieces = classic::encode_pieces(state, {.input_tick_magnitude = 1});
			for (const char* osc : {"osc1", "osc2"}) {
				expect(listed_among(keys_under(pieces, osc), {MainKeyHome::Oscillator, MainKeyHome::SampleRange})).to_equal(kNone);
			}
			for (const char* modulator : {"modulator1", "modulator2"}) {
				expect(listed_among(keys_under(pieces, modulator), {MainKeyHome::Modulator}))
				    .to_equal(kNone);
			}
			std::set<std::string> all;
			for (const Value* piece : {&pieces.head, &pieces.effect_attributes, &pieces.body, &pieces.effect_tags}) {
				collect_keys(*piece, all);
			}
			expect(listed_among(all, {MainKeyHome::Sound, MainKeyHome::Drum, MainKeyHome::Effects,
			                          MainKeyHome::Params})).to_equal(kNone);
		}
	});

	it("a sample oscillator read with main's ranges writes none of their keys", _ {
		const auto root = deluge::serialization::parse_xml(
		    R"(<sound><osc1 type="sample" loopCrossfadeMs="200" rrMode="2"><sampleRanges><sampleRange rangeTopNote="60" velocityRangeMin="1" velocityRangeMax="64" variantVolume="40"><roundRobinAlternates><alternate fileName="a.wav"/></roundRobinAlternates><zone startSamplePos="0" endSamplePos="10"/></sampleRange><sampleRange><zone startSamplePos="0" endSamplePos="10"/></sampleRange></sampleRanges></osc1></sound>)");
		classic::SoundState state;
		expect(classic::decode(*root->find("sound"), state, {.input_tick_magnitude = 1}).has_value()).to_equal(true);
		const classic::SoundPieces pieces = classic::encode_pieces(state, {.input_tick_magnitude = 1});
		expect(listed_among(keys_under(pieces, "osc1"), {MainKeyHome::Oscillator, MainKeyHome::SampleRange}))
		    .to_equal(kNone);
	});

	it("main's values next lacks read as a fallback, so next writes something else", _ {
		const auto root = deluge::serialization::parse_xml(
		    R"(<sound mode="va"><osc1 type="sample" loopMode="4"/></sound>)");
		classic::SoundState state;
		expect(classic::decode(*root->find("sound"), state, {.input_tick_magnitude = 1}).has_value()).to_equal(true);
		const classic::SoundPieces pieces = classic::encode_pieces(state, {.input_tick_magnitude = 1});
		expect(pieces.head.find("mode")->str()).not_().to_equal(std::string{"va"});
		const Value* loop_mode = pieces.body.find("osc1")->find("loopMode");
		expect(loop_mode != nullptr ? loop_mode->str() : std::string{"(none)"})
		    .not_().to_equal(std::string{"4"});
		expect(std::string{deluge::effects::to_string(deluge::effects::parse_lpf_mode("LPG"))})
		    .not_().to_equal(std::string{"LPG"});
		expect(std::string{deluge::effects::to_string(deluge::effects::parse_mod_fx_type("trio"))})
		    .not_().to_equal(std::string{"trio"});
	});
});

CPPSPEC_SPEC(main_keys_guard)
