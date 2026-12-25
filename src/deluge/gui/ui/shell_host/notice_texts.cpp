#include "gui/ui/shell_host/notice_texts.h"

#include "base/error.h"
#include "base/notify/message.h"
#include "ui/scenes/services/error_messages.h"
#include "ui/scenes/services/message_text.h"

import deluge.ui.l10n;

namespace deluge::gui::shell_host {

const char* errorText(Error error) {
	return ui::l10n::c_str(ui::scenes::services::error_message(error));
}

const char* messageText(base::notify::Message message) {
	return ui::l10n::c_str(ui::scenes::services::message_string(message));
}

} // namespace deluge::gui::shell_host
