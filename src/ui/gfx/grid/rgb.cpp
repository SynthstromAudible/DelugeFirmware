#include "rgb.h"
#include "ui/gfx/grid/sine_table.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>

using deluge::ui::gfx::grid::sine_q15;

RGB RGB::fromHue(int32_t hue) {
	RGB rgb{};
	hue = (uint16_t)(hue + 1920) % 192;

	for (int32_t channel = 0; channel < static_cast<int32_t>(RGB::size()); channel++) {
		int32_t channelDarkness = 0;
		if (channel == 0) {
			if (hue < 64) {
				channelDarkness = hue;
			}
			else {
				channelDarkness = std::min<int32_t>(64, std::abs(192 - hue));
			}
		}
		else {
			channelDarkness = std::min<int32_t>(64, std::abs(channel * 64 - hue));
		}

		if (channelDarkness < 64) {
			rgb[channel] =
			    (static_cast<uint32_t>(sine_q15(
			         ((channelDarkness << 3)
			          + deluge::ui::gfx::grid::detail::bit_value<9>)&deluge::ui::gfx::grid::detail::bitmask<10>,
			         10))
			     + deluge::ui::gfx::grid::detail::median_value<uint32_t>)
			    >> 24;
		}
		else {
			rgb[channel] = 0;
		}
	}
	return rgb;
}

constexpr int32_t kMaxPastel = 230;

RGB RGB::fromHuePastel(int32_t hue) {
	RGB rgb{};
	hue = (uint16_t)(hue + 1920) % 192;

	for (int32_t channel = 0; channel < static_cast<int32_t>(RGB::size()); channel++) {
		int32_t channelDarkness = 0;
		if (channel == 0) {
			if (hue < 64) {
				channelDarkness = hue;
			}
			else {
				channelDarkness = std::min<int32_t>(64, std::abs(192 - hue));
			}
		}
		else {
			channelDarkness = std::min<int32_t>(64, std::abs(channel * 64 - hue));
		}

		if (channelDarkness < 64) {
			uint32_t basicValue =
			    (uint32_t)sine_q15(
			        ((channelDarkness << 3)
			         + deluge::ui::gfx::grid::detail::bit_value<9>)&deluge::ui::gfx::grid::detail::bitmask<10>,
			        10)
			    + deluge::ui::gfx::grid::detail::median_value<uint32_t>; // Goes all the way up to max uint32_t
			const uint32_t flipped = std::numeric_limits<uint32_t>::max() - basicValue;
			const uint32_t flippedScaled = (flipped >> 8) * kMaxPastel;
			rgb[channel] = (std::numeric_limits<uint32_t>::max() - flippedScaled) >> 24;
		}
		else {
			rgb[channel] = 256 - kMaxPastel;
		}
	}
	return rgb;
}
