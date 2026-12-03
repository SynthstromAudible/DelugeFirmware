#pragma once

/// @file
/// @brief The arrangement's navigation and follow mode, written: what the arranger and the automation view's arranger
///        context both scroll, zoom and toggle.

#include "ui/scenes/bind/ports/arrangement_rows.h"

namespace deluge::ui::scenes::bind {

/// @brief Where the arrangement is scrolled and zoomed, and whether it follows the play cursor: the song's own
///        arrangement navigation, which undo records and the song file keeps.
class ArrangementScroll {
public:
	virtual ~ArrangementScroll() = default;
	/// @brief The arrangement scrolled and zoomed to @p navigation; the rows follow its y scroll.
	virtual void set_navigation(ArrangementNavigation navigation) = 0;
	/// @brief Whether the screen follows the play cursor (CROSS_SCREEN's mode, kept with the song).
	[[nodiscard]] virtual bool follow_mode() const = 0;
	/// @brief The follow mode set to @p on: its LED lit to match, and the screen following the cursor now when the
	///        cursor is on it, or no longer following.
	virtual void set_follow_mode(bool on) = 0;
};

} // namespace deluge::ui::scenes::bind
