#pragma once
#include "gui/l10n/language.h"
#include "util/misc.h"
import std.compat;

namespace deluge::l10n {
std::string_view getView(const deluge::l10n::Language& language, deluge::l10n::String string);
std::string_view getView(deluge::l10n::String string);
const char* get(const deluge::l10n::Language& language, deluge::l10n::String string);
const char* get(deluge::l10n::String string);
} // namespace deluge::l10n
