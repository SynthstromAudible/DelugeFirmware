/// @file
/// @brief What the browser's two surfaces show, as the plain structs the views draw. Const members: nothing here writes
///        the scene or reads a frame.

#include "project/device_settings.h"
#include "ui/gfx/oled/font.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/services/waveform_paint.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/favourites.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/grid/shortcut_blink.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::browser {

views::oled::BrowserList BrowserScene::present_list(const widgets::core::Style& style, int32_t width,
                                                    std::span<views::oled::BrowserRow> rows) const {
	const Descriptor& d = descriptor(id_);
	return browse_.present_rows(style, width, rows, d.title, d.file_icon, d.file_icon_pt2);
}

views::grid::KeyboardPads BrowserScene::present_keys() const {
	// `QwertyUI::drawKeys` (`qwerty_ui.cpp`). `DxSyxBrowser::opened` sets `qwertyVisible = false` and never draws the
	// keys: the pads still type, dark.
	return {.layout = layout_, .home_row = widgets::grid::kTextKeyboardHomeRow, .dark = id_ == BrowserId::DxSyx};
}

std::optional<views::grid::FavouritePads> BrowserScene::present_favourites(uint32_t now_ms) const {
	// The rows stay drawn with the keys once the keyboard is hidden, as `main`'s pads keep them; only the
	// flash and the presses need the keyboard visible.
	const project::FavouritesLayout layout = favourites_layout();
	if (id_ != BrowserId::Sample || layout == project::FavouritesLayout::OFF) {
		return std::nullopt;
	}
	// `QwertyUI::renderFavourites`, then `timerCallback`'s flash of the current favourite and bank every 500 ms from
	// the draw.
	const bind::Favourites& bank = favourites();
	views::grid::FavouritePads d{.row = favourite_row(),
	                             .colours = widgets::grid::favourite_row_colours(bank.colours()),
	                             .banks = std::nullopt,
	                             .flash_favourite = std::nullopt,
	                             .flash_bank = std::nullopt};
	if (layout == project::FavouritesLayout::FAVOURITES_AND_BANKS) {
		d.banks = widgets::grid::favourite_bank_colours();
	}
	// A flash restarts from the draw that finds no anchor, and that draw's period has nothing to flash.
	if (!favourites_visible() || !favourite_flash_anchor_ms_.has_value()) {
		return d;
	}
	if (favourite_flash_step_at(now_ms) != favourite_flash_step_) {
		d.flash_favourite = bank.current_favourite();
		if (banks_visible()) {
			d.flash_bank = bank.current_bank();
		}
	}
	return d;
}

views::grid::BlinkPads BrowserScene::present_browse_blink(uint32_t now_ms) const {
	// `SoundEditor::blinkShortcut` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) on the BROWSE pad of the source
	// being edited (column 0 for an audio clip): every cycle of legacy's blink counter for the file selector's blink,
	// every other for the browser's, counted from when the blink was armed.
	const uint32_t step = widgets::grid::blink_step(blink_anchor_ms_.value_or(now_ms), now_ms);
	return {.plan = widgets::grid::exclusive_blink(ctx_.is_audio_clip ? 0 : static_cast<uint8_t>(ctx_.source_index), 5,
	                                               browse_blink_ == BrowseBlink::Menu ? uint8_t{0} : uint8_t{1}),
	        .step = step,
	        .fire = step != blink_fired_step_};
}

std::array<deluge::ui::widgets::grid::PeakCol, views::waveform::kColumns>
BrowserScene::present_waveform(const services::WaveformFrame& wf, int32_t main_cols) const {
	// `renderOneCol`'s monochrome arm, as `renderFullScreen` passes no colour. A column the card could not give is
	// invalid, so black.
	return services::peak_cols(wf.read, wf.centre, wf.span, main_cols);
}

} // namespace deluge::ui::scenes::browser
