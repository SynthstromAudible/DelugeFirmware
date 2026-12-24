#pragma once

/// @file
/// @brief The human-interface area's log channel: buttons, pads, encoders and the displays.

import deluge.base.log;

namespace deluge::hid {

/// @brief HID lines: buttons, pads, encoders and the displays.
using hid_log = deluge::log::Channel<"hid">;

} // namespace deluge::hid
