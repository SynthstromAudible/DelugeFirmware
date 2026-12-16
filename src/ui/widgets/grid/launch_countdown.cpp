#include "ui/widgets/grid/launch_countdown.h"
#include <cstdint>
#include <optional>

namespace deluge::ui::widgets::grid {

std::optional<uint8_t> launch_countdown_column(int32_t sixteenths_remaining, bool enabled) {
	constexpr int32_t kColumns = 16;
	if (!enabled || sixteenths_remaining <= 0 || sixteenths_remaining > kColumns) {
		return std::nullopt;
	}
	return static_cast<uint8_t>(kColumns - sixteenths_remaining);
}

} // namespace deluge::ui::widgets::grid
