#include "gui/ui/tempo_automation.h"

#include "gui/ui/string_notice.h"
#include "playback/playback_handler.h"

import deluge.ui.l10n.id;

namespace deluge::gui::ui {

void clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	deluge::base::notify::notice(deluge::ui::l10n::TextId::AutomationCleared);
}

} // namespace deluge::gui::ui
