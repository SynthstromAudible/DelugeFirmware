#include "ui/scenes/l10n_bridge.h"

#include "base/error.h"
#include "base/notify/message.h"
#include "gui/l10n/error_messages.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/message_text.h"
#include "gui/l10n/strings.h"
import std.compat;

namespace deluge::ui::scenes {

std::string_view text_lookup(uint16_t string_id) {
	if (base::notify::is_message_id(string_id)) {
		return l10n::getView(l10n::message_string(base::notify::message_of(string_id)));
	}
	return l10n::getView(static_cast<l10n::String>(string_id));
}

std::string_view error_lookup(int16_t error_code) {
	return l10n::error_message(static_cast<Error>(error_code));
}

} // namespace deluge::ui::scenes
