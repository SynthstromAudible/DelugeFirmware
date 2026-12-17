#include "ui/scenes/services/follow.h"

#include "base/divide.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

namespace {

/// @brief How near a playback end's scroll must land to the start scroll to go back to it exactly: within
///        `x_zoom >> kNearShift` ticks either side. It is the bound legacy's test spells (a sixteenth of a square,
///        shifted by the screen's width magnitude), read as the "near" test it intends.
constexpr uint32_t kNearShift = 4;

/// @brief The square @p pos falls in on a screen scrolled to @p x_scroll, @p x_zoom ticks a square: rounded down, so a
///        position left of the screen is a negative square.
[[nodiscard]] int32_t square_of(int32_t pos, int32_t x_scroll, uint32_t x_zoom) {
	return static_cast<int32_t>(base::floor_div(int64_t{pos} - x_scroll, int64_t{x_zoom}));
}

} // namespace

void Follow::reassess(bool mode_on, std::optional<int32_t> pos, const bind::ArrangementNavigation& nav) {
	following_ = false;
	if (!mode_on || !pos.has_value() || nav.x_zoom == 0) {
		return;
	}
	const int64_t screen_end = int64_t{nav.x_scroll} + int64_t{kColumns} * nav.x_zoom;
	following_ = *pos >= nav.x_scroll && *pos < screen_end;
	if (following_) {
		squares_behind_ = square_of(*pos, nav.x_scroll, nav.x_zoom);
	}
}

std::optional<int32_t> Follow::scroll_for(int32_t pos, const bind::ArrangementNavigation& nav) {
	if (!following_ || nav.x_zoom == 0) {
		return std::nullopt;
	}
	const int64_t wanted = (base::floor_div(pos, nav.x_zoom) - squares_behind_) * int64_t{nav.x_zoom};
	if (wanted == nav.x_scroll) {
		return std::nullopt;
	}
	if (wanted < 0) {
		squares_behind_ = square_of(pos, 0, nav.x_zoom);
		return 0;
	}
	return static_cast<int32_t>(wanted);
}

int32_t Follow::scroll_at_end(int32_t started_at_pos, const bind::ArrangementNavigation& nav) const {
	if (nav.x_zoom == 0) {
		return start_scroll_;
	}
	const int64_t zoom = nav.x_zoom;
	const int64_t at_end =
	    std::max<int64_t>(0, (base::floor_div(started_at_pos + (zoom >> 1), zoom) - squares_behind_) * zoom);
	const int64_t near = nav.x_zoom >> kNearShift;
	if (at_end > start_scroll_ - near && at_end < start_scroll_ + near) {
		return start_scroll_;
	}
	return static_cast<int32_t>(at_end);
}

} // namespace deluge::ui::scenes::services
