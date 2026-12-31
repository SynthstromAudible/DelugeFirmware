#pragma once

/// @file
/// @brief The UI area's log channel: views, menus and the shell.

import deluge.base.log;

namespace deluge::gui {

/// @brief UI lines: views, menus and the shell.
using ui_log = deluge::log::Channel<"ui">;

} // namespace deluge::gui
