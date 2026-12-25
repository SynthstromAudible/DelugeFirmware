#include "gui/ui/tempo_automation.h"

import deluge.ui.l10n.id;
#include "gui/ui/string_notice.h"
#include "playback/playback_handler.h"

namespace deluge::gui::ui {

void clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	deluge::base::notify::notice(deluge::ui::l10n::TextId::AutomationCleared);
}

} // namespace deluge::gui::ui
