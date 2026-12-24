#pragma once

#include "base/notify/message.h"
#include "gui/l10n/strings.h"

/// @file
/// @brief The text of each notice the engine raises as a code.

namespace deluge::l10n {

/// @brief The l10n string that says @p message.
/// @param message The code the engine raised.
/// @return Its string; `EMPTY_STRING` for `Message::None` and for a value that names no message.
[[nodiscard]] String message_string(base::notify::Message message);

} // namespace deluge::l10n
