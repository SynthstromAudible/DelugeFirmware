#pragma once

/// @file
/// @brief Played automation's notice as the shell's knobs take it, for the specs that ask whether a change arms the
///        show of what it moved.

#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/shell_guest_knobs.h"
#include "project/param_notices.h"
#include "ui/scenes/services/mod_knobs.h"

#include <cstdint>

namespace deluge::ui::scenes::spec {

/// @brief Drop played automation's notice, so the next question starts from none.
inline void forget_played_automation() {
	(void)project::take_param_automation();
}

/// @brief Whether the shared knobs, taking the notice posted since the last question, arm their show: their tick
///        after `Dirty::PlayedAutomation` drains. The knobs are ticked on to the show's deadline after, so the next
///        question starts with nothing armed.
inline bool played_automation_arms_show() {
	services::ModKnobs& knobs = gui::ui::sharedModKnobs();
	base::notify::DirtySet played;
	played.raise(base::notify::Dirty::PlayedAutomation);
	knobs.on_model_changed(played);
	const uint32_t now = deluge::app::ui_host().now_ms();
	knobs.tick(now, 0);
	const bool armed = knobs.automation_display_pending();
	knobs.tick(now + 25, 25);
	return armed;
}

} // namespace deluge::ui::scenes::spec
