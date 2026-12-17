#include "effects/words.h"

#include <string_view>

#include <cppspec.hpp>

using namespace deluge::effects;

// clang-format off
describe effect_words("the effects' words as a file writes them", ${
	it("names every filter mode as a file writes it", _ {
		expect(to_string(LpfMode::Transistor12dB)).to_equal(std::string_view("12dB"));
		expect(to_string(LpfMode::Transistor24dB)).to_equal(std::string_view("24dB"));
		expect(to_string(LpfMode::Transistor24dBDrive)).to_equal(std::string_view("24dBDrive"));
		expect(to_string(LpfMode::SvfBand)).to_equal(std::string_view("SVF_Band"));
		expect(to_string(LpfMode::SvfNotch)).to_equal(std::string_view("SVF_Notch"));
		expect(to_string(LpfMode::Off)).to_equal(std::string_view("Off"));
		expect(to_string(HpfMode::SvfBand)).to_equal(std::string_view("SVF_Band"));
		expect(to_string(HpfMode::SvfNotch)).to_equal(std::string_view("SVF_Notch"));
		expect(to_string(HpfMode::HpLadder)).to_equal(std::string_view("HPLadder"));
		expect(to_string(HpfMode::Off)).to_equal(std::string_view("Off"));
		expect(parse_lpf_mode("nonsense")).to_equal(LpfMode::Off);
		expect(parse_hpf_mode("nonsense")).to_equal(HpfMode::Off);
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
