#pragma once
// The legacy lookups over deluge.ui.l10n (src/ui/l10n), until the migration's last wave: the text of a string in the
// locale in use.
#include "gui/l10n/strings.h"
import std;

namespace deluge::l10n {
/// @brief @p string's text in the locale in use.
std::string_view getView(deluge::l10n::String string);
/// @brief @p string's text in the locale in use, NUL-terminated.
const char* get(deluge::l10n::String string);
} // namespace deluge::l10n
