#include "ports/tempo_automation.h"

#include "playback/playback_handler.h"
#include "ports/string_notice.h"

import deluge.ui.l10n.id;

namespace deluge::gui::ui {

void clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	deluge::base::notify::notice(deluge::ui::l10n::TextId::AutomationCleared);
}

} // namespace deluge::gui::ui
