#include "ports/tempo_automation.h"

#include "gui/l10n/strings.h"
#include "playback/playback_handler.h"
#include "ports/string_notice.h"

namespace deluge::gui::ui {

void clear_tempo_automation() {
	playbackHandler.commandClearTempoAutomation();
	deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_AUTOMATION_CLEARED);
}

} // namespace deluge::gui::ui
