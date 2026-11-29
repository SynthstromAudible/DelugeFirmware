#pragma once
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"

#include <string_view>

/// @file
/// @brief The menu's readout page: a title and one line of text, centred in the big face. The firmware version
///        (`firmware::Version::drawPixelsForOled`, `origin/main:src/deluge/gui/menu_item/firmware/version.h`) and the
///        battery level are its two uses; their present members supply the text.

namespace deluge::ui::views::oled {

/// @brief What a readout page shows.
struct MenuReadout {
	std::string_view title;
	std::string_view text;
};

/// @brief The title, then @p m's text centred at `kReadoutValueY` in the big face, shrinking to fit; a select press is
///        `entered`.
widgets::core::Response menu_readout(widgets::oled::OledFrame& f, const MenuReadout& m);

} // namespace deluge::ui::views::oled
