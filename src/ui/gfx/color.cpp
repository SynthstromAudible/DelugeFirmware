/// @file
/// @brief The hue wheels: a color's channels read off one turn of sine, 192 hues to the turn.

module deluge.ui.gfx.color;
import std.compat;

import deluge.base.numeric.bits;
import deluge.base.numeric.small_tables;

namespace deluge::ui::gfx {

namespace {

/// The brightest a pastel channel's complement goes, out of 256.
constexpr int32_t kMaxPastel = 230;

/// @brief How far @p channel (0 R, 1 G, 2 B) sits from its peak on the wheel at @p hue; 64 or more is dark.
int32_t channel_darkness(int32_t channel, int32_t hue) {
	if (channel != 0) {
		return std::min<int32_t>(64, std::abs((channel * 64) - hue));
	}
	return hue < 64 ? hue : std::min<int32_t>(64, std::abs(192 - hue));
}

/// @brief The wheel's brightness at @p darkness, as a full-range uint32_t: a half turn of sine, lifted off zero.
uint32_t wheel_brightness(int32_t darkness) {
	const auto phase = static_cast<uint32_t>(
	    ((darkness << 3) + deluge::base::numeric::bit_value_v<9>)&deluge::base::numeric::bitmask_v<10>);
	return static_cast<uint32_t>(deluge::base::numeric::sine_at(phase, 10))
	       + deluge::base::numeric::median_value_v<uint32_t>;
}

/// @brief @p hue folded onto one turn.
int32_t wrap_hue(int32_t hue) {
	return static_cast<uint16_t>(hue + 1920) % 192;
}

} // namespace

Color Color::from_hue(int32_t hue) {
	Color color{};
	hue = wrap_hue(hue);
	for (int32_t channel = 0; channel < static_cast<int32_t>(size()); channel++) {
		const int32_t darkness = channel_darkness(channel, hue);
		color[channel] = darkness < 64 ? static_cast<channel_type>(wheel_brightness(darkness) >> 24) : 0;
	}
	return color;
}

Color Color::from_hue_pastel(int32_t hue) {
	Color color{};
	hue = wrap_hue(hue);
	for (int32_t channel = 0; channel < static_cast<int32_t>(size()); channel++) {
		const int32_t darkness = channel_darkness(channel, hue);
		if (darkness < 64) {
			const uint32_t flipped = std::numeric_limits<uint32_t>::max() - wheel_brightness(darkness);
			const uint32_t flipped_scaled = (flipped >> 8) * kMaxPastel;
			color[channel] = static_cast<channel_type>((std::numeric_limits<uint32_t>::max() - flipped_scaled) >> 24);
		}
		else {
			color[channel] = 256 - kMaxPastel;
		}
	}
	return color;
}

} // namespace deluge::ui::gfx
