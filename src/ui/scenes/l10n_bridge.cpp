#include "ui/scenes/l10n_bridge.h"

#include "base/error.h"
#include "base/notify/message.h"
#include "ui/scenes/services/error_messages.h"
#include "ui/scenes/services/message_text.h"
import std.compat;
import deluge.ui.l10n;

namespace deluge::ui::scenes {

std::string_view text_lookup(uint16_t string_id) {
	if (base::notify::is_message_id(string_id)) {
		return l10n::text(services::message_string(base::notify::message_of(string_id)));
	}
	return l10n::text(static_cast<l10n::TextId>(string_id));
}

std::string_view error_lookup(int16_t error_code) {
	return l10n::text(services::error_message(static_cast<Error>(error_code)));
}

} // namespace deluge::ui::scenes
