#include "ui/views/oled/menu_readout.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/values.h"

namespace deluge::ui::views::oled {

widgets::core::Response menu_readout(widgets::oled::OledFrame& f, const MenuReadout& m) {
	widgets::oled::title(f, m.title);
	// `firmware::Version`/`battery::Level::drawPixelsForOled`'s shared `drawStringCentredShrinkIfNecessary(str, 22, 18,
	// 20)`: `ui/widgets/core/metrics.h`'s `kReadoutValueY` doc comment has the full derivation.
	const gfx::oled::Rect band{f.bounds().x, f.bounds().y + widgets::core::kReadoutValueY, f.bounds().w,
	                           widgets::oled::text_height_for(f.style.big_font)};
	widgets::oled::text(f, band, m.text,
	                    {.font = f.style.big_font, .align = widgets::oled::Align::Centre, .shrink = true});
	// A leaf's select press leaves the item, as every other leaf's does.
	return widgets::oled::select_press(f);
}

} // namespace deluge::ui::views::oled
