/// @file
/// @brief The menu's DX7 parameter page (`views::oled::menu_dx_param`): each layout from a literal struct, never the
///        patch or the turn, and a press reported as `entered`.

#include "ui/views/oled/menu_dx.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
namespace uitest = deluge::ui::test;

namespace {

using Layout = MenuDxParam::Layout;

/// A small stand-in for an algorithm diagram: the view draws whatever bitmap it is handed.
constexpr std::array<uint8_t, 16> kDiagram{0xFF, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0xFF,
                                           0x00, 0x3C, 0x24, 0x24, 0x24, 0x24, 0x3C, 0x00};

MenuDxParam page(Layout layout) {
	MenuDxParam m{};
	m.title = "OP1 ENV RATE 2";
	m.layout = layout;
	for (size_t i = 0; i < m.op.size(); i++) {
		m.op[i] = static_cast<uint8_t>(10 + i * 3);
	}
	m.op[17] = 1; // fixed
	m.op[20] = 3; // a detune of -4
	m.lfo = {35, 0, 99, 7, 1, 2, 3};
	m.curves = {"-LIN", "+EXP"};
	m.lfo_shape = "SINE";
	switch (layout) {
	case Layout::Number:
		m.number = 7;
		m.number_digits = 2;
		break;
	case Layout::Envelope:
		m.selected = 5;
		break;
	case Layout::Scaling:
		m.selected = 8; // the breakpoint
		break;
	case Layout::Sensitivity:
		m.selected = 14;
		break;
	case Layout::Tuning:
		m.selected = 20;
		break;
	case Layout::Lfo:
		m.selected = 5;
		break;
	case Layout::Algorithm:
		m.algorithm = 29;
		m.diagram = MenuDxGraphic{.data = kDiagram, .x = 40, .y = 24, .width = 8, .height = 16, .num_bytes_tall = 2};
		break;
	case Layout::None:
		break;
	}
	return m;
}

constexpr std::array<std::pair<Layout, const char*>, 8> kLayouts{{
    {Layout::None, "none"},
    {Layout::Number, "number"},
    {Layout::Envelope, "envelope"},
    {Layout::Scaling, "scaling"},
    {Layout::Sensitivity, "sensitivity"},
    {Layout::Tuning, "tuning"},
    {Layout::Lfo, "lfo"},
    {Layout::Algorithm, "algorithm"},
}};

} // namespace

// clang-format off
describe views_oled_menu_dx_param("ui::views::oled::menu_dx_param", $ {
	it("draws each layout on both panels", _ {
		for (const auto& [layout, name] : kLayouts) {
			uitest::Rig48 r48;
			(void)menu_dx_param(r48.frame, page(layout));
			expect_golden(self, "ui/views/oled/menu_dx_param_" + std::string{name} + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			(void)menu_dx_param(r64.frame, page(layout));
			expect_golden(self, "ui/views/oled/menu_dx_param_" + std::string{name} + "_64.pbm", r64.pbm());
		}
	});

	it("draws the title alone with no patch", _ {
		uitest::Rig48 none;
		uitest::Rig48 envelope;
		(void)menu_dx_param(none.frame, page(Layout::None));
		(void)menu_dx_param(envelope.frame, page(Layout::Envelope));
		expect(none.pbm()).not_().to_equal(envelope.pbm());
	});

	it("draws the shown param inverted", _ {
		uitest::Rig48 a;
		uitest::Rig48 b;
		MenuDxParam m = page(Layout::Envelope);
		(void)menu_dx_param(a.frame, m);
		m.selected = 2;
		(void)menu_dx_param(b.frame, m);
		expect(a.pbm()).not_().to_equal(b.pbm());
	});

	it("leaves the turn and the horizontal tick unclaimed, and reports a press", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.horizontal = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_dx_param(r.frame, page(Layout::Tuning));
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
		expect(r.ctx.claims.horizontal).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_dx_param_spec, views_oled_menu_dx_param)
