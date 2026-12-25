#include "gui/ui/shell_host/cc_names.h"

#include "definitions_cxx.hpp"
import deluge.ui.l10n;
#include <etl/string.h>

import std.compat;

namespace deluge::gui::shell_host {

bool append_cc_name(etl::istring& buffer, int32_t cc, std::string_view user_name) {
	using deluge::ui::l10n::TextId;
	if (cc == CC_NUMBER_NONE) {
		buffer.append(deluge::ui::l10n::c_str(TextId::NoParam));
	}
	else if (cc == CC_NUMBER_PITCH_BEND) {
		buffer.append(deluge::ui::l10n::c_str(TextId::PitchBend));
	}
	else if (cc == CC_NUMBER_AFTERTOUCH) {
		buffer.append(deluge::ui::l10n::c_str(TextId::ChannelPressure));
	}
	else if (cc == CC_EXTERNAL_MOD_WHEEL || cc == CC_NUMBER_Y_AXIS) {
		buffer.append(deluge::ui::l10n::c_str(TextId::ModWheel));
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
