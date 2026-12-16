#pragma once
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "util/misc.h"
#include <array>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string_view>

namespace deluge::l10n {
std::string_view getView(const deluge::l10n::Language& language, deluge::l10n::String string);
std::string_view getView(deluge::l10n::String string);
const char* get(const deluge::l10n::Language& language, deluge::l10n::String string);
const char* get(deluge::l10n::String string);
} // namespace deluge::l10n
