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

import std.compat;

namespace deluge::plugin {

/// @brief Which of an instrument's parameter collections a parameter id belongs to; with the id, it is how the host
/// and a plugin name one parameter.
enum class ParamKind : int32_t {
	None,
	/// Voice-local parameters which can be modulated via the mod matrix
	Patched,
	/// Parameters which apply to the internal sound engine specifically
	UnpatchedSound,
	/// Parameters which can not be modulated and apply to the whole Output
	UnpatchedGlobal,
	/// Unused
	Static,
	/// Internal representation for MIDI CCs
	Midi,
	/// Modulates the strength of the modulation between a mod source and another param
	PatchCable,
	/// Parameter connected to an MPE expression axis
	Expression,
	/// An arpeggiator's params (deluge.note_devices.arp.params), whoever holds the arp
	Arp,
};

} // namespace deluge::plugin
