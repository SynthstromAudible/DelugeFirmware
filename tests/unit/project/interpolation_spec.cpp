#include "project/interpolation.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using deluge::project::Interpolation;

// clang-format off
describe interpolation_value("project::Interpolation", ${
	it("steps on both sides by default and for any write but the editor's", _ {
		expect(Interpolation{}).to_equal(Interpolation::step());
		expect(Interpolation::step().ramp_in).to_be_false();
		expect(Interpolation::step().ramp_out).to_be_false();
	});

	it("ramps on both sides when the editor's toggle is on, and steps when it is off", _ {
		expect(Interpolation::from_toggle(true)).to_equal(Interpolation{.ramp_in = true, .ramp_out = true});
		expect(Interpolation::from_toggle(false)).to_equal(Interpolation::step());
	});
});
// clang-format on

DELUGE_SPEC(interpolation_spec, interpolation_value)
