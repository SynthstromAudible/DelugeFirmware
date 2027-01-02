#include "support/frames.h"

#include "support/printers/color_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.row_blink;

using deluge::ui::gfx::Color;

using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;

// clang-format off
describe row_blink_w("ui::widgets::grid::row_blink", $ {
	it("paints the row colour's blur colour on the on phase, and only that pad", _ {
		const Color c{30, 160, 90};
		uitest::GridRig on;
		row_blink(on.frame, 17, 4, c, true);
		expect(on.grid.at(17, 4)).to_equal(c.for_blur());
		expect(on.grid.at(16, 4)).to_equal(Color{});
		expect(on.grid.at(17, 3)).to_equal(Color{});
		expect_golden(self, "ui/widgets/grid/row_blink_on.state", on.state());
	});

	it("leaves the pad as the caller drew it on the off phase", _ {
		const Color normal{12, 34, 56};
		uitest::GridRig off;
		(void)off.frame.pad(17, 4, normal);
		row_blink(off.frame, 17, 4, Color{30, 160, 90}, false);
		expect(off.grid.at(17, 4)).to_equal(normal);
		expect_golden(self, "ui/widgets/grid/row_blink_off.state", off.state());
	});
});
// clang-format on

DELUGE_SPEC(row_blink_spec, row_blink_w)
