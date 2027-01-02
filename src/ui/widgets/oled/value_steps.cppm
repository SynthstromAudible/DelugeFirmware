module;
/// @file
/// @brief What a select turn does to an edited value, as model-free arithmetic: the turn rules the value editors
///        apply, held apart from their drawing so a scene can apply a turn before it presents the value.

export module deluge.ui.widgets.oled.value_steps;
import std.compat;

export namespace deluge::ui::widgets::oled {

/// @brief Bounds an edited value is held inside, and the amount one select detent moves it.
///
/// @note `step` is the amount one select detent moves an integer (`show_int`) or a range
///       (`show_range`) -- legacy's `Integer`/`IntegerRange` step, added raw (`* coarse_step`).
///       `show_decimal` does not read this field at all: its detent moves by `10^edit_pos`
///       instead (see its own doc). There is no fine knob -- the toolkit had one, briefly, and it
///       had no legacy counterpart.
struct Range {
	int32_t min, max, step = 1;
};

/// @brief Which edge of a two-ended range is being edited -- the port of
///        `deluge::gui::menu_item::RangeEdit` (`origin/main:src/deluge/gui/menu_item/range.h`).
///
/// Legacy keeps this one enum on `SoundEditor::editingRangeEdge` (`origin/main:src/deluge/gui/ui/sound_editor.h`), a
/// single global shared by every range item because only one is ever on screen. Here it is a caller-owned in/out
/// parameter, which is what lets the scene keep it per menu depth beside the rest of the page's state.
enum class RangeEdge : uint8_t { Off = 0, Left = 1, Right = 2 };

/// @brief What a detent does to the edge that is *not* being edited when the two would cross.
///
/// Two rules, because legacy has exactly two and they are genuinely different, not two spellings of
/// one:
///
///   * `Push` -- `IntegerRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`):
///     each edge moves freely within `[min, max]` and *drags the other one along* when it would
///     pass it (`if (upper < lower) upper = lower;`). The pair can be moved past each other's old
///     positions; what it cannot do is invert.
///   * `Bound` -- `KeyRange::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/key_range.cpp`): each edge
///     is clamped *against the other* (`lower = clamp(lower + offset, KEY_MIN, upper)`), so an edge
///     stops dead when it reaches its neighbour and the neighbour never moves.
///
/// The difference is visible on the very first detent at a coincident pair, so it is a parameter
/// rather than a simplification: with `Push`, turning the left edge up from `5-5` gives `6-6`; with
/// `Bound` it gives `5-5` and nothing moves.
enum class RangeClamp : uint8_t { Push, Bound };
/// @brief The offset a select turn hands a non-submenu item: @p detents, times 5 while SHIFT is held.
///
/// Ports `SoundEditor::selectEncoderAction`'s `scaledOffset` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), as
/// `select_delta` does from a frame.
int32_t select_offset(int32_t detents, bool shift);

/// @brief `Integer::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): @p value plus
///        @p offset steps of `range.step` (a zero step read as 1), clamped to the range.
int32_t step_int(int32_t value, int32_t offset, Range range);

/// @brief `Decimal::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`): @p value plus @p offset
///        steps of `10^edit_pos`, clamped to the range. With @p restart_from_negative a turn up from below zero starts
///        at minus one step, so its first detent lands on 0 (`osc::RetriggerPhase::selectEncoderAction`).
int32_t step_decimal(int32_t value, int32_t offset, Range range, int8_t edit_pos, bool restart_from_negative);

/// @brief `Decimal::horizontalEncoderAction`: the edit place after a horizontal tick of @p horizontal -- one place
///        right (floored at 0) on a positive tick, one place left while the next place up is still inside
///        `range.max` on a negative one.
int8_t step_decimal_place(int8_t edit_pos, int32_t horizontal, Range range);

/// @brief `Enumeration::selectEncoderAction`: @p index moved by @p offset in `[0, count)`, wrapped when @p wrap and
///        clamped otherwise. An index already outside the range is clamped first.
/// @return 0 when @p count is not positive.
int32_t step_enum(int32_t index, int32_t offset, int32_t count, bool wrap);

/// @brief `Toggle::selectEncoderAction`: `setValue(offset > 0)`, not a flip; no offset leaves @p value.
bool step_toggle(bool value, int32_t offset);

/// @brief `Range::horizontalEncoderAction` (`origin/main:src/deluge/gui/menu_item/range.cpp`): a tick towards the edge
///        already selected switches editing off, any other tick selects the edge it points at.
RangeEdge step_range_edge(RangeEdge edge, int32_t horizontal);

/// @brief A range's two ends after a select turn.
struct RangeStepped {
	int32_t lower, upper;
};

/// @brief The range editors' select turn: @p edge moves by @p offset steps of `range.step` under @p clamp's crossing
///        rule; with no edge selected a coincident pair moves as one and a split one does not move.
RangeStepped step_range(int32_t lower, int32_t upper, RangeEdge edge, int32_t offset, Range range, RangeClamp clamp);

} // namespace deluge::ui::widgets::oled
