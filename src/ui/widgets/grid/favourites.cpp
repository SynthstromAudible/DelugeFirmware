module deluge.ui.widgets.grid.favourites;
import std.compat;
import deluge.ui.gfx.color;

namespace deluge::ui::widgets::grid {

namespace {

/// @brief `QwertyUI`'s `colourStep`: the 16 colours spread over 192 of the hue wheel.
constexpr int32_t kColourStep = 192 / static_cast<int32_t>(kFavourites);

} // namespace

std::array<gfx::Color, kFavourites>
favourite_row_colours(std::span<const std::optional<uint8_t>, kFavourites> colours) {
	std::array<gfx::Color, kFavourites> out{};
	for (size_t i = 0; i < kFavourites; i++) {
		const std::optional<uint8_t> colour = colours[i];
		out[i] = colour ? gfx::Color::from_hue(*colour * kColourStep) : gfx::Color::from_hue(8 * kColourStep).dim(6);
	}
	return out;
}

std::array<gfx::Color, kFavourites> favourite_bank_colours() {
	std::array<gfx::Color, kFavourites> out{};
	for (size_t i = 0; i < kFavourites; i++) {
		out[i] = gfx::Color::from_hue(static_cast<int32_t>(i) * kColourStep);
	}
	return out;
}

} // namespace deluge::ui::widgets::grid
