#pragma once

/// @file
/// @brief The settings reads' log channel, which tools/device_check.py reports from (tools/device_events.py lists the
/// events).

import deluge.base.log;

namespace deluge::storage {

/// @brief The settings reads' events: FLASH-SETTINGS for the flash settings block, CARD-SETTINGS for the card's.
using settings_log = deluge::log::Channel<"settings", deluge::log::Level::Info>;

} // namespace deluge::storage
