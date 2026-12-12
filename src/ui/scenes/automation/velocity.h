#pragma once

/// @file
/// @brief The note editor's velocity rules: the press tables beyond `value_scale.h`'s, the two-pad midpoint, the ramp
///        between two columns and the relative scale of a square's notes.
///
/// Velocities are MIDI velocities, 1..127 in a `uint8_t`; none is fixed point. Every rounding here is exact: a ratio
/// is rounded half away from zero as the rational it is, not as single precision rounds it. Nothing divides an
/// integer: a quotient is taken on the FPU in double precision and fixed up against the integer product.

#include "ui/scenes/automation/value_scale.h"
#include "ui/widgets/grid/columns.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes::automation {

/// @brief Whether @p velocity lies in row @p y's own range (`kUnipolarRowMin[y]..kUnipolarRowMax[y]`): a press there
///        on a square showing @p velocity holds it to delete on a short release.
/// @pre `y < kRows`.
[[nodiscard]] constexpr bool velocity_in_row(uint8_t velocity, uint8_t y) {
	return velocity >= widgets::grid::kUnipolarRowMin[y] && velocity <= widgets::grid::kUnipolarRowMax[y];
}

/// @brief Two pads pressed in one column: the midpoint of the velocities their rows press, truncating.
/// @pre `y < kRows`, `held_y < kRows`.
[[nodiscard]] constexpr uint8_t velocity_midpoint(uint8_t y, uint8_t held_y) {
	return static_cast<uint8_t>((velocity_for_row(y) + velocity_for_row(held_y)) >> 1);
}

namespace detail {

/// @brief @p num / @p den rounded half away from zero, exactly: the double quotient's truncation, fixed up so the
///        remainder lies in `[0, den)` for its sign, then rounded on the remainder against half the divisor.
/// @pre `den > 0`; `|num|` within the range a double holds exactly.
[[nodiscard]] constexpr int32_t round_ratio(int32_t num, int32_t den) {
	auto q = static_cast<int32_t>(static_cast<double>(num) / static_cast<double>(den));
	const int32_t sign = num < 0 ? -1 : 1;
	// The truncation, made exact: |num - q * den| < den, the remainder taking the quotient's sign.
	while (sign * (num - q * den) >= den) {
		q += sign;
	}
	while (sign * (num - q * den) < 0) {
		q -= sign;
	}
	const int32_t rem = sign * (num - q * den);
	return 2 * rem >= den ? q + sign : q;
}

[[nodiscard]] constexpr uint8_t clamp_velocity(int32_t v) {
	return static_cast<uint8_t>(std::clamp<int32_t>(v, 1, 127));
}

} // namespace detail

/// @brief A velocity ramp between a held press and a second press in another column, stored left to right.
///
/// Step @p i of @p n gets `left + (right - left) * i / (n - 1)`, rounded half away from zero exactly and clamped to
/// 1..127; a one-step ramp gets `left`. The held press's end keeps its column's highest velocity, the second press's
/// end is the velocity its pad row presses.
class VelocityRamp {
public:
	/// @param first_x The held press's column; @param first_velocity its column's highest velocity.
	/// @param x The second press's column; @param velocity the velocity its pad row presses.
	constexpr VelocityRamp(uint8_t first_x, uint8_t first_velocity, uint8_t x, uint8_t velocity)
	    : left_x_(first_x < x ? first_x : x), right_x_(first_x < x ? x : first_x),
	      left_(first_x < x ? first_velocity : velocity), right_(first_x < x ? velocity : first_velocity) {}

	[[nodiscard]] constexpr uint8_t left_x() const { return left_x_; }
	[[nodiscard]] constexpr uint8_t right_x() const { return right_x_; }
	/// @brief The screen's `L:`.
	[[nodiscard]] constexpr uint8_t left_velocity() const { return left_; }
	/// @brief The screen's `R:`.
	[[nodiscard]] constexpr uint8_t right_velocity() const { return right_; }

	/// @return The velocity of step @p step of @p steps (the accepted columns between the ends, both ends included).
	/// @pre `step < steps`.
	[[nodiscard]] constexpr uint8_t at(size_t step, size_t steps) const {
		if (steps <= 1) {
			return left_;
		}
		const int32_t span = static_cast<int32_t>(right_) - static_cast<int32_t>(left_);
		return detail::clamp_velocity(
		    left_ + detail::round_ratio(span * static_cast<int32_t>(step), static_cast<int32_t>(steps) - 1));
	}

	constexpr bool operator==(const VelocityRamp&) const = default;

private:
	uint8_t left_x_;
	uint8_t right_x_;
	uint8_t left_;
	uint8_t right_;
};

/// @brief Maps each velocity of a set so the set's highest becomes a target, ratios kept: `v * target / highest`
///        rounded half away from zero exactly and clamped to 1..127. With no velocity above 0 it maps every velocity
///        to itself.
class RelativeScale {
public:
	constexpr RelativeScale(uint8_t highest, uint8_t target) : highest_(highest), target_(target) {}

	[[nodiscard]] constexpr uint8_t operator()(uint8_t velocity) const {
		if (highest_ == 0) {
			return velocity;
		}
		return detail::clamp_velocity(
		    detail::round_ratio(static_cast<int32_t>(velocity) * target_, static_cast<int32_t>(highest_)));
	}
	/// @brief The set's highest before scaling; 0 for a set with no velocity above 0.
	[[nodiscard]] constexpr uint8_t highest() const { return highest_; }
	[[nodiscard]] constexpr uint8_t target() const { return target_; }

private:
	uint8_t highest_;
	uint8_t target_;
};

/// @brief The scale that takes @p velocities' highest to @p highest.
[[nodiscard]] constexpr RelativeScale scale_relative(std::span<const uint8_t> velocities, uint8_t highest) {
	uint8_t top = 0;
	for (const uint8_t v : velocities) {
		top = v > top ? v : top;
	}
	return RelativeScale{top, highest};
}

} // namespace deluge::ui::scenes::automation
