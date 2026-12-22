#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
import std;
import deluge.ui.l10n;

namespace deluge::l10n {

std::string_view getView(deluge::l10n::String string) {
	return deluge::ui::l10n::current().catalog.text(string);
}

const char* get(deluge::l10n::String string) {
	return deluge::ui::l10n::current().catalog.c_str(string);
}

} // namespace deluge::l10n
