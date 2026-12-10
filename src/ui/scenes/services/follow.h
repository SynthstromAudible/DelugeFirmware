#pragma once

#include "ui/scenes/bind/ports/arrangement_rows.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

/// @brief The arrangement's play-cursor follow: whether the screen scrolls with the cursor now, how many squares the
///        cursor sits right of the screen's left edge while it does, and where the screen was when playback began.
///        One per shell: the arranger and the automation view's arranger context share it, and the playback side
///        reaches it through the arranger's root. Pure: no model, no clock; every division is through the FPU.
class Follow {
public:
	/// @brief The main pads' columns.
	static constexpr int32_t kColumns = 16;

	/// @brief Following judged again at @p pos (`reassessWhetherDoingAutoScroll`): on only while @p mode_on, with
	///        @p pos (none: the arrangement does not play) on the screen @p nav shows.
	void reassess(bool mode_on, std::optional<int32_t> pos, const bind::ArrangementNavigation& nav);
	/// @brief Following stops (the mode turned off, a scroll by hand that leaves the cursor).
	void stop() { following_ = false; }
	[[nodiscard]] bool following() const { return following_; }
	[[nodiscard]] int32_t squares_behind() const { return squares_behind_; }

	/// @brief Playback began with the screen at @p x_scroll.
	void playback_started(int32_t x_scroll) { start_scroll_ = x_scroll; }
	[[nodiscard]] int32_t start_scroll() const { return start_scroll_; }

	/// @brief The scroll a frame with the cursor at @p pos shows while following (`graphicsRoutine`): the cursor kept
	///        `squares_behind()` from the left edge, never left of 0 (where the squares behind are measured again).
	/// @return The new scroll; none when the cursor's square asks for the one @p nav shows, or when not following. A
	///         cursor that asks for a scroll left of 0 gets 0 even when @p nav shows 0, so the squares behind are
	///         measured again there.
	[[nodiscard]] std::optional<int32_t> scroll_for(int32_t pos, const bind::ArrangementNavigation& nav);
	/// @brief The scroll playback's end goes back to (`autoScrollOnPlaybackEnd`) for playback begun at
	///        @p started_at_pos: the cursor's screen at the start, or the start scroll itself when that is within
	///        `nav.x_zoom >> 4` ticks of it (only then).
	[[nodiscard]] int32_t scroll_at_end(int32_t started_at_pos, const bind::ArrangementNavigation& nav) const;

	/// @brief Everything back to its first state (a song loaded).
	void reset() { *this = Follow{}; }

private:
	bool following_ = false;
	int32_t squares_behind_ = 0;
	int32_t start_scroll_ = 0;
};

} // namespace deluge::ui::scenes::services
