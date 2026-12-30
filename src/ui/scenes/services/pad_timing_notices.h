#pragma once

/// @file
/// @brief The popups the pad-timing chords raise: the refresh time a CLIP-held select turn left, and the brightness a
///        SHIFT-and-LEARN-held vertical turn left, each as main's
/// `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) showed it.

#include "base/notify/notice_queue.h"

import std.compat;
import deluge.base.text.number_format;

namespace deluge::ui::scenes::services {

namespace detail {
/// @brief @p prefix, @p value in decimal, then @p suffix, as a transient popup.
inline void pad_timing_popup(std::string_view prefix, int32_t value, std::string_view suffix) {
	std::array<char, 24> text{};
	std::ranges::copy(prefix, text.begin());
	const std::string_view number = base::text::format_int(std::span{text}.subspan(prefix.size()), value);
	const auto end =
	    std::ranges::copy(suffix, text.begin() + static_cast<ptrdiff_t>(prefix.size() + number.size())).out;
	(void)base::notify::notice_popup(std::string_view{text.begin(), end}, 0, false);
}
} // namespace detail

/// @brief Show the pads' refresh time a step left.
/// @param ms The refresh time, in milliseconds.
inline void show_pad_refresh_time(int32_t ms) {
	detail::pad_timing_popup("", ms, "");
}

/// @brief Show the pads' brightness a dimmer step left.
/// @param percent The brightness, as a percentage.
inline void show_pad_brightness(int32_t percent) {
	detail::pad_timing_popup("Brightness: ", percent, "%");
}

} // namespace deluge::ui::scenes::services
