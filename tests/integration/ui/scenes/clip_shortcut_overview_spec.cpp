/// @file
/// @brief The clip view's SHIFT shortcut overview on a kit's own table: the arp rate pad after a menu close and once a
///        press latches.

#include "board_layout.hpp"
#include "util/menu_entry.h"

#include "support/clip_overview_cases.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace spec = deluge::ui::scenes::spec;
namespace clip_overview = deluge::ui::scenes::spec::clip_overview;

namespace {

/// @brief The overview as main's `renderClipShortcutsOverview` drew it into the pad image: the colours, and every main
///        pad occupied.
void render_overview(Color image[][kDisplayWidth + kSideBarWidth],
                     uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	Color colours[kDisplayHeight][kDisplayWidth]{};
	deluge::gui::ui::clipShortcutsOverviewColours(colours);
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			image[y][x] = colours[y][x];
			occupancyMask[y][x] = 64;
		}
	}
}

} // namespace

// clang-format off
describe clip_shortcut_overview("the clip view's SHIFT shortcut overview paints what main's paints", $ {

	it("lights the arp rate pad on a kit's own table right after a menu close and darkens it once a press latches", _ {
		// Main's `arpeggiator::Rate` asks `editingKitAffectEntire()`, which reads the latch, not the clip.
		const auto arp_rate_pad = [](clip_overview::Case c) {
			clip_overview::RootGuard root;
			(void)clip_overview::set_up(c);
			Color got[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			uint8_t gotOccupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			render_overview(got, gotOccupancy);
			return clip_overview::rgb_text(got[0][11]);
		};
		expect(arp_rate_pad(clip_overview::Case::KitAffectEntireUnlatched)).not_().to_equal(std::string{"0,0,0"});
		expect(arp_rate_pad(clip_overview::Case::KitAffectEntire)).to_equal(std::string{"0,0,0"});
	});

});

describe clip_shortcut_overview_reference_rows("the clip view's shortcut overview: the reference rows", $ {
});
// clang-format on

DELUGE_SPEC(clip_shortcut_overview_spec, clip_shortcut_overview, clip_shortcut_overview_reference_rows)
