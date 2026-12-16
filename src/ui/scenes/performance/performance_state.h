#pragma once
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "project/owner_plugin.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

/// @file
/// @brief The performance scene's plain state: the sixteen FX columns' layout (which song param each controls, the
///        value each of its eight rows sets, its colours), each column's press, and the editing mode.

namespace deluge::ui::scenes::performance {

/// @brief A knob position's offset from the stored 0..128 to the -64..64 the columns hold, and the stored top.
inline constexpr int32_t kKnobPosOffset = 64;
inline constexpr int32_t kMaxKnobPos = 128;

inline constexpr size_t kColumns = 16;
inline constexpr size_t kRows = 8;

/// @brief Which editing mode SHIFT + KEYBOARD has walked to.
enum class EditingMode : uint8_t {
	Off,   ///< performing: a pad sets its column's param to its row's value
	Value, ///< a pad picks a row whose value the select encoder edits
	Param, ///< a pad picks a column whose param a shortcut pad changes
};

/// @brief One song param a column may control: its shortcut pad in the param editor and its colours.
struct SongParam {
	deluge::plugin::ParamId param{};
	int8_t x = 0; ///< the param editor's shortcut pad
	int8_t y = 0;
	RGB colour{};
	RGB tail{};
};

/// @brief One column's layout: the song param it controls (none for an empty column), the shortcut it was picked from,
///        its rows' values as knob positions (-64..64), and its colours.
struct ColumnLayout {
	std::optional<deluge::plugin::ParamId> param;
	std::optional<int8_t> shortcut_x;
	std::optional<int8_t> shortcut_y;
	std::array<int32_t, kRows> row_values{};
	RGB colour{};
	RGB tail{};
	[[nodiscard]] bool operator==(const ColumnLayout&) const = default;
};

/// @brief One column's press, as legacy's `FXColumnPress`: the row pressed, whether its press is latched (a short
///        tap; a long press returns the param when it is let go), when it was pressed, the knob position a release
///        returns the param to, and the one it set.
struct ColumnPress {
	std::optional<int8_t> row;
	bool latched = false;
	uint32_t pressed_at_ms = 0;
	std::optional<int32_t> previous_knob_pos;
	std::optional<int32_t> current_knob_pos;
	[[nodiscard]] bool operator==(const ColumnPress&) const = default;
};

/// @brief A pad press the editing modes and the release logic remember, as legacy's `PadPress`.
struct PadPress {
	bool active = false;
	std::optional<int8_t> x;
	std::optional<int8_t> y;
	std::optional<deluge::plugin::ParamId> param;
};

/// @brief What the OLED shows: the view's own display, or one column's param and value.
struct FxDisplay {
	deluge::plugin::ParamId param{};
	int32_t value = 0;      ///< the number shown, or the knob position for a quantized stutter
	bool quantized = false; ///< the value is shown as a stutter length
};

/// @brief What the card's layout file holds, the change status compares against.
struct SavedLayout {
	std::array<ColumnLayout, kColumns> layout{};
	std::array<ColumnPress, kColumns> press{};
};

/// @brief The scene's state.
struct PerformanceState {
	std::array<ColumnLayout, kColumns> layout{};
	SavedLayout saved{}; ///< the layout as last read from or written to the card
	std::array<ColumnPress, kColumns> press{};
	/// A press an undo left on no row: a redo that brings its value back restores it (as legacy's press record did).
	std::array<std::optional<ColumnPress>, kColumns> undone{};
	std::array<ColumnPress, kColumns> backup{}; ///< the presses before the last press changed them
	bool backed_up = false;
	PadPress first_press{};
	PadPress last_press{};
	std::optional<FxDisplay> fx_display; ///< none: the view's own display
	/// The knob position the scene last wrote to each column's param: what the song should still hold unless something
	/// else (an undo, a redo, an outside write) moved it.
	std::array<std::optional<int32_t>, kColumns> written{};
	EditingMode mode = EditingMode::Off;
	bool any_changes_to_save = false;
};

/// @brief The rows' values of a column that controls no delay param: knob positions from -64 to 64 in eight steps.
inline constexpr std::array<int32_t, kRows> kRowValues = {-64, -46, -27, -9, 9, 27, 46, 64};
/// @brief The rows' values of the delay amount's column, which tops out at half.
inline constexpr std::array<int32_t, kRows> kDelayRowValues = {-64, -55, -46, -37, -28, -19, -10, -1};

/// @brief The stutter column's rows' values while the song's stutter is quantized: one per stutter length.
inline constexpr std::array<int32_t, kRows> kQuantizedStutterRowValues = {-52, -37, -22, -7, 8, 23, 38, 53};

/// @brief The song params a column may control, as the param editor's shortcuts offer them.
[[nodiscard]] std::span<const SongParam> song_params();

/// @brief The song param whose shortcut is pad (@p x, @p y), if any.
[[nodiscard]] const SongParam* shortcut_at(int32_t x, int32_t y);

/// @brief The layout a card with no layout file opens on: legacy's default, column by column.
[[nodiscard]] std::array<ColumnLayout, kColumns> default_layout();

} // namespace deluge::ui::scenes::performance
