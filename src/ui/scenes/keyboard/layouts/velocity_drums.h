#pragma once
/// @file
/// @brief Velocity drums: a kit's rows as pads of a chosen size, each pad's place in it its velocity.

#include "gui/l10n/strings.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes::keyboard {

class VelocityDrumsLayout final : public Layout {
public:
	static constexpr int32_t kMinZoom = 0;
	static constexpr int32_t kMaxZoom = 12;
	/// @brief Each zoom level's pad width and height.
	static constexpr std::array<std::array<int32_t, 2>, 13> kZoom{
	    {{1, 1}, {2, 1}, {3, 1}, {2, 2}, {3, 2}, {4, 2}, {5, 2}, {3, 4}, {4, 4}, {5, 4}, {8, 4}, {8, 8}, {16, 8}}};
	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override {}
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_VELOCITY_DRUMS; }
	[[nodiscard]] bool supports_kit() const override { return true; }
	[[nodiscard]] bool has_columns() const override { return false; }

private:
	/// @brief A press's velocity, 0-255 (halved to play), from its place in its pad.
	[[nodiscard]] uint32_t velocity_at(int32_t x, int32_t y, uint32_t edge_x, uint32_t edge_y) const;
};

} // namespace deluge::ui::scenes::keyboard
