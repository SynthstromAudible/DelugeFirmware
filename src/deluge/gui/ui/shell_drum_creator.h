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

class InstrumentClip;
class SoundDrum;

/// @file
/// @brief The drum creator through the guest: `main`'s `InstrumentClipView::enterDrumCreator` sample browser, ported,
/// and
///        the drum `SampleBrowser::exitAction` deletes when it is backed out of with no file.

namespace deluge::gui::ui {

/// @brief Open the ported sample browser on @p drum, the drum the creator has just made and selected.
///
/// The guest lands on the drum's file selector, as a shortcut to it lands, so the browser is what shows and its BACK
/// closes the guest. @p drum is remembered for `discardShellDrumCreatorBeforeClose`.
/// @param clip The kit clip the drum was made in.
/// @param drum The new drum.
/// @param undo_on_back Whether BACK with no file undoes the sample visit (the creator's own new row, or a row whose
/// drum
///        the new one replaced); else the drum stays, an ordinary empty one, as on a row that played none.
/// @return Whether the guest is now open; false leaves nothing open and nothing remembered.
bool openShellDrumCreator(InstrumentClip* clip, SoundDrum* drum, bool undo_on_back);

/// @brief Open the recorder scene on the drum the creator has just made and selected, for RECORD while a drum row is
///        being added or auditioned.
///
/// The guest opens on source 0's recorder item alone, whose hook pushes the recorder; with no page above the item the
/// take's end leaves the menu, as `AudioRecorder::close` leaves the clip view in front. The recorder names the drum.
/// If the recorder refuses, the menu lands on source 0's file selector, whose hook pushes the browser, as legacy's
/// fallback opens it.
/// @param clip The kit clip the drum was made in.
/// @return Whether the guest is now open.
bool openShellDrumRecorder(InstrumentClip* clip);

/// @brief Forget the drum the creator made, without touching it: a guest is opening, and it is not the creator's.
void forgetShellDrumCreator();

/// @brief `SampleBrowser::exitAction`'s drum-creator arm, run as the guest closes.
///
/// When the guest was opened by `openShellDrumCreator`, the drum it made is deleted if its file was never chosen and
/// the kit holds a drum no row of the current clip uses -- legacy's condition, unchanged. A drum that is no longer in
/// the current kit (an import or a slice replaced it) is left alone. Forgets the drum either way.
void discardShellDrumCreatorBeforeClose();

} // namespace deluge::gui::ui
