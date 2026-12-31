#include "support/frames.h"

#include "support/printers/color_printer.h"
#include <array>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.instance_row;

using deluge::ui::gfx::Color;

using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;
namespace palette = deluge::ui::gfx::colors;

// The shades are spelled as the colour's own steps (`colour.dim(3)`, `colour.for_blur().dim(3)`, `colour.dim(2)`,
// `colour.dim(4)`), never as literals a port could drift from. The dragged span is the instance's ghost: head, the
// square after it left as the row had it, the rest `for_tail()`.

namespace {
constexpr Color kSection = Color{0, 200, 80};
const Color kWhite = Color::monochrome(128);
} // namespace

// clang-format off
describe instance_row_w("ui::widgets::grid instance_row", $ {
	it("paints a session instance's head, its loop starts and its body in their shades", _ {
		uitest::GridRig r;
		InstanceSpan s{.head = 2, .end = 8, .colour = kSection, .fill = InstanceFill::Session};
		s.loop_starts.set(5);
		const std::array spans{s};
		instance_row(r.frame, 3, InstanceRow{.spans = spans});
		expect(r.grid.at(1, 3)).to_equal(palette::black);
		expect(r.grid.at(2, 3)).to_equal(kSection);
		expect(r.grid.at(3, 3)).to_equal(kSection.for_blur().dim(3));
		expect(r.grid.at(5, 3)).to_equal(kSection.dim(3));
		expect(r.grid.at(7, 3)).to_equal(kSection.for_blur().dim(3));
		expect(r.grid.at(8, 3)).to_equal(palette::black);
		expect_golden(self, "ui/widgets/grid/instance_row_session.state", r.state());
	});

	it("paints an arrangement-only instance white, its loop starts brighter, and an empty one as a preview", _ {
		uitest::GridRig r;
		InstanceSpan only{.head = 0, .end = 4, .colour = kWhite, .fill = InstanceFill::ArrangementOnly};
		only.loop_starts.set(2);
		const InstanceSpan empty{.head = 6, .end = 9, .colour = kWhite, .fill = InstanceFill::Empty};
		const std::array spans{only, empty};
		instance_row(r.frame, 0, InstanceRow{.spans = spans});
		expect(r.grid.at(0, 0)).to_equal(kWhite);
		expect(r.grid.at(1, 0)).to_equal(kWhite.dim(4));
		expect(r.grid.at(2, 0)).to_equal(kWhite.dim(2));
		expect(r.grid.at(6, 0)).to_equal(kWhite);
		expect(r.grid.at(7, 0)).to_equal(kWhite.dim(4));
		expect(r.grid.at(9, 0)).to_equal(palette::black);
		expect_golden(self, "ui/widgets/grid/instance_row_white.state", r.state());
	});

	it("draws no head for an instance that starts left of the screen", _ {
		uitest::GridRig r;
		const std::array spans{InstanceSpan{.head = -3, .end = 2, .colour = kSection, .fill = InstanceFill::Session}};
		instance_row(r.frame, 1, InstanceRow{.spans = spans});
		expect(r.grid.at(0, 1)).to_equal(kSection.for_blur().dim(3));
		expect(r.grid.at(1, 1)).to_equal(kSection.for_blur().dim(3));
		expect(r.grid.at(2, 1)).to_equal(palette::black);
	});

	it("draws the dragged instance over the row, blurred off its square, and nothing of it in its blink's off phase", _ {
		uitest::GridRig lit;
		const DraggedSpan d{.head = 4, .end = 7, .colour = kSection, .on_square = false, .lit = true};
		instance_row(lit.frame, 2, InstanceRow{.spans = {}, .dragged = d});
		expect(lit.grid.at(4, 2)).to_equal(kSection.for_blur());
		expect(lit.grid.at(5, 2)).to_equal(palette::black);
		expect(lit.grid.at(6, 2)).to_equal(kSection.for_tail());
		expect(lit.grid.at(7, 2)).to_equal(palette::black);
		expect_golden(self, "ui/widgets/grid/instance_row_dragged.state", lit.state());
		uitest::GridRig dark;
		instance_row(dark.frame, 2, InstanceRow{.spans = {}, .dragged = DraggedSpan{.head = 4, .end = 7,
		                                                                            .colour = kSection, .lit = false}});
		expect(dark.grid.at(4, 2)).to_equal(palette::black);
	});

	it("leaves the square after the dragged head as the row had it and blacks the instances it covers when dark", _ {
		const InstanceSpan under{.head = 0, .end = 16, .colour = kWhite, .fill = InstanceFill::Empty};
		const std::array spans{under};
		uitest::GridRig lit;
		instance_row(lit.frame, 0, InstanceRow{.spans = spans, .dragged = DraggedSpan{.head = 2, .end = 6,
		                                                                              .colour = kSection}});
		expect(lit.grid.at(2, 0)).to_equal(kSection);
		expect(lit.grid.at(3, 0)).to_equal(kWhite.dim(4));
		expect(lit.grid.at(4, 0)).to_equal(kSection.for_tail());
		expect(lit.grid.at(5, 0)).to_equal(kSection.for_tail());
		expect(lit.grid.at(6, 0)).to_equal(kWhite.dim(4));
		uitest::GridRig dark;
		instance_row(dark.frame, 0, InstanceRow{.spans = spans, .dragged = DraggedSpan{.head = 2, .end = 6,
		                                                                               .colour = kSection, .lit = false}});
		expect(dark.grid.at(2, 0)).to_equal(palette::black);
		expect(dark.grid.at(5, 0)).to_equal(palette::black);
		expect(dark.grid.at(6, 0)).to_equal(kWhite.dim(4));
	});

	it("clamps a dragged span that starts left of the screen or runs past the right edge", _ {
		uitest::GridRig r;
		instance_row(r.frame, 0, InstanceRow{.spans = {}, .dragged = DraggedSpan{.head = -2, .end = 20,
		                                                                         .colour = kSection}});
		expect(r.grid.at(0, 0)).to_equal(kSection);
		expect(r.grid.at(1, 0)).to_equal(palette::black);
		expect(r.grid.at(2, 0)).to_equal(kSection.for_tail());
		expect(r.grid.at(15, 0)).to_equal(kSection.for_tail());
	});

	it("keeps a short ghost's tail shade inside its end, the row's own squares past it", _ {
		const std::array spans{InstanceSpan{.head = 0, .end = 16, .colour = kWhite, .fill = InstanceFill::Empty}};
		uitest::GridRig two;
		instance_row(two.frame, 0, InstanceRow{.spans = {}, .dragged = DraggedSpan{.head = 1, .end = 3,
		                                                                           .colour = kSection}});
		expect(two.grid.at(1, 0)).to_equal(kSection);
		expect(two.grid.at(2, 0)).to_equal(palette::black);
		expect(two.grid.at(3, 0)).to_equal(palette::black);
		expect(two.grid.at(4, 0)).to_equal(palette::black);
		uitest::GridRig three;
		instance_row(three.frame, 0, InstanceRow{.spans = spans, .dragged = DraggedSpan{.head = 1, .end = 4,
		                                                                                .colour = kSection}});
		expect(three.grid.at(3, 0)).to_equal(kSection.for_tail());
		expect(three.grid.at(4, 0)).to_equal(kWhite.dim(4));
	});

	it("ignores loop starts on an empty instance", _ {
		uitest::GridRig r;
		InstanceSpan e{.head = 1, .end = 5, .colour = kWhite, .fill = InstanceFill::Empty};
		e.loop_starts.set(3);
		const std::array spans{e};
		instance_row(r.frame, 0, InstanceRow{.spans = spans});
		expect(r.grid.at(3, 0)).to_equal(kWhite.dim(4));
	});

	it("draws nothing of a lit ghost whose head is off the right edge", _ {
		uitest::GridRig r;
		instance_row(r.frame, 0, InstanceRow{.spans = {}, .dragged = DraggedSpan{.head = 16, .end = 20,
		                                                                         .colour = kSection}});
		for (int32_t x = 0; x < kInstanceRowColumns; x++) {
			expect(r.grid.at(x, 0)).to_equal(palette::black);
		}
	});

	it("draws a ghost over an instance that starts left of the screen", _ {
		const std::array spans{InstanceSpan{.head = -3, .end = 6, .colour = kWhite, .fill = InstanceFill::Empty}};
		uitest::GridRig r;
		instance_row(r.frame, 0, InstanceRow{.spans = spans, .dragged = DraggedSpan{.head = 0, .end = 3,
		                                                                            .colour = kSection}});
		expect(r.grid.at(0, 0)).to_equal(kSection);
		expect(r.grid.at(1, 0)).to_equal(kWhite.dim(4));
		expect(r.grid.at(2, 0)).to_equal(kSection.for_tail());
		expect(r.grid.at(5, 0)).to_equal(kWhite.dim(4));
	});
});
// clang-format on

DELUGE_SPEC(instance_row_spec, instance_row_w)
