#pragma once

/// @file
/// @brief The error a port's write ran into, as the host names it: the scenes say it
///        (`base::notify::notice_error_code`).

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief An error a host write ran into, as `base::notify::notice_error_code` takes it.
struct ErrorCode {
	int16_t code = 0;
	bool operator==(const ErrorCode&) const = default;
};

} // namespace deluge::ui::scenes::bind
