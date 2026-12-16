#pragma once

/// @file
/// @brief Where a button sits on the board's matrix, for specs that press it as the hardware would.

#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace deluge::ui::scenes::spec {

/// @brief `deluge_profile()`'s button matrix, inverted: the `(x, y)` a `DELUGE_EVENT_BUTTON` carries for @p b.
///        Read off `BoardProfile::button_by_matrix`, so the layout has one copy.
/// @return `{x, y}`, or `{255, 255}` if the profile has no cell for it.
inline std::pair<uint8_t, uint8_t> board_xy(deluge::ui::shell::ButtonId b) {
	const deluge::ui::shell::BoardProfile& p = deluge::ui::scenes::deluge_profile();
	for (uint8_t y = 0; y < p.button_rows; y++) {
		for (uint8_t x = 0; x < p.button_cols; x++) {
			const size_t i = static_cast<size_t>(y) * p.button_cols + x;
			if (i < p.button_by_matrix.size() && p.button_by_matrix[i] == b) {
				return {x, y};
			}
		}
	}
	return {255, 255};
}

} // namespace deluge::ui::scenes::spec
