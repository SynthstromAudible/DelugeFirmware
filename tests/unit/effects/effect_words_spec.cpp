#include "effects/words.h"

#include <cppspec.hpp>
#include <string_view>

using namespace deluge::effects;

// clang-format off
describe effect_words("the effects' words as a file writes them", ${
	it("names every filter mode and reads each name back", _ {
		for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB, FilterMode::TRANSISTOR_24DB_DRIVE,
		                        FilterMode::SVF_BAND, FilterMode::SVF_NOTCH, FilterMode::HPLADDER, FilterMode::OFF}) {
			expect(parse_filter_mode(to_string(mode))).to_equal(mode);
		}
		expect(to_string(FilterMode::TRANSISTOR_24DB_DRIVE)).to_equal(std::string_view("24dBDrive"));
		expect(parse_filter_mode("nonsense")).to_equal(FilterMode::OFF);
	});
	it("names every filter route", _ {
		expect(to_string(FilterRoute::LowToHigh)).to_equal(std::string_view("L2H"));
		expect(to_string(FilterRoute::Parallel)).to_equal(std::string_view("PARA"));
		expect(to_string(FilterRoute::HighToLow)).to_equal(std::string_view("H2L"));
		expect(parse_filter_route("nonsense")).to_equal(FilterRoute::Parallel);
	});
	it("names every delay type and reads each name back", _ {
		expect(to_string(DelayType::Off)).to_equal(std::string_view("off"));
		expect(to_string(DelayType::Digital)).to_equal(std::string_view("digital"));
		expect(to_string(DelayType::Analog)).to_equal(std::string_view("analog"));
		for (DelayType type : {DelayType::Off, DelayType::Digital, DelayType::Analog}) {
			expect(parse_delay_type(to_string(type))).to_equal(type);
		}
		expect(parse_delay_type("nonsense")).to_equal(DelayType::Digital);
	});
	it("steps a delay's type as its feedback knob's press does: digital, analog, off, digital", _ {
		expect(next_delay_type(DelayType::Digital)).to_equal(DelayType::Analog);
		expect(next_delay_type(DelayType::Analog)).to_equal(DelayType::Off);
		expect(next_delay_type(DelayType::Off)).to_equal(DelayType::Digital);
	});
	it("names every mod-FX type, as old files spell them", _ {
		expect(to_string(ModFxType::Warble)).to_equal(std::string_view("TapeWarble"));
		expect(to_string(ModFxType::ChorusStereo)).to_equal(std::string_view("StereoChorus"));
		expect(to_string(ModFxType::Grain)).to_equal(std::string_view("grainFX"));
		expect(to_string(ModFxType::None)).to_equal(std::string_view("none"));
		for (ModFxType type : {ModFxType::None, ModFxType::Flanger, ModFxType::Chorus, ModFxType::Phaser,
		                       ModFxType::ChorusStereo, ModFxType::Warble, ModFxType::Dimension, ModFxType::Grain}) {
			expect(parse_mod_fx_type(to_string(type))).to_equal(type);
		}
		expect(parse_mod_fx_type("nonsense")).to_equal(ModFxType::None);
	});
});

CPPSPEC_SPEC(effect_words)
