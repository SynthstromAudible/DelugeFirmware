/// @file
/// @brief The velocity and mod columns: eight steps from the column's minimum (bottom pad) to its maximum (top pad),
///        values kept 0-127 in the top byte so the steps between them stay exact.

#include "project/keyboard_state.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/keyboard/columns/columns.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>

namespace deluge::ui::scenes::keyboard {

namespace {

constexpr uint32_t kShift = project::kKeyboardColumnValueShift;
constexpr uint32_t kTop = 127u << kShift;
constexpr uint32_t kHalfStep = (1u << (kShift - 1)) - 1;

void popup_number(uint32_t value) {
	std::array<char, 12> text{};
	const auto [end, ec] = std::to_chars(text.data(), text.data() + text.size(), value);
	(void)ec;
	Layout::popup(std::string_view{text.data(), end});
}

[[nodiscard]] uint32_t step_of(uint32_t min, uint32_t max) {
	return (max - min) / 7;
}

/// @brief Row @p y lights when @p shown falls in its step; @p reach widens the step up by half (velocity rounds).
[[nodiscard]] bool row_selected(uint32_t shown, uint32_t row_value, uint32_t step, int32_t y, uint32_t reach) {
	return shown >= (y > 0 ? row_value - (step - 1) : 0) && shown <= row_value + reach;
}

/// @brief A vertical turn on the top pad moves the maximum, on the bottom pad the minimum (never below @p floor).
bool turn_range(uint32_t& min, uint32_t& max, int32_t y, int32_t offset, int32_t floor) {
	const auto delta = static_cast<uint32_t>(offset * static_cast<int32_t>(1u << kShift));
	if (y == kHeight - 1) {
		max = std::clamp(max + delta, min, kTop);
		popup_number(max >> kShift);
		return true;
	}
	if (y == 0) {
		min = static_cast<uint32_t>(std::clamp(static_cast<int32_t>(min + delta), floor, static_cast<int32_t>(max)));
		popup_number(min >> kShift);
		return true;
	}
	return false;
}

[[nodiscard]] uint8_t velocity_of(uint32_t value) {
	return static_cast<uint8_t>((value + kHalfStep) >> kShift);
}

} // namespace

void VelocityColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const project::VelocityColumnState& s = c.state.velocity;
	const uint32_t step = step_of(s.min, s.max);
	uint8_t brightness = 1;
	uint32_t value = s.min;
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = row_selected(s.display, value, step, y, kHalfStep);
		const uint8_t other = selected ? 0xf0 : 0;
		image[y][x] = RGB{selected ? uint8_t{0xff} : static_cast<uint8_t>(brightness + 0x04), other, other};
		value += step;
		brightness += 10;
	}
}

bool VelocityColumn::vertical(int32_t y, int32_t offset, ColumnContext& c) {
	return turn_range(c.state.velocity.min, c.state.velocity.max, y, offset, 1);
}

void VelocityColumn::leave(ColumnContext& c) {
	project::VelocityColumnState& s = c.state.velocity;
	s.display = s.stored;
	c.layout.velocity = velocity_of(s.stored);
}

void VelocityColumn::pad(const PressedPad& pad, ColumnContext& c) {
	project::VelocityColumnState& s = c.state.velocity;
	if (pad.active) {
		s.display = s.min + static_cast<uint32_t>(pad.y) * step_of(s.min, s.max);
		c.layout.velocity = velocity_of(s.display);
		popup_number(c.layout.velocity);
		return;
	}
	if (!pad.held || c.velocity_glide) {
		s.stored = s.display; // a tap latches
	}
	else {
		s.display = s.stored; // a hold was momentary
	}
	c.layout.velocity = velocity_of(s.stored);
}

void ModColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const project::ModColumnState& s = c.state.mod;
	const uint32_t step = step_of(s.min, s.max);
	uint8_t brightness = 1;
	uint32_t value = s.min;
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = row_selected(s.display, value, step, y, 0);
		const uint8_t other = selected ? 0xf0 : 0;
		image[y][x] = RGB{other, other, selected ? uint8_t{0xff} : static_cast<uint8_t>(brightness + 0x04)};
		value += step;
		brightness += 10;
	}
}

bool ModColumn::vertical(int32_t y, int32_t offset, ColumnContext& c) {
	return turn_range(c.state.mod.min, c.state.mod.max, y, offset, 0);
}

void ModColumn::leave(ColumnContext& c) {
	project::ModColumnState& s = c.state.mod;
	s.display = s.stored;
	if (c.port != nullptr) {
		c.port->mod_wheel(s.stored);
	}
}

void ModColumn::pad(const PressedPad& pad, ColumnContext& c) {
	project::ModColumnState& s = c.state.mod;
	if (pad.active) {
		s.display = s.min + static_cast<uint32_t>(pad.y) * step_of(s.min, s.max);
		if (c.port != nullptr) {
			c.port->mod_wheel(s.display);
		}
		popup_number((s.display + kHalfStep) >> kShift);
		return;
	}
	if (!pad.held || c.modwheel_glide) {
		s.stored = s.display;
	}
	else {
		s.display = s.stored;
	}
	if (c.port != nullptr) {
		c.port->mod_wheel(s.stored);
	}
}

} // namespace deluge::ui::scenes::keyboard
