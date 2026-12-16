#include "ui/views/oled/menu_cables.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/routing.h"
#include "ui/widgets/oled/values.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::views::oled {

namespace {

/// @name This page's layout, which is legacy's own.
///
/// **The whole page is frame-local**: every row below is measured from the top of the visible panel, which is what
/// `f.origin.y` carries. On the reference geometry (`OLED_MAIN_TOPMOST_PIXEL` is 5) each lands on the canvas row
/// `PatchCableStrength::renderOLED` names, and on the taller panel the page hugs the visible top as one piece:
///
///   * the diagram's first row, `extraY + OLED_MAIN_TOPMOST_PIXEL` -- canvas 6; here the rect's own y of 0,
///     plus `routing_chain`'s internal `+1`;
///   * the number's top, `textY = extraY + OLED_MAIN_TOPMOST_PIXEL + 4` -- canvas 10; here `kValueTextY` = 5,
///     its cursor and tick on frame rows 19-21;
///   * the switch's slot band, `startY = 34` -- canvas 34; here `kPolaritySwitchY` = 29.
///
/// @{

/// @brief The number band's first column. Legacy's number is right-aligned at the panel's edge, and its widest string,
///        `-5000` with the cursor on the hundredths, starts at column 70. Clearing the band from there leaves every
///        column a diagram label can reach on the band's rows, and the diagram itself draws across the whole panel,
///        unclipped as legacy's is (`SIDE LEVEL` runs to column 60).
constexpr int32_t kValueBandX = 70;

/// @brief The number's top row, frame-local (`textY`, `patch_cable_strength.cpp renderOLED`), and its band's
///        height: the 13-row digits, a clear row, and the cursor's and tick's three.
/// @{
constexpr int32_t kValueTextY = 5;
constexpr int32_t kValueBandHeight = gfx::oled::kTextBigSizeY + 4;
/// @}

/// @brief The polarity switch's slot band, frame-local -- legacy's `startY = 34`
///        (`patch_cable_strength.cpp renderOLED`).
///
/// `segmented_switch` inks two rows *above* this one for its bracket (`ui/widgets/oled/routing.h`), so the page's real
/// ink starts at 27; the number's band ends at 21. Five clear rows between them, which is legacy's own gap.
constexpr int32_t kPolaritySwitchY = 29;
/// @}

/// @brief The polarity switch's two slot widths -- `biSlotWidth` / `uniSlotWidth`
///        (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`).
/// @{
constexpr std::array<int32_t, 2> kPolarityWidths{{25, 28}};
constexpr std::array<int32_t, 1> kNoPolarityWidth{{53}};
/// @}

} // namespace

widgets::core::Response menu_cable_strength(widgets::oled::OledFrame& f, const MenuCableStrength& m,
                                            widgets::core::Blink& blink) {
	const gfx::oled::Rect bounds = f.bounds();
	// The diagram: the stage order is legacy's, the cable's own source first.
	widgets::oled::routing_chain(f, gfx::oled::Rect{0, 0, bounds.w, bounds.h},
	                             std::span<const std::string_view>{m.stages.data(), m.stage_count});

	// The polarity switcher. The band's left edge is `bounds.w - 55`, legacy's own `startX` of 73 on a 128-column
	// panel, and its row is `kPolaritySwitchY`, below the number.
	const gfx::oled::Rect switch_area{bounds.w - 55, kPolaritySwitchY, 53, gfx::oled::kTextSpacingY};
	if (m.polarised) {
		static constexpr std::array<std::string_view, 2> kPolarityLabels{{"BI", "UNI"}};
		widgets::oled::segmented_switch(f, switch_area, kPolarityLabels, kPolarityWidths, m.unipolar ? 1 : 0);
	}
	else {
		// A param with no polarity shows only the default one, full width, uninverted.
		widgets::oled::segmented_switch(f, switch_area, std::span<const std::string_view>{&m.only_polarity, 1},
		                                kNoPolarityWidth, -1);
	}

	// The number, right of the diagram.
	const gfx::oled::Rect value_rect{kValueBandX, kValueTextY, bounds.w - kValueBandX, kValueBandHeight};
	(void)widgets::oled::show_cable_strength(f, value_rect, m.value, m.edit_pos, blink, m.tick);
	// The press goes to `patch_cable_strength_chain`, which the scene decides.
	return widgets::oled::select_press(f, /*focused=*/true);
}

} // namespace deluge::ui::views::oled
