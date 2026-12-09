#include "instruments/classic/cables.h"

#include <cppspec.hpp>

#include <string_view>

using namespace deluge::instruments::classic;

// clang-format off
describe cable_polarity("which cables have a polarity, and the polarity a new cable takes", ${
	it("gives X and Y no polarity and every other source one", _ {
		expect(has_polarity(PatchSource::X)).to_be_false();
		expect(has_polarity(PatchSource::Y)).to_be_false();
		expect(has_polarity(PatchSource::LfoGlobal1)).to_be_true();
		expect(has_polarity(PatchSource::Aftertouch)).to_be_true();
		expect(has_polarity(PatchSource::Sidechain)).to_be_true();
		expect(has_polarity(PatchSource::None)).to_be_true();
	});

	it("fixes aftertouch unipolar and X, Y and the sidechain bipolar", _ {
		expect(*fixed_polarity(PatchSource::Aftertouch)).to_equal(Polarity::Unipolar);
		expect(*fixed_polarity(PatchSource::Sidechain)).to_equal(Polarity::Bipolar);
		expect(*fixed_polarity(PatchSource::X)).to_equal(Polarity::Bipolar);
		expect(*fixed_polarity(PatchSource::Y)).to_equal(Polarity::Bipolar);
	});

	it("leaves every other source to the device's default", _ {
		expect(fixed_polarity(PatchSource::Envelope0).has_value()).to_be_false();
		expect(fixed_polarity(PatchSource::LfoLocal2).has_value()).to_be_false();
		expect(fixed_polarity(PatchSource::Velocity).has_value()).to_be_false();
		expect(fixed_polarity(PatchSource::None).has_value()).to_be_false();
	});

	it("shows a polarity in four letters for the menu's column", _ {
		expect(to_short_string(Polarity::Bipolar)).to_equal(std::string_view("BPLR"));
		expect(to_short_string(Polarity::Unipolar)).to_equal(std::string_view("UPLR"));
	});
});
// clang-format on

CPPSPEC_SPEC(cable_polarity)
