#include "ui/widgets/oled/values.h"

#include "ui/widgets/core/blink.h"

#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/scroll_text.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <utility>

namespace deluge::ui::widgets::oled {

using gfx::oled::Rect;

namespace {

using detail::int_to_string;

/// `Number::drawHorizontalBar(35, 10)`'s canvas row, height and side margin
/// (`origin/main:src/deluge/gui/menu_item/number.cpp`).
constexpr int32_t kBarTop = 35;
constexpr int32_t kBarHeight = 8;
constexpr int32_t kBarMargin = 10;

/// @brief `Number::drawHorizontalBar(35, 10)`: an outline across the panel, rounded or square as `Style::rounded`
///        says, filled by inverting from the range's zero to @p value over whatever is already drawn there.
void continuous_bar(OledFrame& f, int32_t value, Range range) {
	OledFrame panel = panel_frame(f);
	const int32_t left_most = kBarMargin + 2;
	const int32_t right_most = panel.canvas.geometry().width - kBarMargin - 3;
	if (range.min != 0 || value != 0) {
		const auto span = static_cast<float>(range.max - range.min);
		const int32_t width = right_most - left_most;
		const auto pos = static_cast<int32_t>((static_cast<float>(value - range.min) / span) * width);
		const auto zero = static_cast<int32_t>((static_cast<float>(-range.min) / span) * width);
		panel.invert(
		    Rect{left_most + std::min(pos, zero), kBarTop + 1, std::max(1, std::abs(pos - zero)), kBarHeight - 1});
	}
	// `drawRectangleRounded(left_most, kBarTop, right_most - 1, kBarTop + kBarHeight)`, square when the style is.
	panel.rect_rounded(Rect{left_most, kBarTop, right_most - left_most, kBarHeight + 1});
}

/// `style.label`'s answer for @p value, or empty when it has none.
std::string_view label_of(const ValueStyle& style, int32_t value, std::span<char> out) {
	return style.label != nullptr ? style.label(value, style.hook_ctx, out) : std::string_view{};
}

/// Render \p body over the whole of \p f, *unfocused*.
///
/// The composite widgets below (`enum_value`, `toggle`) own the select encoder themselves and
/// draw a `list` only for its window and highlight. An unfocused frame is the contract's way to
/// say exactly that (ui/widgets/core/frame_context.h rule 3): the list paints pixel for pixel as it would
/// have -- the clock is not masked, so its label still scrolls -- but reads no turn and no press,
/// and claims nothing, because the outer widget has already claimed both.
///
/// `f.bounds()` is the whole frame and `clip` is already inside it, so the child comes out with
/// the same origin, size and clip as \p f -- this is `region()` used for its focus argument
/// alone, rather than a fourth place that spells out `OledFrame`'s member list.
template <class F>
void render_unfocused(OledFrame& f, F&& body) {
	f.region(f.bounds(), /*focused*/ false, std::forward<F>(body));
}

/// `MidiFollowChannel`'s three Apple rows, laid out as `MidiCommandItem` lays the same rows: legacy's canvas rows 20 /
/// 29 / 38 at the Apple face's height 7 (`ui/widgets/core/metrics.h`).
void int_lines_impl(OledFrame& f, const IntLines& lines, core::ScrollText& scroll) {
	const bool tall = f.style.menu_base_y == core::kMenuBaseY64;
	const int32_t row0_y = (tall ? core::kMidiCommandRowY64 : core::kMidiCommandRowY48) + core::kApple7Height7YAdjust;
	const int32_t row_h = f.style.row_height;
	const auto row = [&](int32_t i, int32_t x) { return Rect{x, row0_y + i * row_h, f.bounds().w - x, row_h}; };
	const TextStyle ts{.font = f.style.row_font};
	text(f, row(0, 0), lines.rows[0], ts);
	scroll_text(f, row(1, 0), lines.rows[1], f.style.row_font, scroll);
	if (!lines.number.empty()) {
		text(f, row(2, spacing_x_for(f.style.row_font) * 8), lines.number, ts);
	}
	text(f, row(2, 0), lines.rows[2], ts);
}

/// `int_value`'s drawing, for a value and its finished look: the digits, a label, OFF, or the item's own lines.
void draw_int(OledFrame& f, Rect rect, int32_t value, Range range, const IntLook& look, core::ScrollText* scroll) {
	if (look.lines != nullptr) {
		if (scroll != nullptr) {
			int_lines_impl(f, *look.lines, *scroll);
		}
		return;
	}

	// Ports legacy `Integer::drawPixelsForOled`'s centred digit layout. The frame's origin absorbs the topmost-pixel
	// term, so kValueY is measured from the rect's top; with rect == f.bounds() that matches the legacy panel-relative
	// offset and centring. `IntegerContinuous::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/integer.cpp`)
	// draws its digits in the Big face on the 48-row panel and the huge one on the 64-row (cleanly: main's height there
	// has no font, DIFFERENCES.md D46), then inverts the bar over what is drawn.
	const bool tall = f.canvas.geometry().height == 64;
	const gfx::oled::FontId font = !look.continuous ? f.style.value_font
	                               : tall           ? gfx::oled::FontId::MetricBold20
	                                                : gfx::oled::FontId::MetricBold13;
	const int32_t value_y =
	    !look.continuous ? core::kValueY : (tall ? core::kContinuousValueY64 : core::kContinuousValueY);
	const Rect band{rect.x, rect.y + value_y, rect.w, text_height_for(font)};
	f.clear(band);
	if (look.continuous) {
		OledFrame panel = panel_frame(f);
		panel.clear(Rect{0, kBarTop, panel.canvas.geometry().width, kBarHeight + 1});
	}
	const std::string_view label = look.label;
	if (!label.empty() && !look.label_in_digits) {
		// `drawPixelsForOled` overridden: the text alone, in the huge face.
		const Rect huge{rect.x, rect.y + core::kValueY, rect.w, text_height_for(f.style.value_font)};
		f.clear(huge);
		text(f, huge, label, TextStyle{.font = f.style.value_font, .align = Align::Centre});
		return;
	}
	if (!label.empty()) {
		// `drawInteger` overridden: the text in the digits' place, and a continuous value's bar as ever.
		text(f, band, label, TextStyle{.font = font, .align = Align::Centre});
		if (look.continuous) {
			continuous_bar(f, value, range);
		}
		return;
	}

	if (look.off_at_zero && value == 0) {
		// Ports legacy `IntegerWithOff::drawPixelsForOled`: "OFF" in place of the digits, without
		// the unit.
		text(f, band, "OFF", TextStyle{.font = font, .align = Align::Centre});
		return;
	}

	// Buffer is wide enough for the digits and the unit together; legacy's fixed-size buffer held
	// only the digits, and appending the unit could run past it.
	std::array<char, 12 + 4> buf{};
	const std::string_view digits = int_to_string(value, 1, std::span{buf}); // intToString(..., 1)
	size_t length = digits.size();
	for (size_t i = 0; i < look.unit.size() && i < 4 && length < buf.size(); i++) {
		buf[length++] = look.unit[i];
	}
	text(f, band, std::string_view{buf.data(), length}, TextStyle{.font = font, .align = Align::Centre});
	if (look.continuous) {
		continuous_bar(f, value, range);
	}
}

/// `decimal_value`'s drawing, for a value after this tick's edit: the digits and the blinking cursor under
/// @p edit_pos, or @p word in their place with no cursor. @p cursor_moved restarts the blink lit, @p changed dark.
void draw_decimal(OledFrame& f, Rect rect, int32_t value, uint8_t places, int8_t edit_pos, core::Blink& blink,
                  bool cursor_moved, bool changed, std::string_view word) {
	const uint32_t now = f.now_ms();
	const int32_t num_decimal_places = places;
	const bool horizontal_ticked = cursor_moved;
	// `cv::Volts` and `RetriggerPhase::drawPixelsForOled`: the word, centred in the huge face on the digits' row
	// (canvas-absolute 20), and no cursor -- neither calls `setupBlink`.
	if (!word.empty()) {
		const Rect band{rect.x, 20 - f.origin.y, rect.w, text_height_for(f.style.big_font)};
		f.clear(band);
		f.clear(Rect{rect.x, 41 - f.origin.y, rect.w, 2});
		text(f, band, word, TextStyle{.font = f.style.big_font, .align = Align::Centre});
		return;
	}

	// A value change restarts the blink phase dark; a horizontal tick restarts it lit immediately.
	if (!blink.armed()) {
		blink.period_ms = core::kFlashTime;
		blink.restart_dark(now);
	}
	if (horizontal_ticked) {
		blink.restart_lit(now);
	}
	else if (changed) {
		blink.restart_dark(now);
	}
	f.gate().request_repaint_after(blink_next_flip_in(blink, now), now);

	// The x arithmetic is relative to `rect`, which at f.bounds() on the root frame spans the whole panel width. The
	// two y constants are canvas-absolute (`Decimal::drawPixelsForOled`'s rows 20 and 41) and converted to frame-local
	// by subtracting the frame's origin -- see the canvas-absolute note in values.h.
	const int32_t local_y = 20 - f.origin.y;
	const int32_t cursor_y = 41 - f.origin.y;
	const int32_t local_end_x = rect.right();

	std::array<char, 13> buf{};
	const std::string_view text_all = int_to_string(value, num_decimal_places + 1, std::span{buf});
	const int32_t length = static_cast<int32_t>(text_all.size());

	int32_t editing_char = length - edit_pos;
	if (edit_pos >= num_decimal_places) {
		editing_char--;
	}

	// `Style::big_font` is the huge digit face this widget draws in -- the profile's answer to
	// "which face are the big numbers", distinct from `value_font` which `int_value` uses. The
	// static_asserts below enforce that both shipped profiles set the same metrics this layout
	// assumes.
	const gfx::oled::FontId big = f.style.big_font;
	static_assert(core::kDelugeStyle48.big_font == gfx::oled::FontId::MetricBold20
	              && core::kDelugeStyle64.big_font == gfx::oled::FontId::MetricBold20);
	static_assert(core::text_height_of(gfx::oled::FontId::MetricBold20) == core::kTextHugeSizeY);
	const int32_t digit_height = text_height_for(big);
	const int32_t digit_width = spacing_x_for(big);
	const int32_t period_width = digit_width / 2;
	const int32_t string_width = digit_width * length + (num_decimal_places != 0 ? period_width : 0);
	// Centred across `rect.w`, `Decimal::drawPixelsForOled`'s `(OLED_MAIN_WIDTH_PIXELS - stringWidth) >> 1`.
	int32_t string_start_x = rect.x + ((rect.w - string_width) >> 1);
	int32_t our_digit_start_x = string_start_x + editing_char * digit_width;

	// The digits' band and the cursor's band are cleared before either is drawn: the cursor is an
	// inversion, which is only deterministic over a known background.
	f.clear(Rect{rect.x, local_y, rect.w, digit_height});
	f.clear(Rect{rect.x, cursor_y, rect.w, 2});

	std::string_view rest = text_all;
	if (num_decimal_places != 0) {
		const int32_t before_point = length - num_decimal_places;
		// Both halves are drawn with use_width set, so every digit advances exactly digit_width
		// and the period exactly period_width.
		f.glyphs(text_all.substr(0, static_cast<size_t>(before_point)), string_start_x, local_y, digit_width,
		         digit_height, 0, local_end_x, true);
		f.glyphs(".", string_start_x + before_point * digit_width, local_y, period_width, digit_height, 0, local_end_x,
		         true);
		rest = text_all.substr(static_cast<size_t>(before_point));
		string_start_x += before_point * digit_width + period_width;
		if (editing_char > before_point) {
			our_digit_start_x -= period_width;
		}
	}
	f.glyphs(rest, string_start_x, local_y, digit_width, digit_height, 0, local_end_x, true);

	// A 2-row band at the edited digit's position, inverted while the phase is lit.
	if (blink_lit(blink, now)) {
		f.invert(Rect{our_digit_start_x + 1, cursor_y, digit_width - 2, 2});
	}
}

/// `enum_value`'s drawing: the window of @p names around @p index, highlighted, through an unfocused `list`; publishes
/// the window into @p state. An empty list draws nothing and zeroes @p state.
void draw_enum(OledFrame& f, Rect rect, int32_t index, std::span<const std::string_view> names, core::ListState& state,
               core::ScrollText& scroll_label) {
	const int32_t n = static_cast<int32_t>(names.size());
	if (n <= 0) {
		state.cursor = 0;
		state.scroll = 0;
		state.rows_last = 0;
		return;
	}
	index = std::clamp<int32_t>(index, 0, n - 1);
	const int32_t visible = std::min<int32_t>(list_visible_rows(f, rect), kMaxWindowRows);
	const int32_t start = list_window_start(index, n, visible);
	const int32_t count = std::min<int32_t>(visible, n - start);

	std::array<ListRow, kMaxWindowRows> window{};
	for (int32_t i = 0; i < count; i++) {
		window[static_cast<size_t>(i)] = ListRow{.label = names[static_cast<size_t>(start + i)]};
	}

	// list re-derives the window from the cursor it is given, and for a span of exactly the
	// visible count that always comes out at 0 -- the slice already *is* the window.
	core::ListState windowed{
	    .cursor = static_cast<int16_t>(index - start), .scroll = 0, .rows_last = static_cast<int16_t>(count)};
	render_unfocused(f, [&](OledFrame& inner) {
		list(inner, rect, windowed, std::span{window.data(), static_cast<size_t>(count)}, scroll_label);
	});

	state.cursor = static_cast<int16_t>(index);
	state.scroll = static_cast<int16_t>(start);
	state.rows_last = static_cast<int16_t>(n);
}

/// `toggle`'s drawing: the off/on rows in that order, the current one highlighted.
void draw_toggle(OledFrame& f, Rect rect, bool value, std::string_view off_label, std::string_view on_label,
                 core::ScrollText& scroll_label) {
	const std::array<ListRow, 2> rows{ListRow{.label = off_label}, ListRow{.label = on_label}};
	core::ListState windowed{.cursor = static_cast<int16_t>(value ? 1 : 0), .scroll = 0, .rows_last = 2};
	render_unfocused(f, [&](OledFrame& inner) { list(inner, rect, windowed, std::span{rows}, scroll_label); });
}

/// `range_value`'s drawing: @p left, then `-` and @p right unless @p right is empty, centred on the monospaced width,
/// with the edge @p edge names inverted.
void draw_range(OledFrame& f, Rect rect, RangeEdge edge, std::string_view left, std::string_view right) {
	// `Range::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/range.cpp`). The frame's origin absorbs the
	// `OLED_MAIN_TOPMOST_PIXEL` term, exactly as `int_value`'s band does.
	const gfx::oled::FontId font = f.style.value_font;
	const int32_t digit_w = spacing_x_for(font);
	const int32_t digit_h = text_height_for(font);
	const Rect band{rect.x, rect.y + core::kValueY, rect.w, digit_h};

	// **Cleared one row taller than it is drawn, top and bottom.** The highlight below inverts `digit_h + 2` rows --
	// legacy's own `baseY - 1 .. baseY + digitHeight + 1` (`Range::drawPixelsForOled` in
	// `origin/main:src/deluge/gui/menu_item/range.cpp`) -- and an XOR over a row this pass did not clear toggles that
	// row on every frame instead of settling. Legacy never sees it because `OLED::main` is cleared whole before
	// `drawPixelsForOled`; this widget clears only what it owns, so what it owns has to be the *inverted* extent, not
	// the glyph band. Row `kValueY - 1` is 17, five rows below the title rule at `kTitleSeparatorY` (12), so nothing
	// above is touched. Pinned by the "moves nothing across twenty quiet ticks" example.
	f.clear(Rect{rect.x, band.y - 1, rect.w, digit_h + 2});

	const auto left_len = static_cast<int32_t>(left.size());
	const auto right_len = static_cast<int32_t>(right.size());

	std::array<char, kRangeTextMax * 2 + 1> line{};
	size_t out = 0;
	for (const char c : left) {
		line[out++] = c;
	}
	if (right_len != 0) {
		line[out++] = '-';
		for (const char c : right) {
			line[out++] = c;
		}
	}

	// The *monospaced* width, not `measure()`'s. See values.h.
	const int32_t text_length = left_len + right_len + (right_len != 0 ? 1 : 0);
	const int32_t string_w = digit_w * text_length;
	const int32_t start_x = rect.x + ((rect.w - string_w) >> 1);
	f.glyphs(std::string_view{line.data(), out}, start_x, band.y, digit_w, digit_h, 0, rect.right());

	// One end plus a 1px margin above and below. `invertArea`'s `endY` is inclusive
	// (`OledFrame::invert` passes `bottom() - 1`), so legacy's `baseY .. baseY + digitHeight + 1`
	// is a rect `digitHeight + 2` tall starting one row above the band.
	if (edge != RangeEdge::Off) {
		int32_t highlight_x = start_x;
		int32_t highlight_w = digit_w * left_len;
		if (edge == RangeEdge::Right) {
			const int32_t string_end_x = rect.x + ((rect.w + string_w) >> 1);
			highlight_w = digit_w * right_len;
			highlight_x = string_end_x - highlight_w;
		}
		f.invert(Rect{highlight_x, band.y - 1, highlight_w, digit_h + 2});
	}
}

} // namespace

core::Response int_value(OledFrame& f, Rect rect, int32_t& value, Range range, ValueStyle style, bool focused) {
	core::Response resp{};
	resp.focused = focused;

	if (focused) {
		// Ports legacy `Integer::selectEncoderAction`: add, then clamp to [min, max].
		f.claim_turn();
		const auto offset = static_cast<int32_t>(select_delta(f));
		if (offset != 0) {
			const std::optional<int32_t> turned =
			    style.turn != nullptr ? style.turn(value, offset, style.hook_ctx) : std::nullopt;
			const int32_t next = turned ? std::clamp(*turned, range.min, range.max) : step_int(value, offset, range);
			if (next != value) {
				value = next;
				resp.changed = true;
				f.gate().request_repaint();
			}
		}
	}

	if (style.draw != nullptr) {
		style.draw(f, rect, value, style.hook_ctx);
		return resp;
	}
	std::array<char, 24> label_buf{};
	const IntLook look{.unit = style.unit,
	                   .off_at_zero = style.off_at_zero,
	                   .continuous = style.continuous,
	                   .label_in_digits = style.label_in_digits,
	                   .label = label_of(style, value, label_buf)};
	draw_int(f, rect, value, range, look, nullptr);
	return resp;
}

core::Response decimal_value(OledFrame& f, Rect rect, int32_t& value, Range range, uint8_t places, int8_t& edit_pos,
                             core::Blink& blink, bool focused, ValueStyle style) {
	core::Response resp{};
	resp.focused = focused;
	edit_pos = static_cast<int8_t>(std::max<int32_t>(0, edit_pos));

	bool horizontal_ticked = false;
	if (focused) {
		// Ports legacy `Decimal::horizontalEncoderAction`: one place per tick, right when
		// positive, left when the next place up is still inside the range.
		f.claim_horizontal();
		f.claim_turn();
		const int8_t horizontal = f.horizontal();
		// `cv::Volts` and `RetriggerPhase::horizontalEncoderAction`: a value the item names has no cursor to move,
		// judged on the value before this tick's select edit.
		std::array<char, 24> named_buf{};
		const bool named = !label_of(style, value, named_buf).empty();
		// A tick still restarts the blink lit even when blocked by either bound below (matches
		// the legacy ordering, where the moving-cursor flag is set unconditionally after the
		// position update).
		horizontal_ticked = horizontal != 0 && !named;
		if (!named) {
			edit_pos = step_decimal_place(edit_pos, horizontal, range);
		}

		// Ports legacy `Decimal::selectEncoderAction`: the value moves by 10^edit_pos per detent, then clamps.
		// `RetriggerPhase`'s override first puts a value below zero at minus one step.
		const auto offset = static_cast<int32_t>(select_delta(f));
		if (offset != 0) {
			const int32_t next = step_decimal(value, offset, range, edit_pos, style.restart_from_negative);
			if (next != value) {
				value = next;
				resp.changed = true;
				f.gate().request_repaint();
			}
		}
	}

	std::array<char, 24> word_buf{};
	draw_decimal(f, rect, value, places, edit_pos, blink, horizontal_ticked, resp.changed,
	             label_of(style, value, word_buf));
	return resp;
}

core::Response enum_value(OledFrame& f, Rect rect, int32_t& index, std::span<const std::string_view> names,
                          core::ListState& state, core::ScrollText& scroll_label, bool wrap) {
	core::Response resp{};
	const int32_t n = static_cast<int32_t>(names.size());
	// Claimed before the empty case returns: ownership is a property of the control being on
	// screen, not of the model behind it (ui/widgets/core/frame_context.h rule 2), which is also where
	// `list` and `columns` claim.
	f.claim_turn();
	f.claim_select();
	if (n <= 0) {
		draw_enum(f, rect, 0, names, state, scroll_label);
		return resp;
	}

	// Ports legacy `Enumeration::selectEncoderAction`.
	// `SoundEditor::selectEncoderAction` hands a non-submenu item five detents a click while SHIFT is held.
	const int32_t next = step_enum(index, f.turn() != 0 ? static_cast<int32_t>(select_delta(f)) : 0, n, wrap);
	resp.changed = next != index;
	index = next;
	if (resp.changed) {
		f.gate().request_repaint();
	}
	draw_enum(f, rect, index, names, state, scroll_label);
	// The press is this widget's, not the inner list's: every row it built is selectable (the
	// `selectable` default), so `list`'s own `entered` was always exactly this -- and the inner
	// frame is unfocused, so it no longer reports one at all.
	resp.entered = f.select_pressed();
	return resp;
}

core::Response toggle(OledFrame& f, Rect rect, bool& value, std::string_view off_label, std::string_view on_label,
                      core::ScrollText& scroll_label) {
	core::Response resp{};

	f.claim_turn();
	f.claim_select();
	const bool next = step_toggle(value, f.turn()); // Ports legacy `Toggle::selectEncoderAction`
	resp.changed = next != value;
	value = next;
	if (resp.changed) {
		f.gate().request_repaint();
	}
	draw_toggle(f, rect, value, off_label, on_label, scroll_label);

	// This widget only renders while the toggle is the current menu item; a press there exits the
	// item without touching the value in legacy too. The value-flipping behaviour belongs to a
	// toggle rendered as a row inside a parent menu, which is a different code path. So the press
	// is reported and the scene navigates -- as with enum_value.
	resp.entered = f.select_pressed();
	return resp;
}

core::Response range_value(OledFrame& f, Rect rect, int32_t& lower, int32_t& upper, Range range, RangeEdge& edge,
                           RangeFormatFn format, RangeClamp clamp, bool focused, const void* hook_ctx) {
	core::Response resp{};
	resp.focused = focused;

	if (focused) {
		// `Range::horizontalEncoderAction` (`origin/main:src/deluge/gui/menu_item/range.cpp`), with the goto lattice
		// flattened: a turn *towards* the end already selected switches editing off, any other turn
		// selects the end it points at. (Legacy's `mayEditRangeEdge` arms have no override that
		// reaches this widget -- see values.h.)
		f.claim_horizontal();
		const RangeEdge next_edge = step_range_edge(edge, f.horizontal());
		if (next_edge != edge) {
			edge = next_edge;
			resp.changed = true;
			f.gate().request_repaint();
		}

		f.claim_turn();
		const RangeStepped stepped =
		    step_range(lower, upper, edge, static_cast<int32_t>(select_delta(f)), range, clamp);
		if (stepped.lower != lower || stepped.upper != upper) {
			lower = stepped.lower;
			upper = stepped.upper;
			resp.changed = true;
			f.gate().request_repaint();
		}
	}

	// `getText(buffer, &leftLength, &rightLength, editingRangeEdge == RangeEdit::OFF)`.
	std::array<char, kRangeTextMax> left_scratch{};
	std::array<char, kRangeTextMax> right_scratch{};
	const std::string_view left = format(lower, hook_ctx, std::span{left_scratch});
	const bool show_just_one = edge == RangeEdge::Off && lower == upper;
	const std::string_view right =
	    show_just_one ? std::string_view{} : format(upper, hook_ctx, std::span{right_scratch});
	draw_range(f, rect, edge, left, right);
	return resp;
}

namespace {

/// The select press a draw-only value widget reports: read only while @p focused, and never the turn.
core::Response press_response(OledFrame& f, bool focused) {
	core::Response resp{};
	resp.focused = focused;
	if (focused) {
		resp.entered = f.select_pressed();
	}
	return resp;
}

} // namespace

core::Response show_int(OledFrame& f, Rect rect, int32_t value, Range range, const IntLook& look,
                        core::ScrollText& scroll, bool focused) {
	draw_int(f, rect, value, range, look, &scroll);
	return press_response(f, focused);
}

core::Response show_decimal(OledFrame& f, Rect rect, int32_t value, uint8_t places, int8_t edit_pos, core::Blink& blink,
                            DecimalTick tick, std::string_view word, bool focused) {
	draw_decimal(f, rect, value, places, static_cast<int8_t>(std::max<int32_t>(0, edit_pos)), blink,
	             tick.cursor_moved && word.empty(), tick.value_changed, word);
	return press_response(f, focused);
}

core::Response show_enum(OledFrame& f, Rect rect, int32_t index, std::span<const std::string_view> names,
                         core::ListState& state, core::ScrollText& scroll_label) {
	f.claim_select();
	draw_enum(f, rect, index, names, state, scroll_label);
	core::Response resp{};
	resp.entered = !names.empty() && f.select_pressed();
	return resp;
}

core::Response show_toggle(OledFrame& f, Rect rect, bool value, std::string_view off_label, std::string_view on_label,
                           core::ScrollText& scroll_label) {
	f.claim_select();
	draw_toggle(f, rect, value, off_label, on_label, scroll_label);
	core::Response resp{};
	resp.entered = f.select_pressed();
	return resp;
}

core::Response show_range(OledFrame& f, Rect rect, RangeEdge edge, std::string_view lower_text,
                          std::string_view upper_text, bool focused) {
	draw_range(f, rect, edge, lower_text, upper_text);
	return press_response(f, focused);
}

core::Response select_press(OledFrame& f) {
	core::Response resp{};
	resp.entered = f.select_pressed();
	return resp;
}

void int_lines(OledFrame& f, const IntLines& lines, core::ScrollText& scroll) {
	int_lines_impl(f, lines, scroll);
}

} // namespace deluge::ui::widgets::oled
