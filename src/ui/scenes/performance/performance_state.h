#pragma once
#include "host/chains/params.h"
#include "project/owner_plugin.h"
#include "ui/gfx/grid/palette.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

/// @file
/// @brief The performance scene's plain state: the sixteen FX columns' layout (which song param each controls, the
///        value each of its eight rows sets, its colours), each column's press, and the editing mode.

namespace deluge::ui::scenes::performance {

inline constexpr size_t kColumns = 16;
inline constexpr size_t kRows = 8;

/// @brief Which editing mode SHIFT + KEYBOARD has walked to.
enum class EditingMode : uint8_t {
	Off,   ///< performing: a pad sets its column's param to its row's value
	Value, ///< a pad picks a row whose value the select encoder edits
	Param, ///< a pad picks a column whose param a shortcut pad changes
};

/// @brief One column's layout: the song param it controls (none for an empty column), its rows' values as knob
///        positions (-64..64), and its colours.
struct ColumnLayout {
	std::optional<deluge::plugin::ParamId> param;
	std::array<int32_t, kRows> row_values{};
	RGB colour{};
	RGB tail{};
};

/// @brief One column's press: the row lit (the row whose value the param holds), whether its pad is held rather than
///        latched, and the knob position a release returns the param to.
struct ColumnPress {
	std::optional<int8_t> lit_row;
	bool held = false;
	std::optional<int32_t> previous_knob_pos;
};

/// @brief The scene's state.
struct PerformanceState {
	std::array<ColumnLayout, kColumns> layout{};
	std::array<ColumnPress, kColumns> press{};
	EditingMode mode = EditingMode::Off;
	bool any_changes_to_save = false;
};

/// @brief The rows' values of a column that controls no delay param: knob positions from -64 to 64 in eight steps.
inline constexpr std::array<int32_t, kRows> kRowValues = {-64, -46, -27, -9, 9, 27, 46, 64};
/// @brief The rows' values of the delay amount's column, which tops out at half.
inline constexpr std::array<int32_t, kRows> kDelayRowValues = {-64, -55, -46, -37, -28, -19, -10, -1};

/// @brief The layout a card with no layout file opens on: legacy's default, column by column.
[[nodiscard]] std::array<ColumnLayout, kColumns> default_layout();

} // namespace deluge::ui::scenes::performance
