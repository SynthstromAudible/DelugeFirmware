export module deluge.ui.widgets.oled.values;
import std.compat;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.core.style;
export import deluge.ui.widgets.oled.frame;
export import deluge.ui.widgets.oled.value_steps;

/// @file
/// @brief The value screens: a number, a decimal, an option list, a toggle and a range, each drawn for a value from
///        words already finished.
///
/// These widgets read no turn. What a select turn does to a value is `ui/widgets/oled/value_steps.cppm`'s arithmetic,
/// which a scene applies to its staged value before it presents it; the widget then draws the result. The select press
/// (and, through it, held select) is still a widget's: each reports it as `Response::entered`.

export namespace deluge::ui::widgets::oled {

/// @brief How a node presents a plain number: the drawing half of legacy's `Integer` subclasses.
struct ValueStyle {
	/// Appended to the digits, truncated to 4 characters.
	std::string_view unit = {};
	/// Draw "OFF" instead of `0` (`IntegerWithOff`).
	bool off_at_zero = false;
	/// `IntegerContinuous::drawPixelsForOled`: the digits in the Big face at `kContinuousValueY` (the huge face at
	/// `kContinuousValueY64` on a 64-row panel), with `Number::drawHorizontalBar(35, 10)`'s value bar inverted over
	/// them.
	bool continuous = false;
	/// With a label: legacy's `drawInteger` override rather than `drawPixelsForOled` -- the text stands in for the
	/// digits only, in their face and band, and a `continuous` value keeps its bar (`arpeggiator::Rhythm`).
	bool label_in_digits = false;
};

/// @brief The largest window `show_enum` materialises on the stack.
inline constexpr int32_t kMaxWindowRows = 8;
static_assert(kMaxWindowRows >= core::kDelugeStyle48.menu_rows && kMaxWindowRows >= core::kDelugeStyle64.menu_rows,
              "the stack window must cover every shipped profile's menu_rows: a profile asking for "
              "more rows than the cap would have list draw the capped count and leave the rest of "
              "the panel holding stale content");

/// @brief How one end of a range is spelled -- the caller's half of `Range::getText`
///        (`origin/main:src/deluge/gui/menu_item/range.h`), which is pure virtual there for the same reason it is a
///        function pointer here.
///
/// A plain function pointer with the caller's context beside it, not a callable object: this library allocates
/// nothing and stores no closures. A spelling that reads a setting (`KeyRange`'s sharps or flats) reads it through
/// the context, as `ValueStyle`'s hooks do.
///
/// @param value    The end to spell.
/// @param hook_ctx The caller's context, as `show_range` was given it; may be null.
/// @param scratch  Storage the returned view may point into; it must outlive the drawing of the range.
/// @return The spelling. May point at static storage instead of @p scratch.
using RangeFormatFn = std::string_view (*)(int32_t value, const void* hook_ctx, std::span<char> scratch);

/// @brief The most characters one end of a range may spell, and therefore the scratch a
///        caller gives each `RangeFormatFn`.
///
/// Legacy formats both ends into one `shortStringBuffer` (`src/deluge/util/functions.h`), which is 64
/// bytes; the widest thing either shipped formatter produces is an `int32_t`'s eleven digits plus a
/// terminator. Twelve each is that, with the two ends separated so a formatter cannot run into its
/// neighbour's half.
inline constexpr size_t kRangeTextMax = 12;

/// @brief `MidiFollowChannel`'s screen: three Apple rows, the second side-scrolling, and @p number (when set) on the
///        third at eight cells in.
struct IntLines {
	std::string_view rows[3] = {};
	std::string_view number = {};
};

/// @brief What `show_int` draws for a value: `ValueStyle`'s fields, with the label as finished text.
struct IntLook {
	std::string_view unit = {};
	bool off_at_zero = false;
	bool continuous = false;
	/// `ValueStyle::label_in_digits`.
	bool label_in_digits = false;
	/// An item whose `drawPixelsForOled` names its value: the text drawn in the huge face in place of the digits, with
	/// no bar; with `label_in_digits` the text takes the digits' place instead, in their face and band, and a
	/// `continuous` value keeps its bar. Empty for the digits.
	std::string_view label = {};
};

/// @brief A plain integer as a huge centred number: legacy `Integer::drawPixelsForOled` and its overrides.
///
/// The digits occupy a `gfx::oled::font(f.style.value_font).line_height`-tall band at `rect.y + kValueY`, centred
/// across `rect.w`; the band is cleared before drawing. `f.bounds()` is the rect that reproduces the legacy full-panel
/// layout, and every golden here is recorded with it. A continuous value draws in the Big face (the huge one on a
/// 64-row panel) with its bar; OFF stands in for 0 with `off_at_zero`, without the unit; a label stands in as
/// `IntLook::label` says.
/// @param focused Whether the press is this widget's to read: @p focused is "am I the current control in my pane",
///                `OledFrame::focused` is "is my pane live", and the press is read only when both hold
///                (`ui/widgets/core/frame_context.cppm`, rules 2 and 3).
/// @return `entered` on a select press while @p focused; `focused` echoes it.
core::Response show_int(OledFrame& f, gfx::oled::Rect rect, int32_t value, Range range, const IntLook& look,
                        bool focused = true);

/// @brief What moved on a decimal this tick, for the cursor's blink.
struct DecimalTick {
	/// A horizontal tick, even one a bound blocked: restarts the blink lit.
	bool cursor_moved = false;
	/// The value moved: restarts the blink dark.
	bool value_changed = false;
};

/// @brief A decimal value: the digits in the huge font with a half-width period @p places from the right, and a
///        blinking underline cursor under the digit at @p edit_pos -- legacy `Decimal::drawPixelsForOled`.
///
/// @note Reproduces the legacy placement: the digits and cursor are drawn at a canvas-absolute y, NOT relative to
///       @p rect, so on the 48-row panel with its hidden rows the digits sit higher relative to the visible area than
///       `show_int`'s do. @p rect is honoured only horizontally: the string is centred across `rect.w`, clipped at
///       `rect.right()`, and the cleared bands span `rect.x .. rect.right()`. `f.bounds()` is the rect that
///       reproduces legacy, and the goldens are recorded with it.
///
/// The digits are drawn monospaced (unlike every other string in the toolkit): each advances a fixed width and the
/// period exactly half that. The digit count is `places + 1`, zero-padded, with a leading `-` for negatives.
///
/// @note **Blink phase convention.** A reset `Blink` (`Blink{}`) is armed on first use (`Blink::armed`), at
///       `kFlashTime`. The cursor follows `ui::blink_lit`: it starts *dark* for one period after the value changes
///       or the widget first draws (`Blink::restart_dark`), and restarts lit on any horizontal tick
///       (`Blink::restart_lit`). One `Blink` per cursor.
///
/// @param word A named value's word (`cv::Volts`' Hz/V, `osc::RetriggerPhase`'s OFF): drawn centred in the huge face on
///             the digits' row with no cursor, and the blink left alone. Empty for the digits.
/// @return `entered` on a select press while @p focused; `focused` echoes it.
core::Response show_decimal(OledFrame& f, gfx::oled::Rect rect, int32_t value, uint8_t places, int8_t edit_pos,
                            core::Blink& blink, DecimalTick tick, std::string_view word = {}, bool focused = true);

/// @brief A windowed, scrollable name list with @p index highlighted: legacy `Enumeration::drawPixelsForOled`.
///
/// `menu_rect(f)` is the rect that reproduces legacy, and the golden is recorded with it. The window is `list`'s own
/// pos/tail rule, and only the visible window is materialised as `ListRow`s (at most `kMaxWindowRows`), so nothing
/// scales with the list's length. `list` is drawn through an unfocused frame: it paints the window and the highlight
/// and reads no input; the press is this widget's.
/// @param state Published position: `cursor` is @p index, `scroll` the first visible name, `rows_last` the name count.
///              Zeroed for an empty list, which draws nothing.
/// @return `entered` on a select press over a non-empty list; the select is claimed either way.
core::Response show_enum(OledFrame& f, gfx::oled::Rect rect, int32_t index, std::span<const std::string_view> names,
                         core::ListState& state, core::ScrollText& scroll_label);

/// @brief A boolean as a two-row off/on list, the current row highlighted: legacy `Toggle::drawPixelsForOled`.
///
/// `menu_rect(f)` is the rect that reproduces legacy. A press on this screen leaves the item without touching the
/// value, as legacy's `Toggle::selectButtonPress` does here (the flip-on-press belongs to a toggle drawn as a row
/// inside a parent menu), so it is reported and the scene navigates.
/// @return `entered` on a select press; the select is claimed either way.
core::Response show_toggle(OledFrame& f, gfx::oled::Rect rect, bool value, std::string_view off_label,
                           std::string_view on_label, core::ScrollText& scroll_label);

/// @brief A two-ended range as one huge centred `lower-upper`, the edge being edited inverted: legacy
///        `Range::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/range.cpp`).
///
/// **Layout is legacy's monospaced arithmetic, not `measure()`'s.** `Range::drawPixelsForOled` centres on
/// `kTextHugeSpacingX * character_count` and sizes the highlight the same way, so a narrow glyph does not narrow the
/// box; `show_int` centres on `measure()` because `Integer::drawPixelsForOled` calls `drawStringCentred`. Glyphs
/// *advance* proportionally while the highlight is sized monospaced, so on narrow digits the right-hand box sits a few
/// pixels right of the glyphs it names, as the device does.
///
///   - the digits sit in a value-font-line-tall band at `rect.y + kValueY`, the same band `show_int` uses, cleared
///     one row taller top and bottom (the highlight's extent);
///   - the string is @p lower_text, then `-` and @p upper_text unless that is empty: the caller leaves it empty when
///     no edge is selected and the ends are equal (`mayShowJustOne`);
///   - the highlight inverts one end plus a 1px margin above and below, and nothing when @p edge is `Off`.
/// @return `entered` on a select press while @p focused; `focused` echoes it.
core::Response show_range(OledFrame& f, gfx::oled::Rect rect, RangeEdge edge, std::string_view lower_text,
                          std::string_view upper_text, bool focused = true);

/// @brief The select press a value screen drawn without a value widget reports (the sync level's centred name, an
///        item's own lines).
/// @param focused What `Response::focused` echoes, as the value widgets' do.
/// @return `entered` on a select press; `focused` echoes @p focused.
core::Response select_press(OledFrame& f, bool focused = false);

/// @brief An item's own screen in place of an integer's digits (`midi::FollowChannel::drawInteger`): `IntLines`' three
///        rows, laid out as `MidiCommandItem` lays the same rows.
void int_lines(OledFrame& f, const IntLines& lines, core::ScrollText& scroll);

} // namespace deluge::ui::widgets::oled
