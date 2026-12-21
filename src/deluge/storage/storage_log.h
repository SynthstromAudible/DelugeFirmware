#pragma once

/// @file
/// @brief The storage area's log channel: card, file, song and preset I/O.

import deluge.base.log;

namespace deluge::storage {

/// @brief Storage lines: card, file, song and preset I/O; failures at warn.
using storage_log = deluge::log::Channel<"storage">;

} // namespace deluge::storage
