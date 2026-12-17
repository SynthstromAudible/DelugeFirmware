#include "ui/views/oled/context_menu.h"
#include "ui/widgets/core/state.h"
#include "unit/ui/views/oled/support/fixtures.h" // IWYU pragma: keep — host: no namespace named 'test' in namespace 'deluge::ui::views::oled'; did you mean simply 'test'?

#include <array>
#include <string_view>
#include <utility>

#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using namespace deluge::ui::views::oled::test;
using deluge::ui::widgets::core::ScrollText;

namespace {

constexpr std::array<std::string_view, 1> kOk{"OK"};
constexpr std::array<std::string_view, 5> kFive{"OFF", "LEFT", "RIGHT", "STEREO", "BALANCED"};
constexpr std::array<std::string_view, 2> kLong{"A LABEL FAR WIDER THAN THE WINDOW", "B"};

constexpr ContextMenuWindow kPlain{.heading = "CLEAR SONG?", .options = kOk};
constexpr ContextMenuWindow kFooter{.heading = "SONG MACROS", .options = kOk, .footer = "FILL"};
constexpr ContextMenuWindow kScrolled{.heading = "AUDIO SOURCE", .options = kFive, .selected = 4, .first = 2};

/// @brief One window drawn on @p rig, its scrollers fresh, and the input it returned.
template <typename Rig>
ContextMenuInput draw(Rig& rig, const ContextMenuWindow& w) {
	ScrollText row{};
	ScrollText footer{};
	return context_menu(rig.frame, w, row, footer);
}

} // namespace

// clang-format off
describe context_menu_v("ui::views::oled::context_menu", $ {
	it("matches its goldens on both panels", _ {
		for (const auto& [name, w] : std::array{std::pair{"plain", kPlain}, std::pair{"footer", kFooter},
		                                         std::pair{"scrolled", kScrolled}}) {
			uitest::Rig48 r48;
			(void)draw(r48, w);
			expect_golden(self, std::string{"ui/views/oled/context_menu_"} + name + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			(void)draw(r64, w);
			expect_golden(self, std::string{"ui/views/oled/context_menu_"} + name + "_64.pbm", r64.pbm());
		}
	});

	it("draws the footer under the rows, and nothing there without one", _ {
		uitest::Rig48 plain;
		(void)draw(plain, kPlain);
		uitest::Rig48 footed;
		(void)draw(footed, {.heading = "CLEAR SONG?", .options = kOk, .footer = "FILL"});
		expect(footed.pbm() == plain.pbm()).to_equal(false);
	});

	it("side-scrolls a selected label wider than the window, from the frame's clock", _ {
		uitest::Rig48 r;
		ScrollText row{};
		ScrollText footer{};
		const ContextMenuWindow w{.heading = "H", .options = kLong};
		r.begin_tick(0);
		(void)context_menu(r.frame, w, row, footer);
		const std::string first = r.pbm();
		r.canvas.clear();
		r.begin_tick(2000);
		(void)context_menu(r.frame, w, row, footer);
		expect(r.pbm() == first).to_equal(false);
	});

	it("claims the select press and BACK and returns them, leaving the turn unclaimed", _ {
		uitest::Rig48 r;
		r.input.turn = 1;
		r.input.select_pressed = true;
		r.input.back_pressed = true;
		const ContextMenuInput in = draw(r, kPlain);
		expect(in).to_equal(ContextMenuInput{.accept = true, .back = true});
		expect(r.ctx.claims.select).to_equal(true);
		expect(r.ctx.claims.back).to_equal(true);
		expect(r.ctx.claims.turn).to_equal(false);
	});

	it("returns nothing when neither press came", _ {
		uitest::Rig48 r;
		expect(draw(r, kPlain)).to_equal(ContextMenuInput{});
	});
});
// clang-format on

DELUGE_SPEC(views_oled_context_menu_spec, context_menu_v)
