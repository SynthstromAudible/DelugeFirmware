/// @file
/// @brief The audio track's record-source page (`views::oled::menu_output_source`): the track's type and name at
///        legacy's rows, or the empty line, from a literal struct; a press reported as `entered`.

#include "ui/views/oled/menu_output_source.h"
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

const std::array<std::pair<const char*, MenuOutputSource>, 3> kCases{{
    {"track",
     MenuOutputSource{.title = "RECORD FROM", .has_track = true, .empty = "No track", .type = "SYNTH", .name = "LEAD"}},
    {"long_name", MenuOutputSource{.title = "RECORD FROM",
                                   .has_track = true,
                                   .empty = "No track",
                                   .type = "KIT",
                                   .name = "A VERY LONG TRACK NAME INDEED"}},
    {"no_track", MenuOutputSource{.title = "RECORD FROM", .has_track = false, .empty = "No track"}},
}};

} // namespace

// clang-format off
describe views_oled_menu_output_source("ui::views::oled::menu_output_source", $ {
	it("draws each case on both panels", _ {
		for (const auto& [name, m] : kCases) {
			uitest::Rig48 r48;
			(void)menu_output_source(r48.frame, m);
			expect_golden(self, "ui/views/oled/menu_output_source_" + std::string{name} + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			(void)menu_output_source(r64.frame, m);
			expect_golden(self, "ui/views/oled/menu_output_source_" + std::string{name} + "_64.pbm", r64.pbm());
		}
	});

	it("reports a press as entered and leaves the turn unclaimed", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.select_pressed = true;
		const widgets::core::Response resp = menu_output_source(r.frame, kCases[0].second);
		expect(resp.entered).to_be_true();
		expect(r.ctx.claims.turn).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_output_source_spec, views_oled_menu_output_source)
