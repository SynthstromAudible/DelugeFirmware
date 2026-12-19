#pragma once

/// @file
/// @brief An application `Error` as the scenes' ports carry it.

#include "base/error.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;

namespace deluge::gui::shell_host {

/// @return @p e as the scenes say it (`services::show_error`).
[[nodiscard]] inline deluge::ui::scenes::bind::ErrorCode error_code(Error e) {
	return {.code = static_cast<int16_t>(std::to_underlying(e))};
}

} // namespace deluge::gui::shell_host
