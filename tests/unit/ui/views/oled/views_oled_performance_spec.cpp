/// @file
/// @brief The performance view's OLED (`views::oled::performance_display`): the view display, the editing modes' and
///        an FX column's, from literal structs, on both panels.

#include "ui/views/oled/performance.h"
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

using Kind = PerformanceDisplay::Kind;

const std::array<std::pair<const char*, PerformanceDisplay>, 5> kCases{{
    {"view", PerformanceDisplay{.kind = Kind::View, .title = "PERFORMANCE"}},
    {"editing_value",
     PerformanceDisplay{.kind = Kind::Editing, .title = "PERFORMANCE", .mode = "VALUE", .editor = "EDITOR"}},
    {"fx", PerformanceDisplay{.kind = Kind::Fx, .name = "LPF FREQUENCY", .value = "-14"}},
    {"fx_stutter", PerformanceDisplay{.kind = Kind::Fx, .name = "STUTTER", .value = "16ths"}},
    {"fx_name", PerformanceDisplay{.kind = Kind::FxName, .name = "REVERB AMOUNT"}},
}};

} // namespace

// clang-format off
describe views_oled_performance("ui::views::oled::performance_display", $ {
	it("draws each display on both panels", _ {
		for (const auto& [name, d] : kCases) {
			uitest::Rig48 r48;
			performance_display(r48.frame, d);
			expect_golden(self, "ui/views/oled/performance_" + std::string{name} + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			performance_display(r64.frame, d);
			expect_golden(self, "ui/views/oled/performance_" + std::string{name} + "_64.pbm", r64.pbm());
		}
	});

	it("draws the value below the name, so a value change changes the frame", _ {
		uitest::Rig48 a;
		uitest::Rig48 b;
		performance_display(a.frame, PerformanceDisplay{.kind = Kind::Fx, .name = "BASS", .value = "1"});
		performance_display(b.frame, PerformanceDisplay{.kind = Kind::Fx, .name = "BASS", .value = "2"});
		expect(a.pbm()).not_().to_equal(b.pbm());
	});
});
// clang-format on

DELUGE_SPEC(views_oled_performance_spec, views_oled_performance)
