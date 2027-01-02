/// @file
/// @brief The menu's whole-page drawings (`views::oled::menu_page`): the envelope and EQ pages from literal structs
/// draw
///        exactly what `envelope_graph` and `eq_graph` draw for the same values (their goldens), and `Kind::None` draws
///        nothing.

#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.column_drawings;
import deluge.ui.views.oled.menu;

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using deluge::ui::views::oled::test::lit_count;
using deluge::ui::widgets::oled::EnvelopeGraph;
namespace uitest = deluge::ui::test;

namespace {

const MenuPage kEnvelope{.kind = MenuPage::Kind::Envelope,
                         .envelope = {.attack = 7,
                                      .decay = 25,
                                      .sustain = 25,
                                      .release = 15,
                                      .mode = EnvelopeGraph::Mode::ADSR,
                                      .attack_k = 2.f,
                                      .decay_k = 4.f,
                                      .release_k = 4.f},
                         .focused = 1};
const MenuPage kEq{.kind = MenuPage::Kind::Eq,
                   .eq = {.bass = 1.f, .treble = 0.2f, .bass_freq = 0.3f, .treble_freq = 0.75f},
                   .focused = 1};

} // namespace

// clang-format off
describe views_oled_menu_pages("ui::views::oled::menu_page", $ {
	it("draws an envelope page as envelope_graph does, on both panels", _ {
		uitest::Rig48 r48;
		menu_page(r48.frame, kEnvelope);
		expect_golden(self, "ui/widgets/envelope_adsr_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		menu_page(r64.frame, kEnvelope);
		expect_golden(self, "ui/widgets/envelope_adsr_64.pbm", r64.pbm());
	});

	it("draws an EQ page as eq_graph does, on both panels", _ {
		uitest::Rig48 r48;
		menu_page(r48.frame, kEq);
		expect_golden(self, "ui/widgets/eq_graph_boost_48.pbm", r48.pbm());
		uitest::Rig64 r64;
		menu_page(r64.frame, kEq);
		expect_golden(self, "ui/widgets/eq_graph_boost_64.pbm", r64.pbm());
	});

	it("draws nothing for a page with no drawing", _ {
		uitest::Rig48 r;
		menu_page(r.frame, MenuPage{});
		expect(lit_count(r)).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(views_oled_menu_pages_spec, views_oled_menu_pages)
