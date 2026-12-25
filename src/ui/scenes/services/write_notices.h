#pragma once

/// @file
/// @brief The popups a write's refusal raises, from what the write port says it ran into.

#include "base/notify/notice_queue.h"
#include "ui/scenes/bind/ports/write_sink.h"

import std.compat;
import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

/// @brief Reset Param Values' refusal said: "RECORDING IN PROGRESS" while the arrangement records, else the error it
///        ran into; nothing when it was taken, or for no song.
inline void show_reset(const std::expected<void, bind::ResetRefusal>& reset) {
	if (reset.has_value()) {
		return;
	}
	if (reset.error().recording) {
		(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(l10n::TextId::RecordingInProgress)),
		                                 0, false);
		return;
	}
	if (reset.error().error.has_value()) {
		base::notify::notice_error_code(reset.error().error->code);
	}
}

} // namespace deluge::ui::scenes::services
