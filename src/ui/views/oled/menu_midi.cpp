#include "ui/views/oled/menu_midi.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/scroll_text.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/values.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace deluge::ui::views::oled {

namespace {

/// @brief The first of `drawPixelsForOled`'s three text rows, in @p f's frame-local coordinates.
///
/// Two corrections stacked, both recorded in `ui/widgets/core/metrics.h` rather than as literals here:
///
///   * `kMidiCommandRowY48` / `kMidiCommandRowY64` -- legacy's literal canvas row 20 minus the panel's own
///     `visible_top`, which the frame's origin already carries. It is a *pair* because `visible_top` is 5 on the
///     48-row panel and 0 on a 64-row one. Selected from `Style::menu_base_y`, the profile value
///     `widgets::oled::output_name` picks its own 48/64 pair with (`ui/widgets/oled/misc.cpp`) -- never from the
///     framebuffer's height, so a mismatched (Style, Geometry) pair cannot disagree.
///   * `kApple7Height7YAdjust` -- legacy draws these rows at `kTextSizeYUpdated` (7), which selects the Apple face's
///     height-7 variant; `FontId::Apple7` is the height-9 one, which draws the same glyphs one row lower. Laying the
///     rect one row high cancels that.
int32_t command_row0_y(const widgets::oled::OledFrame& f) {
	const bool tall = f.style.menu_base_y == widgets::core::kMenuBaseY64;
	return (tall ? widgets::core::kMidiCommandRowY64 : widgets::core::kMidiCommandRowY48)
	       + widgets::core::kApple7Height7YAdjust;
}

} // namespace

widgets::core::Response menu_midi_command(widgets::oled::OledFrame& f, const MenuMidiCommand& m,
                                          widgets::core::ScrollText& scroll) {
	widgets::oled::title(f, m.title);

	const int32_t row0_y = command_row0_y(f);
	const int32_t row_h = f.style.row_height;
	const int32_t spacing = widgets::oled::spacing_x_for(f.style.row_font);
	const auto row = [&](int32_t i, int32_t x) {
		return gfx::oled::Rect{x, row0_y + i * row_h, f.bounds().w - x, row_h};
	};
	const widgets::oled::TextStyle ts{.font = f.style.row_font};

	if (!m.assigned) {
		widgets::oled::text(f, row(0, 0), m.unassigned, ts);
	}
	else {
		// Row 0: the device, drawn and handed to `OLED::setupSideScroller` across the full panel width in legacy;
		// `scroll_text` does both in one call.
		(void)widgets::oled::scroll_text(f, row(0, 0), m.device, f.style.row_font, scroll);

		// Row 1: the channel word, and for a plain channel its number eight columns in.
		if (m.channel_number) {
			std::array<char, 12> digits{};
			widgets::oled::text(f, row(1, spacing * 8),
			                    widgets::oled::detail::int_to_string(*m.channel_number, 1, digits), ts);
		}
		widgets::oled::text(f, row(1, 0), m.channel, ts);

		// Row 2: the kind, and its number five columns in.
		widgets::oled::text(f, row(2, 0), m.kind, ts);
		std::array<char, 12> digits{};
		widgets::oled::text(f, row(2, spacing * 5), widgets::oled::detail::int_to_string(m.number, 1, digits), ts);
	}

	// A leaf's select press leaves the item: `MenuItem::selectButtonPress`'s `return nullptr`
	// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	return widgets::oled::select_press(f);
}

} // namespace deluge::ui::views::oled
