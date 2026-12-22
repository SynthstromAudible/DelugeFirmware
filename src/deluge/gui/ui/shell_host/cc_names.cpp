#include "gui/ui/shell_host/cc_names.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include <etl/string.h>

import std.compat;

namespace deluge::gui::shell_host {

bool append_cc_name(etl::istring& buffer, int32_t cc, std::string_view user_name) {
	using l10n::String;
	if (cc == CC_NUMBER_NONE) {
		buffer.append(l10n::get(String::STRING_FOR_NO_PARAM));
	}
	else if (cc == CC_NUMBER_PITCH_BEND) {
		buffer.append(l10n::get(String::STRING_FOR_PITCH_BEND));
	}
	else if (cc == CC_NUMBER_AFTERTOUCH) {
		buffer.append(l10n::get(String::STRING_FOR_CHANNEL_PRESSURE));
	}
	else if (cc == CC_EXTERNAL_MOD_WHEEL || cc == CC_NUMBER_Y_AXIS) {
		buffer.append(l10n::get(String::STRING_FOR_MOD_WHEEL));
	}
	else {
		// A name the user set for this CC shows instead of its number.
		if (!user_name.empty()) {
			buffer.append(user_name.data());
			return true;
		}
		buffer.append("CC ");
		std::array<char, 12> digits{};
		const auto written = std::to_chars(digits.data(), digits.data() + digits.size(), cc);
		buffer.append(digits.data(), static_cast<size_t>(written.ptr - digits.data()));
	}
	return false;
}

} // namespace deluge::gui::shell_host
