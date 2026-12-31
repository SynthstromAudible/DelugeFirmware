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
/// @brief One entry for every control's write and read (#5425's `setValueFromControl`): it asks control_layer() which
/// layer the control edits and applies that layer's edit, so a knob, a menu, learned MIDI, MIDI Follow, the automation
/// editor's encoders and a performance pad agree on what they change and what they show.

#include "base/error.h"
#include "instruments/classic/cables.h"
#include "model/control_layer.h"
#include "project/param_address.h"
#include "project/while_recording.h"

import std.compat;

class Song;

namespace deluge::model {

/// @brief The control a write comes from: what it marks and how what it turns is resolved.
enum class ControlSource : uint8_t {
	Knob,        ///< a gold knob: what it turns is made, and the owner marked edited
	Learned,     ///< a learned MIDI knob: as a gold knob, no owner marked edited
	Menu,        ///< a param menu's value
	CableMenu,   ///< a cable menu's strength
	Follow,      ///< MIDI Follow: as a learned knob
	Editor,      ///< the automation editor's encoders
	Performance, ///< a performance view's pad
};

/// @brief One control's write.
struct ControlWrite {
	project::ParamAddress address; ///< the lane the control names
	int64_t value;                 ///< the value it sets, as the engine stores it
	ControlSource source;
	/// A cable menu's polarity: a cable it makes takes it, as a linked route does where the clip has none of its own.
	std::optional<instruments::classic::Polarity> polarity = {};
};

/// @brief Write @p write to the layer control_layer() resolves for it in @p context, in the step a param change
/// opens (`getParameterChangeActionType()`: the newest open one joined; while the song records, the pass's own).
/// @param while_recording What the write does where it lands on a lane that records automation now: with the sender's
///                        SHIFT held, it deletes the lane's automation instead.
/// @return Error::NONE, else the edit's refusal; a linked write's refusal (a route with no slot in some clip: "too many
///         patch cables") is told to the person.
Error control_write(::Song& song, const ControlWrite& write, const ControlContext& context,
                    project::WhileRecording while_recording);

/// @brief Affect Entire: @p write (the selected drum's address) written to each sound drum of @p kit_output with a row
/// in @p clip_id, one step for them all, stopping at the first refusal.
/// @param while_recording As control_write's, for each drum's write.
Error control_write_kit(::Song& song, uint32_t kit_output, uint32_t clip_id, const ControlWrite& write,
                        const ControlContext& context, project::WhileRecording while_recording);

/// @brief What a control of @p address shows in @p context: the baseline under Track Link; the automation at
/// `region_pos` where a region is held; else what plays now. None where the address names no param yet (a cable not
/// made), which tells a learned knob to make it.
[[nodiscard]] std::optional<int32_t> control_value(::Song& song, const project::ParamAddress& address,
                                                   const ControlContext& context);

/// @return The setting run (edits::setting_run()) a cable menu's write of @p address belongs to: a run of writes to one
///         cable, its strength's or its polarity's, is one undo step, ended by leaving the menu.
[[nodiscard]] uint64_t cable_run(const project::ParamAddress& address);

} // namespace deluge::model
