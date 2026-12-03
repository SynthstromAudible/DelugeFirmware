#include "support/frames.h"
#include "ui/widgets/grid/row_blink.h"
#include "unit/ui/gfx/support/golden.h"

#include "cppspec.hpp"

#include "support/printers/rgb_printer.h"
#include "support/spec_main.h"
#include <cstdint>

using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;

// clang-format off
describe row_blink_w("ui::widgets::grid::row_blink", $ {
	it("is the audition colour on the flash's on phase and black on its off phase", _ {
		const RGB c{30, 160, 90};
		expect(row_blink_colour(c, true)).to_equal(c);
		expect(row_blink_colour(c, false)).to_equal(RGB{});
	});

	it("paints only the one pad", _ {
		const RGB c{30, 160, 90};
		uitest::GridRig on;
		row_blink(on.frame, 17, 4, c, true);
		expect(on.grid.at(17, 4)).to_equal(c);
		expect(on.grid.at(16, 4)).to_equal(RGB{});
		expect(on.grid.at(17, 3)).to_equal(RGB{});
		expect_golden(self, "ui/widgets/grid/row_blink_on.state", on.state());
		uitest::GridRig off;
		row_blink(off.frame, 17, 4, c, false);
		expect(off.grid.at(17, 4)).to_equal(RGB{});
		expect_golden(self, "ui/widgets/grid/row_blink_off.state", off.state());
	});
});
// clang-format on

DELUGE_SPEC(row_blink_spec, row_blink_w)
