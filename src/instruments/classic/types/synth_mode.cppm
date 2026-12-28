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

export module deluge.instruments.classic.types:synth_mode;

import std.compat;

export namespace deluge::instruments::classic::types {

/// @brief How a sound makes its sound: its two sources subtractive, FM or ring-modulated, or a DX7.
enum class SynthMode : uint8_t {
	Subtractive,
	Fm,
	Ringmod,
	Dx7, ///< One DX7 voice per unison part in place of the oscillators, through the same filters and amp envelope
};

} // namespace deluge::instruments::classic::types
