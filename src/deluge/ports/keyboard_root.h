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
/// @brief What the code outside the keyboard view asks of it: each a call on `KeyboardScene` while the keyboard is the
///        root, its grid drawn again after.

class Instrument;

namespace deluge::ports {

/// @brief The keyboard's held notes ended, while it is the root.
void keyboard_exit_audition();
/// @brief The song's scale changed: the keyboard's layouts follow it, while it is the root.
void keyboard_scale_changed();
/// @brief The keyboard's layout picked again for the current clip's kind, while it is the root. From any other root
///        the keyboard picks it as it next opens, where its popup shows.
void keyboard_refresh_layout();
/// @brief The current clip's instrument is now @p instrument (null: nothing): the keyboard's columns follow its kind
///        whichever view is the root, as main's `checkNewInstrument` ran; its grid is drawn again if it is the root.
void keyboard_instrument_changed(Instrument* instrument);

} // namespace deluge::ports
