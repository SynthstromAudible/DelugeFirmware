#pragma once
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/value_steps.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::ui::widgets::oled {

/// @brief Presentation options for a plain number.
struct ValueStyle {
	/// Appended to the digits, truncated to 4 characters.
	std::string_view unit = {};
	/// Draw "OFF" instead of `0`.
	bool off_at_zero = false;
	/// `IntegerContinuous::drawPixelsForOled`: the digits in the Big face at `kContinuousValueY` (the huge face at
	/// `kContinuousValueY64` on a 64-row panel), with `Number::drawHorizontalBar(35, 10)`'s value bar inverted over
	/// them.
	bool continuous = false;
	/// An item whose `drawPixelsForOled` names its value: given the value after this tick's edit, the text drawn in the
	/// huge face in place of the digits, with no bar; empty for the digits. With `label_in_digits` the text takes the
	/// digits' place instead, in their face and band, and a `continuous` value keeps its bar. For `decimal_value` the
	/// text is drawn on the digits' row in the huge face with no cursor, and the horizontal encoder moves nothing
	/// while it answers (`cv::Volts`, `osc::RetriggerPhase`).
	std::string_view (*label)(int32_t value, const void* hook_ctx, std::span<char> out) = nullptr;
	/// An item whose `selectEncoderAction` moves the value its own way: the value a turn of `offset` detents makes from
	/// `value` (clamped to the range after), or `nullopt` for the step.
	std::optional<int32_t> (*turn)(int32_t value, int32_t offset, const void* hook_ctx) = nullptr;
	/// `decimal_value` only: `osc::RetriggerPhase::selectEncoderAction` -- a turn up from below zero starts at minus
	/// the edit step, so its first detent lands on 0.
	bool restart_from_negative = false;
	/// With `label`: legacy's `drawInteger` override rather than `drawPixelsForOled` -- the text stands in for the
	/// digits only, in their face and band, and a `continuous` value keeps its bar (`arpeggiator::Rhythm`).
	bool label_in_digits = false;
	/// An item whose `drawInteger` draws its own screen: called with the value after this tick's edit, in place of the
	/// digits (`midi::FollowChannel`). The edit is `int_value`'s as for any integer.
	void (*draw)(OledFrame& f, gfx::oled::Rect rect, int32_t value, const void* hook_ctx) = nullptr;
	/// Passed to `label`, `turn` and `draw`.
	const void* hook_ctx = nullptr;
};

/// @brief The largest window `enum_value` materialises on the stack.
constexpr int32_t kMaxWindowRows = 8;
static_assert(kMaxWindowRows >= core::kDelugeStyle48.menu_rows && kMaxWindowRows >= core::kDelugeStyle64.menu_rows,
              "the stack window must cover every shipped profile's menu_rows: a profile asking for "
              "more rows than the cap would have list draw the capped count and leave the rest of "
              "the panel holding stale content");

/// @brief Renders and edits a plain integer as a huge centred number.
///
/// The digits occupy a `text_height_for(f.style.value_font)`-tall band at `rect.y + kValueY`,
/// centred across `rect.w`; the band is cleared before drawing. `f.bounds()` is the rect that
/// reproduces the legacy full-panel layout, and every golden here is recorded with it.
///
/// @note Editing only happens while @p focused. Two different "focused"s meet here and compose:
///       @p focused is "am I the current control in my pane", `OledFrame::focused` is "is my pane
///       live", and the widget reads input only when both hold -- @see ui/widgets/core/frame_context.h,
///       rules 2 and 3.
///
/// Ports legacy `Integer::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): `f.turn()` moves
/// the value by `range.step` per detent, multiplied by 5 while `f.shift()` is held -- the select
/// encoder's own acceleration, `SoundEditor::selectEncoderAction`'s `scaledOffset`
/// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`). The gold knobs are never read: legacy's
/// `SoundEditor::modEncoderAction` falls through to `View::modEncoderAction`,
/// which edits the mod-controllable's param instead of the menu item.
///
/// The sum is clamped to `[range.min, range.max]`; the value is never snapped to a multiple of
/// `step`.
///
/// @param f       Frame to render into and read input from.
/// @param rect    Rect the digits are laid out relative to.
/// @param value   Edited value, in/out.
/// @param range   Value's bounds and the select detent's step.
/// @param style   Unit suffix and zero-as-"OFF" presentation.
/// @param focused Whether this control currently owns the select encoder.
/// @return `Response::changed` set when @p value actually moved this tick (a detent into a
///         clamped end changes nothing); `Response::focused` echoes @p focused.
core::Response int_value(OledFrame& f, gfx::oled::Rect rect, int32_t& value, Range range, ValueStyle style = {},
                         bool focused = true);

/// @brief Renders and edits a decimal value: the digits in the huge font with a half-width period
///        @p places from the right, and a blinking underline cursor under the digit at
///        @p edit_pos.
///
/// @note Reproduces the legacy placement: the digits and cursor are drawn at a canvas-absolute y,
///       NOT relative to @p rect. Every other menu renderer offsets its y by the frame's origin;
///       this one does not, so on the 48-row panel with its hidden rows the digits sit higher
///       relative to the visible area than `int_value`'s do. @p rect is honoured only
///       horizontally: the string is centred across `rect.w`, clipped at `rect.right()`, and the
///       cleared bands span `rect.x .. rect.right()`. `f.bounds()` is the rect that reproduces
///       legacy, and the goldens are recorded with it. A caller that wants a decimal inside a pane
///       needs a different widget, not a different rect.
///
/// The digits are drawn monospaced (unlike every other string in the toolkit): each advances a
/// fixed width and the period exactly half that. The digit count is `places + 1`, zero-padded,
/// with a leading `-` for negatives.
///
/// @note **Blink phase convention.** A reset `Blink` (`Blink{}`) is armed on first use
///       (`Blink::armed`), at `kFlashTime`. The cursor follows `ui::blink_lit`: it starts *dark*
///       for one period after the value changes or the widget first renders
///       (`Blink::restart_dark`), and restarts lit on any horizontal tick (`Blink::restart_lit`),
///       even one that moves nothing because it hit a bound. One `Blink` per cursor -- sharing one
///       with a widget that wants a different period would re-anchor it every frame.
///
/// `f.horizontal()` moves @p edit_pos, one place per non-zero tick: a positive tick moves the
/// cursor right (floored at 0), a negative tick moves it left only while the next place up is
/// still reachable inside `range.max`.
///
/// Ports legacy `Decimal::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`): `f.turn()` moves
/// the value by `10^edit_pos` per detent, multiplied by 5 while `f.shift()` is held -- only while
/// @p focused. `range.step` plays no part here; unlike `int_value` this widget does not read it at
/// all. The gold knobs are never read, for the reason `int_value`'s doc gives.
///
/// @note The clamp applies to both ends of `[range.min, range.max]` at once, regardless of turn
///       direction -- an incoming value already outside the range gets pulled back in even on a
///       turn away from the violated bound.
///
/// @param f        Frame to render into and read input from.
/// @param rect     Rect the digits are laid out relative to (horizontally only -- see above).
/// @param value    Edited value, in/out.
/// @param range    Value's bounds. `range.step` is unused here -- see above.
/// @param places   Number of decimal places to zero-pad and place the period after.
/// @param edit_pos Digit position the cursor and select edit amount are anchored to, in/out.
/// @param blink    Cursor blink phase state, armed and advanced by this widget.
/// @param focused  Whether this control currently owns the horizontal and select encoders.
/// @param style    `label` names values that have no cursor; `restart_from_negative` as its doc says.
///                 `unit`, `off_at_zero`, `continuous`, `turn` and `draw` are `int_value`'s and ignored here.
/// @return `Response::changed` set when @p value moved this tick; `Response::focused` echoes
///         @p focused.
core::Response decimal_value(OledFrame& f, gfx::oled::Rect rect, int32_t& value, Range range, uint8_t places,
                             int8_t& edit_pos, core::Blink& blink, bool focused = true, ValueStyle style = {});

/// @brief Renders and edits a windowed, scrollable name list with a cursor, as one call.
///
/// `menu_rect(f)` is the rect that reproduces legacy, and the golden is recorded with it;
/// everything below is relative to it, because `list` already is. The window is `list`'s own
/// pos/tail rule; the cursor moves by `index + turn`, wrapped into `[0, n)` when @p wrap and
/// clamped to it otherwise (@p wrap defaults to false, matching legacy's default). A select turn moves five
/// options a detent while `f.shift()` is held, as `int_value`'s does.
///
/// @note `list`'s own clamping walk is bypassed here -- it cannot wrap -- by rendering `list`
///       through an *unfocused* frame: it draws the window and the highlight and reads no input
///       at all. The press is reported by `enum_value` itself, which has claimed both the turn and
///       the select for the tick.
///
/// @param f            Frame to render into and read input from.
/// @param rect         Rect the list window is laid out in.
/// @param index        Selected index, in/out.
/// @param names        Full option list; only the visible window is materialised as `ListRow`s, so
///                     nothing scales with the list's length. At most `kMaxWindowRows` rows are
///                     drawn.
/// @param state        Published position: `cursor` is @p index, `scroll` the first visible name,
///                     `rows_last` the name count.
/// @param scroll_label Side-scroll state for a name too wide for its row.
/// @param wrap         Whether the cursor wraps at the ends instead of clamping.
/// @return `Response::changed` set when @p index moved; `Response::entered` set on a select
///         press. `Response::focused` is not set -- this widget has no `focused` parameter to
///         echo, since focus lives in the scene that owns the `ListState`.
core::Response enum_value(OledFrame& f, gfx::oled::Rect rect, int32_t& index, std::span<const std::string_view> names,
                          core::ListState& state, core::ScrollText& scroll_label, bool wrap = false);

/// @brief Renders and edits a boolean as a two-row off/on list, with the current row highlighted.
///
/// `menu_rect(f)` is the rect that reproduces legacy, and the golden is recorded with it. This is
/// `list` over @p rect with a two-row span; the "checkbox glyph" some callers expect belongs to a
/// toggle rendered as a *row inside* a parent menu, not to this screen.
///
/// @note A turn does not flip the value by itself -- it selects the row in the turn's direction
///       (equivalent to `setValue(offset > 0)`), and turning further that way does nothing.
///
/// @note **A select press does not change the value.** This widget only renders while the toggle
///       is the current menu item, where a press exits the item rather than flipping it -- the
///       flip-on-press behaviour belongs to the toggle-as-submenu-row case described above, which
///       is a different code path. So a press reports `Response::entered` and leaves
///       `Response::changed` false, and the scene navigates -- exactly as `enum_value` does.
///
/// @param f            Frame to render into and read input from.
/// @param rect         Rect the two-row list is laid out in.
/// @param value        Edited value, in/out.
/// @param off_label    Label for the off row.
/// @param on_label     Label for the on row.
/// @param scroll_label Side-scroll state for a label too wide for its row.
/// @return `Response::changed` set when @p value flipped; `Response::entered` set on a select
///         press.
core::Response toggle(OledFrame& f, gfx::oled::Rect rect, bool& value, std::string_view off_label,
                      std::string_view on_label, core::ScrollText& scroll_label);

/// @brief How one end of a range is spelled -- the caller's half of `Range::getText`
///        (`origin/main:src/deluge/gui/menu_item/range.h`), which is pure virtual there for the same reason it is a
///        function pointer here.
///
/// A plain function pointer with the caller's context beside it, not a callable object: this library allocates
/// nothing and stores no closures. A spelling that reads a setting (`KeyRange`'s sharps or flats) reads it through
/// the context, as `ValueStyle`'s hooks do.
///
/// @param value    The end to spell.
/// @param hook_ctx The caller's context, as `range_value` was given it; may be null.
/// @param scratch  Storage the returned view may point into; it must outlive the `range_value` call.
/// @return The spelling. May point at static storage instead of @p scratch.
using RangeFormatFn = std::string_view (*)(int32_t value, const void* hook_ctx, std::span<char> scratch);

/// @brief The most characters one end of a range may spell, and therefore the scratch
///        `range_value` gives each `RangeFormatFn`.
///
/// Legacy formats both ends into one `shortStringBuffer` (`src/deluge/util/functions.h`), which is 64
/// bytes; the widest thing either shipped formatter produces is an `int32_t`'s eleven digits plus a
/// terminator. Twelve each is that, with the two ends separated so a formatter cannot run into its
/// neighbour's half.
inline constexpr size_t kRangeTextMax = 12;

/// @brief Renders and edits a two-ended range as one huge centred `lower-upper`, with the edge being
///        edited inverted.
///
/// The port of `menu_item::Range` (`origin/main:src/deluge/gui/menu_item/range.cpp`) -- `drawPixelsForOled`,
/// `horizontalEncoderAction` and, through @p clamp, the two subclasses'
/// `selectEncoderAction`s.
///
/// **Layout is legacy's monospaced arithmetic, not `measure()`'s.** `Range::drawPixelsForOled`
/// centres on `kTextHugeSpacingX * character_count` and sizes the highlight the same way, so a
/// narrow glyph does not narrow the box. `int_value` centres on `measure()` because
/// `Integer::drawPixelsForOled` calls `drawStringCentred`, which does. The two are different legacy
/// routines and they stay different here; using `text(Align::Centre)` would move these pixels.
///
/// A consequence worth expecting rather than being surprised by: glyphs *advance* proportionally
/// while the highlight is sized monospaced, so on a string of narrow digits the right-hand box sits
/// a few pixels right of the glyphs it names. That is what the device does today -- the goldens are
/// byte-identical to a replay of `Range::drawPixelsForOled` -- and it is not corrected here; a port
/// that quietly tightened it would be a redesign wearing a port's clothes.
///
///   - the digits sit in a `text_height_for(f.style.value_font)`-tall band at `rect.y + kValueY`,
///     the same band `int_value` uses, cleared before drawing;
///   - the string is `lower`, then `-` and `upper` **unless** @p edge is `Off` and the two ends are equal, which is
///     `Range::drawPixelsForOled`'s `mayShowJustOne` argument (`origin/main:src/deluge/gui/menu_item/range.cpp`);
///   - the highlight inverts one end plus a 1px margin above and below (the `invertArea` call), and nothing at
///     all when @p edge is `Off`.
///
/// @note Ports the two `selectEncoderAction`s together with `horizontalEncoderAction`: legacy edits the value with the
///       *select* encoder (`IntegerRange::selectEncoderAction`,
///       `origin/main:src/deluge/gui/menu_item/integer_range.cpp`; `KeyRange::selectEncoderAction`,
///       `origin/main:src/deluge/gui/menu_item/key_range.cpp`) and picks the edge with the horizontal one
///       (`Range::horizontalEncoderAction`, `origin/main:src/deluge/gui/menu_item/range.cpp`), and this widget reads
///       the same two. `f.turn()` moves the selected edge by `range.step` per detent, multiplied by 5 while `f.shift()`
///       is held, for the reason `int_value`'s doc gives; the gold knobs are never read.
///
/// @note Legacy's `horizontalEncoderAction` refuses to act while shift is held and consults `mayEditRangeEdge`
///       before selecting an edge. Neither is ported: shift is the shell's, and `mayEditRangeEdge`'s only override in
///       the whole firmware is `MultiRange`'s (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`), which is a
///       different editor this widget does not serve. Adding a pair of `bool` allowances is one `if` each if it ever
///       gains a second consumer.
///
/// @param f       Frame to render into and read input from.
/// @param rect    Rect the string is laid out relative to and centred across.
/// @param lower   The low end, in/out.
/// @param upper   The high end, in/out.
/// @param range   The bounds both ends live inside, and the select detent's step.
/// @param edge    Which end is being edited, in/out. The horizontal encoder moves it.
/// @param format  How to spell one end.
/// @param clamp   Which of legacy's two crossing rules applies (`RangeClamp`).
/// @param focused Whether this control currently owns the select and horizontal encoders.
/// @param hook_ctx What @p format is given as its context.
/// @return `changed` when @p lower, @p upper or @p edge actually moved this tick; `focused` echoes
///         @p focused.
core::Response range_value(OledFrame& f, gfx::oled::Rect rect, int32_t& lower, int32_t& upper, Range range,
                           RangeEdge& edge, RangeFormatFn format, RangeClamp clamp, bool focused = true,
                           const void* hook_ctx = nullptr);

/// @name Draw-only value widgets
///
/// Each draws exactly what its editing widget above draws for a given value, from words already finished, and reads
/// no turn: a scene applies the turn to the value first (`ui/widgets/oled/value_steps.h`) and hands the result here.
/// The select press (and, through it, held select) is still the widget's: it reports `Response::entered`.
/// @{

/// @brief `MidiFollowChannel`'s screen: three Apple rows, the second side-scrolling, and @p number (when set) on the
///        third at eight cells in.
struct IntLines {
	std::string_view rows[3] = {};
	std::string_view number = {};
};

/// @brief What `show_int` draws for a value: `ValueStyle`'s drawing fields, with the label as finished text.
struct IntLook {
	std::string_view unit = {};
	bool off_at_zero = false;
	bool continuous = false;
	/// `ValueStyle::label_in_digits`.
	bool label_in_digits = false;
	/// `ValueStyle::label`'s answer for the value; empty for the digits.
	std::string_view label = {};
	/// The item's own screen in place of the digits (`ValueStyle::draw`'s case), or null.
	const IntLines* lines = nullptr;
};

/// @brief `int_value`'s screen for @p value.
/// @param scroll  Side-scroll state for `IntLook::lines`' scrolling row.
/// @param focused Whether the press is this widget's to read.
/// @return `entered` on a select press while @p focused; `focused` echoes it.
core::Response show_int(OledFrame& f, gfx::oled::Rect rect, int32_t value, Range range, const IntLook& look,
                        core::ScrollText& scroll, bool focused = true);

/// @brief What moved on a decimal this tick, for the cursor's blink: a horizontal tick restarts it lit, a value change
///        dark (`decimal_value`'s blink phase convention).
struct DecimalTick {
	bool cursor_moved = false;
	bool value_changed = false;
};

/// @brief `decimal_value`'s screen for @p value with the cursor under @p edit_pos, or @p word in the digits' place
///        with no cursor.
core::Response show_decimal(OledFrame& f, gfx::oled::Rect rect, int32_t value, uint8_t places, int8_t edit_pos,
                            core::Blink& blink, DecimalTick tick, std::string_view word = {}, bool focused = true);

/// @brief `enum_value`'s screen: the window of @p names around @p index. Claims the select; reports `entered` on a
///        press over a non-empty list.
core::Response show_enum(OledFrame& f, gfx::oled::Rect rect, int32_t index, std::span<const std::string_view> names,
                         core::ListState& state, core::ScrollText& scroll_label);

/// @brief `toggle`'s screen for @p value. Claims the select; reports `entered` on a press.
core::Response show_toggle(OledFrame& f, gfx::oled::Rect rect, bool value, std::string_view off_label,
                           std::string_view on_label, core::ScrollText& scroll_label);

/// @brief `range_value`'s screen: @p lower_text, then `-` and @p upper_text unless that is empty (the caller leaves
///        it empty for `mayShowJustOne`), with @p edge's end inverted.
core::Response show_range(OledFrame& f, gfx::oled::Rect rect, RangeEdge edge, std::string_view lower_text,
                          std::string_view upper_text, bool focused = true);

/// @brief The select press a value screen drawn without a value widget reports (the sync level's centred name).
/// @return `entered` on a select press; nothing else set.
core::Response select_press(OledFrame& f);

/// @brief `IntLines` alone, as `show_int` draws them.
void int_lines(OledFrame& f, const IntLines& lines, core::ScrollText& scroll);

/// @}

} // namespace deluge::ui::widgets::oled
