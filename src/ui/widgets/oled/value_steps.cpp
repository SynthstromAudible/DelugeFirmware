/// @file
/// @brief The value editors' turn arithmetic. See `ui/widgets/oled/value_steps.cppm`.

module deluge.ui.widgets.oled.value_steps;
import std.compat;

namespace deluge::ui::widgets::oled {

namespace {

/// `value + delta`, clamped into \p range. Widened to 64 bits first because the sum can overflow
/// int32 near the type's ends, and the clamp that follows would then read a wrapped value.
int32_t add_clamped(int32_t value, int64_t delta, Range range) {
	const int64_t next = static_cast<int64_t>(value) + delta;
	return static_cast<int32_t>(std::clamp<int64_t>(next, range.min, range.max));
}

/// A `step` of 0 would freeze the coarse knob, so it is read as the default (1) rather than
/// honoured.
int32_t coarse_step(Range range) {
	return range.step != 0 ? range.step : 1;
}

/// `10^exponent`, saturated at INT32_MAX.
int32_t pow10(int32_t exponent) {
	constexpr int64_t kCeiling = std::numeric_limits<int32_t>::max();
	int64_t v = 1;
	for (int32_t i = 0; i < exponent && v <= kCeiling; i++) {
		v *= 10;
	}
	return static_cast<int32_t>(std::min<int64_t>(v, kCeiling));
}

} // namespace

int32_t select_offset(int32_t detents, bool shift) {
	return shift ? detents * 5 : detents;
}

int32_t step_int(int32_t value, int32_t offset, Range range) {
	return add_clamped(value, static_cast<int64_t>(offset) * coarse_step(range), range);
}

int32_t step_decimal(int32_t value, int32_t offset, Range range, int8_t edit_pos, bool restart_from_negative) {
	const int64_t step = pow10(edit_pos);
	const int64_t delta = offset * step;
	if (delta == 0) {
		return value;
	}
	const int32_t from = restart_from_negative && delta > 0 && value < 0 ? static_cast<int32_t>(-step) : value;
	return add_clamped(from, delta, range);
}

int8_t step_decimal_place(int8_t edit_pos, int32_t horizontal, Range range) {
	if (horizontal > 0 && edit_pos > 0) {
		return static_cast<int8_t>(edit_pos - 1);
	}
	if (horizontal < 0 && static_cast<int64_t>(pow10(edit_pos)) * 10 <= range.max) {
		return static_cast<int8_t>(edit_pos + 1);
	}
	return edit_pos;
}

int32_t step_enum(int32_t index, int32_t offset, int32_t count, bool wrap) {
	if (count <= 0) {
		return 0;
	}
	int32_t next = std::clamp<int32_t>(index, 0, count - 1);
	if (offset != 0) {
		next += offset;
		next = wrap ? ((next % count) + count) % count : std::clamp<int32_t>(next, 0, count - 1);
	}
	return next;
}

bool step_toggle(bool value, int32_t offset) {
	return offset != 0 ? offset > 0 : value;
}

RangeEdge step_range_edge(RangeEdge edge, int32_t horizontal) {
	if (horizontal == 0) {
		return edge;
	}
	const RangeEdge wanted = horizontal < 0 ? RangeEdge::Left : RangeEdge::Right;
	return edge == wanted ? RangeEdge::Off : wanted;
}

RangeStepped step_range(int32_t lower, int32_t upper, RangeEdge edge, int32_t offset, Range range, RangeClamp clamp) {
	const int64_t delta = static_cast<int64_t>(offset) * coarse_step(range);
	if (delta == 0) {
		return {lower, upper};
	}
	switch (edge) {
	case RangeEdge::Left:
		if (clamp == RangeClamp::Push) {
			// `IntegerRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`).
			lower = add_clamped(lower, delta, range);
			if (upper < lower) {
				upper = lower;
			}
		}
		else {
			// `KeyRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/key_range.cpp`): the *other end*
			// is the ceiling, so `Range::max` never enters this arm.
			lower = add_clamped(lower, delta, Range{range.min, upper, range.step});
		}
		break;
	case RangeEdge::Right:
		if (clamp == RangeClamp::Push) {
			upper = add_clamped(upper, delta, range);
			if (upper < lower) {
				lower = upper;
			}
		}
		else {
			upper = add_clamped(upper, delta, Range{lower, range.max, range.step});
		}
		break;
	case RangeEdge::Off:
		// The same statement in both subclasses: with no edge selected a split range refuses to move at all, and a
		// coincident one moves as one value.
		if (lower == upper) {
			lower = add_clamped(lower, delta, range);
			upper = lower;
		}
		break;
	}
	return {lower, upper};
}

} // namespace deluge::ui::widgets::oled
