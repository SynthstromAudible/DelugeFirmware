#pragma once

/// @file
/// @brief The text of each notice the engine raises as a code (`base/notify/message.h`), as its id: callers read it
///        through the locale in use.

#include "base/notify/message.h"

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

/// @brief The id of the text that says @p message.
/// @param message The code the engine raised.
/// @return Its text's id; `TextId::Empty` for `Message::None` and for a value that names no message.
[[nodiscard]] l10n::TextId message_string(base::notify::Message message);

} // namespace deluge::ui::scenes::services
