module;
/// @file
/// @brief A grid row's colour, from the colour index the row names.

export module deluge.ui.widgets.grid.row_colour;
import std.compat;
import deluge.ui.gfx.color;

export namespace deluge::ui::widgets::grid {

/// @brief The hue a row's colour index names: `index * -8 / 3`, truncating toward zero as C++ division does.
///
/// The index is the row's pitch (a melodic row) or its place in the kit (a kit row), plus the clip's colour offset and
/// the row's own; an audio clip's is its colour offset alone. The quotient is a signed multiply by the reciprocal of 3
/// and a shift, corrected toward zero for a negative product: no integer division. Plain integers, not a Q-format.
/// @pre `index` within ±2^27, so `index * 8` fits an `int32_t`.
[[nodiscard]] constexpr int32_t row_hue(int32_t index) {
	const int32_t product = index * -8;
	// The high word of product * 0x55555556 is product / 3 truncated for a product of 0 or more, and one below it for a
	// negative product (exact or not); the sign bit adds that one back.
	const auto high = static_cast<int32_t>((static_cast<int64_t>(product) * 0x55555556LL) >> 32);
	return high + static_cast<int32_t>(static_cast<uint32_t>(product) >> 31);
}

/// @brief A note row's colour as the clip screens draw it: `Color::from_hue(row_hue(index))` (`getMainColourFromY`).
[[nodiscard]] inline gfx::Color note_row_colour(int32_t index) {
	return gfx::Color::from_hue(row_hue(index));
}

} // namespace deluge::ui::widgets::grid
