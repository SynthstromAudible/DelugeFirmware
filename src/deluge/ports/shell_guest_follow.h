/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

/// @file
/// @brief The shell's one arrangement follow, for the arranger, the playback side and the scenes to share.
///
/// Its own header, not `shell_guest_services.h`'s, because it names a service type. Unlike
/// `shell_guest_note_session.h` it includes the type whole: the arranger's root and the shell host read and write the
/// follow itself, and `Follow` is a pure value with no seam of its own to stand between them. The playback side, which
/// may not include it, writes the start scroll through `arrangerPlaybackStartedWithScroll` (`arranger_root.h`). The
/// accessor is in `deluge::gui`: a `deluge::gui::ui` opened here would capture every `ui::scenes` spelled inside
/// `deluge::gui` in a file that includes it.

#include "ui/scenes/services/follow.h"

namespace deluge::gui {

/// @brief The one `Follow`, beside the guest's services and back to its first state when they let go of the song
///        (`forgetShellServicesSong`). It holds no reference into the shell, so it lives in SDRAM from boot.
deluge::ui::scenes::services::Follow& shared_arrangement_follow();

} // namespace deluge::gui
