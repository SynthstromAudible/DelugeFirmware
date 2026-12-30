#pragma once

/// @file
/// @brief The text the display shows for an error code, as its id: callers read it through the locale in use.

#include "base/error.h"

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

/// @brief The id of the text shown for @p error.
/// @param error The code to describe.
/// @return Its text's id; the generic error text's for a code with no text of its own.
[[nodiscard]] l10n::TextId error_message(Error error);

} // namespace deluge::ui::scenes::services
