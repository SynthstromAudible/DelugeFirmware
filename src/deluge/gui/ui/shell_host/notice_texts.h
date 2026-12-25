#pragma once

/// @file
/// @brief The words the legacy display shows for an error code and for an engine message, in the locale in use: the
///        scenes' maps (`ui/scenes/services/error_messages.h`, `message_text.h`), resolved, for `hid/display`, which
///        reaches the scenes only through the host.

#include "base/error.h"
#include "base/notify/message.h"

namespace deluge::gui::shell_host {

/// @brief The text shown for @p error.
/// @param error The code to describe.
/// @return Its text, NUL-terminated; the generic error text for a code with no text of its own.
[[nodiscard]] const char* errorText(Error error);

/// @brief The text that says @p message.
/// @param message The code the engine raised.
/// @return Its text, NUL-terminated; empty for `Message::None`.
[[nodiscard]] const char* messageText(base::notify::Message message);

} // namespace deluge::gui::shell_host
