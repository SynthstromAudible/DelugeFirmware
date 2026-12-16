#pragma once

/// @file
/// @brief The note editor's velocity fold: one lane showing every row of the clip. A fold column is built from each
///        row's bar there; a press on a column edits every note starting in it, in every row.
///
/// Velocities are MIDI velocities, 1..127 in a `uint8_t`; none is fixed point. Ticks are the clip's. A column's ramp
/// and relative scale are `VelocityRamp` and `RelativeScale` (`ui/scenes/automation/velocity.h`), rounded exactly.

#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include <array>
#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::automation {

namespace detail {

/// @brief @p num / @p den truncated, exactly: the double quotient's truncation, fixed up against the product.
/// @pre `den > 0`.
[[nodiscard]] constexpr uint32_t floor_ratio(uint32_t num, uint32_t den) {
	auto q = static_cast<uint32_t>(static_cast<double>(num) / static_cast<double>(den));
	while (static_cast<uint64_t>(q) * den > num) {
		--q;
	}
	while (static_cast<uint64_t>(q + 1) * den <= num) {
		++q;
	}
	return q;
}

} // namespace detail

/// @brief Each pad's colour summed over the bars that end there at the same velocity, to average.
struct ColourSum {
	uint32_t r = 0;
	uint32_t g = 0;
	uint32_t b = 0;
	uint32_t count = 0;
	/// @brief The per-channel truncated average; black for no colour.
	[[nodiscard]] constexpr RGB average() const {
		if (count == 0) {
			return RGB{};
		}
		return RGB{.r = static_cast<uint8_t>(detail::floor_ratio(r, count)),
		           .g = static_cast<uint8_t>(detail::floor_ratio(g, count)),
		           .b = static_cast<uint8_t>(detail::floor_ratio(b, count))};
	}
	constexpr void add(RGB c) {
		r += c.r;
		g += c.g;
		b += c.b;
		++count;
	}
};

/// @brief One fold column, built by adding every row's bar in row order.
///
/// A bar lights the pads from row 0 up to its velocity (`velocity_reaches`). Per pad the lowest bar reaching it wins;
/// the colours of every bar at that same velocity are averaged. The first head or blurred bar in a column hides the
/// tails drawn there before it, and a tail after it is skipped. A head draws in its row's colour, a blurred square in
/// its `forBlur()`, a tail in its `forTail()`.
class FoldColumn {
public:
	void add(const bind::FoldBar& bar);
	/// @return The highest velocity of a note starting in the column (a head's or a blurred square's); none when no
	///         note starts there, where a press does nothing.
	[[nodiscard]] std::optional<uint8_t> step_velocity() const;
	/// @return Pad @p y's colour; none for a black pad. @pre `y < kRows`.
	[[nodiscard]] std::optional<RGB> pad(uint8_t y) const;

private:
	struct Pad {
		uint8_t lowest = 0; ///< the lowest bar's velocity; meaningful while `colour.count` is above 0
		ColourSum colour{};
	};
	std::array<Pad, kRows> pads_{};
	bool any_head_ = false;
	uint8_t step_ = 0;
};

/// @brief A held fold press: its pad and the column's tick range captured when pressed.
struct FoldPress {
	uint8_t x = 0;
	uint8_t y = 0;
	uint32_t pos = 0; ///< ticks: the column's start
	uint32_t end = 0; ///< ticks: the next column's start
	bool operator==(const FoldPress&) const = default;
};

} // namespace deluge::ui::scenes::automation
