#include "gui/colour/pad_colour.h"

#include "storage/flash_storage.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;
namespace colors = deluge::ui::gfx::colors;

namespace deluge::gui {

Color padColourValueRGB(uint8_t value) {
	switch (static_cast<PadColour>(value)) {
	case RED:
		return colors::red;
	case GREEN:
		return colors::enabled;
	case BLUE:
		return colors::blue;
	case YELLOW:
		return colors::yellow_orange;
	case CYAN:
		return colors::cyan;
	case MAGENTA:
		return colors::magenta;
	case AMBER:
		return colors::amber;
	case WHITE:
		return colors::white;
	case PINK:
		return colors::pink;
	}
	std::unreachable(); // `readSettings` keeps every stored value below `kNumPadColours`
}

Color padColourRGB(FlashStorage::PadColourSlot slot) {
	return padColourValueRGB(FlashStorage::padColours[slot]);
}

} // namespace deluge::gui
