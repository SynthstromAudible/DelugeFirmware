/// @file
/// @brief The menu's readout page (`views::oled::menu_readout`): a title and one big centred line, from a literal
///        struct, and a press reported as `entered`.

#include "ui/views/oled/menu_readout.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include <array>
#include <string>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
namespace uitest = deluge::ui::test;

namespace {

const std::array<std::pair<const char*, MenuReadout>, 4> kCases{{
    {"version", MenuReadout{.title = "FIRMWARE VERSION", .text = "c1.3.0"}},
    {"battery_full", MenuReadout{.title = "BATTERY LEVEL", .text = "100% (4200mV) FULL"}},
    {"battery_charging", MenuReadout{.title = "BATTERY LEVEL", .text = "54% (3470mV) CHG"}},
    {"overlong", MenuReadout{.title = "FIRMWARE VERSION", .text = "community-9.9.9-a-very-long-build-tag"}},
}};

} // namespace

// clang-format off
describe views_oled_menu_readout("ui::views::oled::menu_readout", $ {
	it("draws each case on both panels", _ {
		for (const auto& [name, m] : kCases) {
			uitest::Rig48 r48;
			(void)menu_readout(r48.frame, m);
			expect_golden(self, "ui/views/oled/menu_readout_" + std::string{name} + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			(void)menu_readout(r64.frame, m);
			expect_golden(self, "ui/views/oled/menu_readout_" + std::string{name} + "_64.pbm", r64.pbm());
		}
	});

	it("reports a press as entered and leaves the turn unclaimed", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_readout(r.frame, kCases[0].second);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_readout_spec, views_oled_menu_readout)
