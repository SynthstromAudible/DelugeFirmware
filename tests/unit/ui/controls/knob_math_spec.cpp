// clang-format off
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "ui/controls/knob_math.h"
#include "instruments/classic/cables.h"
#include "support/printers/controls_printer.h"
#include <cstdint>

#include <cppspec.hpp>

using namespace deluge;
using namespace deluge::ui::controls;

namespace {
const project::ParamAddress kEngine{.space = project::ParamSpace::ENGINE, .id = plugin::ParamId{7}};
const project::ParamAddress kCable{.space = project::ParamSpace::ENGINE, .id = plugin::ParamId{instruments::classic::kCableDepthFlag | 7}};
const project::ParamAddress kCc{.space = project::ParamSpace::MIDI_CC, .id = plugin::ParamId{21}};
} // namespace

describe knob_math("the gold knob's arithmetic", ${
	it("tells a cable's knob, a MIDI CC's and a param's apart", _{
		expect(knob_kind(kCable)).to_equal(KnobKind::Cable);
		expect(knob_kind(kCc)).to_equal(KnobKind::MidiCc);
		expect(knob_kind(kEngine)).to_equal(KnobKind::Param);
	});
	it("reads a cable's depth as a position in steps of 2^23, and writes it back", _{
		expect(knob_pos_of(kCable, nullptr, 0)).to_equal(-64);
		expect(value_of_knob(kCable, nullptr, 0)).to_equal(64 << 23);
		expect(value_of_knob(kCable, nullptr, 64)).to_equal(1 << 30);
	});
	it("turns a cable's knob down to -192, a MIDI CC's up to 63, a param's within -64..64", _{
		expect(turn(KnobKind::Cable, -190, -10)).to_equal(-192);
		expect(turn(KnobKind::MidiCc, 60, 10)).to_equal(63);
		expect(turn(KnobKind::Param, 60, 10)).to_equal(64);
		expect(turn(KnobKind::Param, -60, -10)).to_equal(-64);
	});
	it("puts a cable's centre at -64, where its depth is 0, and every other knob's at 0", _{
		expect(centre_of(KnobKind::Cable)).to_equal(-64);
		expect(centre_of(KnobKind::Param)).to_equal(0);
		expect(centre_of(KnobKind::MidiCc)).to_equal(0);
	});
	it("stops a turn that crosses or reaches the centre on it, from either side, and lets one leaving it go", _{
		for (const int32_t centre : {0, -64}) {
			expect(stop_at_centre(centre - 1, centre + 2, centre)).to_equal(centre);
			expect(stop_at_centre(centre + 1, centre - 2, centre)).to_equal(centre);
			expect(stop_at_centre(centre - 1, centre, centre)).to_equal(centre);
			expect(stop_at_centre(centre, centre + 3, centre)).to_equal(centre + 3);
			expect(stop_at_centre(centre - 2, centre - 5, centre)).to_equal(centre - 5);
		}
	});
	it("turns a knob that shows its middle onto its centre and no further, and one that does not straight past", _{
		expect(turn(KnobKind::Param, -2, 4, true)).to_equal(0);
		expect(turn(KnobKind::Param, -2, 4, false)).to_equal(2);
		expect(turn(KnobKind::Cable, -66, 4, true)).to_equal(-64);
		expect(turn(KnobKind::Param, 0, 4, true)).to_equal(4);
	});
	it("folds a cable's position onto its indicator, reaching the centre only at 0", _{
		expect(fold_cable(0)).to_equal(64);
		expect(fold_cable(1)).to_equal(65);
		expect(fold_cable(-1)).to_equal(63);
	});
});
// clang-format on

CPPSPEC_SPEC(knob_math)
