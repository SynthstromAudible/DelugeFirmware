#pragma once

/// @file
/// @brief The one row-to-value mapping the automation scene's writes and its bars share.
///
/// Q-format: a lane's display position is an integer on the pad grid's scale, 0..128 for a unipolar or bipolar lane
/// (64 its middle) and -128..128 for a cable's depth (0 its middle); a knob position is the display position less
/// kKnobOffset, the integer the lane's knob takes (-64..64, or -192..64 for a cable). No value here is fractional, and
/// nothing divides: the two-row mean is an arithmetic shift of a signed sum.

#include "project/interpolation.h"
#include "ui/controls/knob_math.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/widgets/grid/columns.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::automation {

using bind::LaneShape;
/// @brief How a write the scene makes joins the lane around it.
using Interpolation = project::Interpolation;

/// @brief Display position minus knob position.
inline constexpr int32_t kKnobOffset = 64;
inline constexpr uint8_t kRows = 8;
static_assert(kRows == widgets::grid::kColumnRows, "the tables here and the widgets' share one row count");

/// @brief A single pad's display position, per row, for a unipolar or bipolar lane.
inline constexpr std::array<int32_t, kRows> kPressDisplay{0, 18, 37, 55, 73, 91, 110, 128};
/// @brief A single pad's display position, per row, for a cable's depth.
inline constexpr std::array<int32_t, kRows> kCablePressDisplay{-128, -90, -60, -30, 30, 60, 90, 128};

/// @brief A press on one column: the row pressed, and the column's first held row for a two-row press.
struct RowPress {
	uint8_t y = 0;
	std::optional<uint8_t> held_y{};
	bool operator==(const RowPress&) const = default;
};

/// @brief Each row's display range minimum: the grid widgets' own table, so the bars and the writes read one set (the
///        cable-depth table for LaneShape::CableDepth, the unipolar one for the other shapes).
[[nodiscard]] constexpr std::span<const int32_t, kRows> row_min(LaneShape shape) {
	return shape == LaneShape::CableDepth ? std::span<const int32_t, kRows>{widgets::grid::kPatchCableRowMin}
	                                      : std::span<const int32_t, kRows>{widgets::grid::kUnipolarRowMin};
}

/// @brief Each row's display range maximum (the cable-depth table for LaneShape::CableDepth, else the unipolar one).
[[nodiscard]] constexpr std::span<const int32_t, kRows> row_max(LaneShape shape) {
	return shape == LaneShape::CableDepth ? std::span<const int32_t, kRows>{widgets::grid::kPatchCableRowMax}
	                                      : std::span<const int32_t, kRows>{widgets::grid::kUnipolarRowMax};
}

/// @brief The display position a press writes: the row's own, or for a two-row press the mean of the lower row's
///        minimum and the upper row's maximum, rounded towards minus infinity by an arithmetic shift.
/// @param midi_range The owner sends MIDI: a display of 128 writes 127.
/// @pre `press.y < kRows`, and `press.held_y < kRows` when set.
[[nodiscard]] constexpr int32_t press_display(LaneShape shape, RowPress press, bool midi_range) {
	int32_t display = 0;
	if (press.held_y) {
		const uint8_t lower = press.y < *press.held_y ? press.y : *press.held_y;
		const uint8_t upper = press.y < *press.held_y ? *press.held_y : press.y;
		display = (row_min(shape)[lower] + row_max(shape)[upper]) >> 1;
	}
	else {
		display = (shape == LaneShape::CableDepth ? kCablePressDisplay : kPressDisplay)[press.y];
	}
	return midi_range && display == 128 ? 127 : display;
}

/// @brief `press_display` less kKnobOffset: the knob position the lane takes.
/// @pre As press_display.
[[nodiscard]] constexpr int32_t press_knob(LaneShape shape, RowPress press, bool midi_range) {
	return press_display(shape, press, midi_range) - kKnobOffset;
}

/// @name The note editor
/// @{

/// @brief The velocity a press on row @p y writes, clamped to 1..127.
/// @pre `y < kRows`.
[[nodiscard]] constexpr uint8_t velocity_for_row(uint8_t y) {
	const int32_t v = kPressDisplay[y];
	return static_cast<uint8_t>(v < 1 ? 1 : (v > 127 ? 127 : v));
}

/// @brief Whether the velocity bar reaches row @p y at @p velocity.
/// @pre `y < kRows`.
[[nodiscard]] constexpr bool velocity_reaches(uint8_t velocity, uint8_t y) {
	return velocity >= widgets::grid::kUnipolarRowMin[y];
}

/// @brief The highest row the velocity bar reaches at @p velocity.
[[nodiscard]] constexpr std::optional<uint8_t> row_for_velocity(uint8_t velocity) {
	for (uint8_t y = kRows; y-- > 0;) {
		if (velocity_reaches(velocity, y)) {
			return y;
		}
	}
	return std::nullopt;
}
/// @}

/// @brief The knob position a gold turn of @p offset leaves a @p shape lane's knob at, from @p knob: clamped below at
///        -64 (a cable's at -192), or at @p knob where that already lies lower, and above at @p knob_max; and stopped
///        on the lane's middle on the way across when the lane @p shows_middle
///        (main's `View::calculateKnobPosForModEncoderTurn`, main #5391).
[[nodiscard]] constexpr int32_t turned_knob(LaneShape shape, int32_t knob_max, bool shows_middle, int32_t knob,
                                            int32_t offset) {
	const bool cable = shape == LaneShape::CableDepth;
	const int32_t floor = std::min(cable ? -192 : -64, knob);
	const int32_t target = std::clamp(knob + offset, floor, knob_max);
	if (!shows_middle) {
		return target;
	}
	return controls::stop_at_centre(knob, target,
	                                controls::centre_of(cable ? controls::KnobKind::Cable : controls::KnobKind::Param));
}

} // namespace deluge::ui::scenes::automation
