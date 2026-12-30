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
/// @brief The menu shell's services -- the gold knobs, the global controls and MIDI learn -- for the root views and the
///        host adapters to share.
///
/// Its own header, not `shell_guest_services.h`'s, because it names a port type: `shell_guest_services.h` names none,
/// so `app/guest.cpp` and the host spec suite include it without the `deluge_ui_scenes` closure.

import std.compat;
import deluge.midi.device_id;

namespace deluge::ui::scenes::services {
class GlobalControls;
class MidiLearn;
class ModKnobs;
} // namespace deluge::ui::scenes::services

namespace deluge::gui::ui {

/// @brief The one `ModKnobs`: the guest's service, which the root views drive too (`root_knobs`). Built over
///        `deluge::app::guest()`'s `Shell` on first use.
/// @return The knobs. Call `refreshKnobsForRoot()` before a root gesture reads them.
deluge::ui::scenes::services::ModKnobs& sharedModKnobs();

/// @brief The one `GlobalControls`: the guest's, or the set `installSharedServices` names.
/// @return The global controls.
deluge::ui::scenes::services::GlobalControls& sharedGlobalControls();

/// @brief The one `MidiLearn`: the guest's, or the set `installSharedServices` names.
/// @return MIDI learn.
deluge::ui::scenes::services::MidiLearn& sharedMidiLearn();

/// @brief Make @p knobs, @p controls and @p learn the shared three, so the host adapters a spec rig drives reach the
///        rig's own services. Null puts the guest's own back.
/// @param knobs    The knobs, or null.
/// @param controls The global controls, or null.
/// @param learn    MIDI learn, or null.
/// @brief A note-on heard in learn mode, for the shared `MidiLearn`.
/// @param device          The device it arrived on.
/// @param channel_or_zone Its channel or MPE zone.
/// @param note            The note.
/// @param velocity        The velocity.
void learnNoteOn(deluge::midi::DeviceId device, int32_t channel_or_zone, int32_t note, int32_t velocity);

/// @brief A CC heard in learn mode, for the shared `MidiLearn`.
/// @param device          The device it arrived on.
/// @param channel_or_zone Its channel or MPE zone.
/// @param cc              The CC number.
/// @param value           The value.
void learnCc(deluge::midi::DeviceId device, int32_t channel_or_zone, int32_t cc, int32_t value);

/// @return The arm flash's phase, for the legacy pad code: on, armed clips show dark.
[[nodiscard]] bool armFlashOn();

/// @brief PLAY's alert for a culled voice, which the global controls start on their next tick.
void requestPlayAlert();

/// @brief SYNC SCALING's alert for an edit the sync-scaling clip refused, which the global controls start on their
///        next tick.
void requestSyncScalingAlert();

/// @return Whether the global controls asked for stem export's DONE menu since the last call.
[[nodiscard]] bool takeDoneStemExport();

void installSharedServices(deluge::ui::scenes::services::ModKnobs* knobs,
                           deluge::ui::scenes::services::GlobalControls* controls,
                           deluge::ui::scenes::services::MidiLearn* learn);

} // namespace deluge::gui::ui
