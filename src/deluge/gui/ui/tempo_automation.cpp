#include "gui/ui/tempo_automation.h"

#include "gui/l10n/strings.h"
#include "gui/ui/string_notice.h"
#include "playback/playback_handler.h"

namespace deluge::gui::ui {

void clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_AUTOMATION_CLEARED);
}

} // namespace deluge::gui::ui
