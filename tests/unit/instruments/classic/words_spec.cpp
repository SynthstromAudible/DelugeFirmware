#include "instruments/classic/words.h"

#include <string>

#include <cppspec.hpp>

using namespace deluge::instruments::classic;

// clang-format off
describe words("the Deluge instrument's words and their file names", ${
	it("names every oscillator type as files do, and reads unknown names as a triangle", _ {
		for (OscType t : {OscType::Sine, OscType::Triangle, OscType::Square, OscType::AnalogSquare, OscType::Saw,
		                  OscType::AnalogSaw2, OscType::Supersaw, OscType::Wavetable, OscType::Sample, OscType::Dx7,
		                  OscType::InputL, OscType::InputR, OscType::InputStereo}) {
			expect(parse_osc_type(to_string(t))).to_equal(t);
		}
		expect(std::string(to_string(OscType::AnalogSaw2))).to_equal(std::string("analogSaw"));
		expect(std::string(to_string(OscType::Supersaw))).to_equal(std::string("supersaw"));
		expect(parse_osc_type("nonsense")).to_equal(OscType::Triangle);
	});

	it("reads polyphony only by its words: the pre-2017 numbers and anything else are poly", _ {
		expect(parse_polyphony_mode("0")).to_equal(PolyphonyMode::Poly);
		expect(parse_polyphony_mode("2")).to_equal(PolyphonyMode::Poly);
		expect(parse_polyphony_mode("anything")).to_equal(PolyphonyMode::Poly);
		expect(std::string(to_string(PolyphonyMode::Poly))).to_equal(std::string("poly"));
	});

	it("names synth modes and LFO shapes, defaulting as files have always read", _ {
		expect(parse_synth_mode(to_string(SynthMode::Fm))).to_equal(SynthMode::Fm);
		expect(parse_synth_mode("other")).to_equal(SynthMode::Subtractive);
		expect(std::string(to_string(LFOType::SampleAndHold))).to_equal(std::string("sah"));
		expect(parse_lfo_type("rwalk")).to_equal(LFOType::RandomWalk);
		expect(parse_lfo_type("other")).to_equal(LFOType::Triangle);
	});
});

CPPSPEC_SPEC(words)
