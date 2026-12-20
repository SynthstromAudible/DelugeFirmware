#pragma once

/// @file
/// @brief The boot's log channel: the milestones tools/device_check.py and tools/rig_session.py wait for and time, as
/// events (tools/device_events.py lists them).

import deluge.base.log;

namespace deluge {

/// @brief The boot's events: BOOT-MAIN-LOOP when the app enters its main loop, BOOT-FIRST-FRAME when the first OLED
/// frame is sent.
using boot_log = deluge::log::Channel<"boot", deluge::log::Level::Info>;

} // namespace deluge
