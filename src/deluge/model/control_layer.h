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
/// @brief Which layer of a param's value a control edits (#5425's `controlLayer`): the region a pad or a mod region
/// spans, the value playing live, the track's baseline under Track Link, or the clip's value. Every control boundary
/// asks here, so a control and what it shows agree on the layer.

#include "project/param_address.h"

import std.compat;

class Song;

namespace deluge::model {

/// @brief The layer of a param's value a control edits.
enum class ControlLayer : uint8_t {
	Baseline,  ///< the track's baseline: every clip of the track follows (Track Link)
	ClipValue, ///< the clip's own value: its offset from the baseline
	Live,      ///< the value playing: an expression or arp lane, a note lock, a performance pad, a take recording
	Region,    ///< the automation of the span a held pad or a mod region covers
};

/// @brief What the control knows that the address does not.
struct ControlContext {
	int32_t region_length = 0; ///< the span a mod region covers; 0 for none
	bool pad_selected = false; ///< a pad of the automation editor is held or selected
	/// The control edits notes' params (a note lock). No caller sets it yet: a note lock writes its notes, never a
	/// linked address. Kept for #5425's order, which layered editing's callers follow.
	bool note_lock = false;
	/// A performance view's pad: its write is the live value's (control_write's Performance source sets it).
	bool performance = false;
	/// MIDI Follow: the control follows what plays, so a turn over automation takes over from the playing value.
	bool follows_playing = false;
	/// Where the region a mod region or a held pad covers starts; read with region_length or pad_selected.
	int32_t region_pos = 0;
};

/// @brief The layer a control of @p address edits under @p context, in #5425's order: a region length or a held pad
/// is the Region; an expression or arp lane, a note lock, a performance pad, or the address's clip recording automation
/// now is Live; a clip's set (not the song's, not an owner's set of no clip) of a track with Track Link on is the
/// Baseline, but for the stutter rate while its owner's quantized stutter runs; anything else is the ClipValue. Asks
/// without creating any lane.
/// @param song    The song.
/// @param address The param the control edits.
/// @param context What the control knows that the address does not.
/// @return The layer.
[[nodiscard]] ControlLayer control_layer(::Song& song, const project::ParamAddress& address,
                                         const ControlContext& context = {});

} // namespace deluge::model
