#pragma once
#include "plugin/types/param.h"

#include <array>
#include <cstdint>
#include <optional>

/// @file
/// @brief The performance view's layout file (`SETTINGS/PerformanceView.XML`): read once a visit asks for it, written
///        when the user saves. The host owns the file's format; the scene sends and receives plain columns.

namespace deluge::ui::scenes::bind {

/// @brief What the layout file holds, column by column.
struct PerformanceLayout {
	struct Column {
		std::optional<deluge::plugin::ParamId> param; ///< none: an empty column
		std::array<int32_t, 8> row_values{};          ///< knob positions, -64..64
		std::array<bool, 8> rows_read{};              ///< which rows the file gave (the others keep their values)
		bool held = false;                            ///< the file's hold status: the column's press is latched
		std::optional<int8_t> held_row;               ///< the latched row
		std::optional<int32_t> previous_knob_pos;     ///< where the latched param returns on release
	};
	std::array<Column, 16> columns{};
};

/// @brief Where a read stands.
enum class LayoutRead : uint8_t {
	Pending,   ///< not done yet
	Absent,    ///< the card has no layout file
	Malformed, ///< the file could not be read
	Ready,     ///< the layout was read
};

class PerformanceLayouts {
public:
	virtual ~PerformanceLayouts() = default;
	/// @brief Start reading the layout file (once per boot: a later call finds it already read).
	virtual void request_read() = 0;
	/// @brief Where the read stands; fills @p out when it is `Ready`.
	[[nodiscard]] virtual LayoutRead poll(PerformanceLayout& out) = 0;
	/// @brief Write @p layout to the card, queued or inline as the card allows.
	/// @return Whether the write was taken.
	virtual bool write(const PerformanceLayout& layout) = 0;
};

} // namespace deluge::ui::scenes::bind
